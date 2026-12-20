#!/usr/bin/env python3
"""ps4os smoke test: boots the kernel in QEMU, drives the shell over COM1
(serial), tests the PS/2 keyboard through the QEMU monitor (`sendkey`),
checks all stages and powers the machine off with the `poweroff` command.

Usage:
    python3 tools/smoke_test.py [path/to/kernel.bin]

Environment:
    QEMU_BIN   qemu-system-x86_64 binary (default: qemu-system-x86_64)
    QEMU_BIOS  optional directory passed as `-L <dir>`
"""

import os
import select
import socket
import subprocess
import sys
import tempfile
import time

QEMU = os.environ.get("QEMU_BIN", "qemu-system-x86_64")
BIOS = os.environ.get("QEMU_BIOS", "")
KERNEL = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
    os.path.dirname(os.path.abspath(__file__)), "..", "build", "kernel.bin"
)

FAILS = []


def check(name, cond):
    print(("  PASS  " if cond else "  FAIL  ") + name)
    if not cond:
        FAILS.append(name)


class QemuSession:
    def __init__(self):
        self.mon_path = os.path.join(tempfile.mkdtemp(prefix="ps4os-"), "mon.sock")
        cmd = [QEMU, "-m", "128M", "-kernel", KERNEL, "-nic", "none",
               "-display", "none", "-serial", "stdio", "-no-reboot",
               "-monitor", "unix:%s,server,nowait" % self.mon_path,
               "-device", "isa-debug-exit,iobase=0xf4,iosize=0x04"]
        if BIOS:
            cmd[1:1] = ["-L", BIOS]
        self.p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT)
        self.buf = b""

    def _read_some(self, timeout):
        r, _, _ = select.select([self.p.stdout], [], [], timeout)
        if r:
            data = os.read(self.p.stdout.fileno(), 8192)
            if data:
                self.buf += data
                return True
        return False

    def read_until(self, token, timeout=10.0):
        end = time.time() + timeout
        while time.time() < end:
            if token in self.buf:
                return True
            self._read_some(0.1)
        return token in self.buf

    def serial_cmd(self, text, timeout=5.0):
        self.buf = b""
        self.p.stdin.write((text + "\r").encode())
        self.p.stdin.flush()
        self.read_until(b"ps4os> ", timeout)
        return self.buf.decode(errors="replace")

    def keyboard_connect(self):
        deadline = time.time() + 5.0
        while time.time() < deadline:
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.connect(self.mon_path)
                s.settimeout(0.5)
                time.sleep(0.3)
                try:
                    s.recv(4096)
                except socket.timeout:
                    pass
                return s
            except OSError:
                time.sleep(0.1)
        return None

    def close(self):
        try:
            self.p.kill()
        except OSError:
            pass


def send_keys(sock, text):
    """Type text through the emulated PS/2 keyboard (QEMU monitor HMP)."""
    names = {
        " ": "spc", "-": "minus", ".": "dot", "/": "slash",
        " ": "spc", ",": "comma", ";": "semicolon", "'": "apostrophe",
    }
    for ch in text:
        key = names.get(ch, ch)
        if ch.isupper():
            sock.sendall(("sendkey shift-" + ch.lower() + "\n").encode())
        else:
            sock.sendall(("sendkey " + key + "\n").encode())
        time.sleep(0.06)
        try:
            sock.recv(4096)
        except socket.timeout:
            pass
    sock.sendall(b"sendkey ret\n")
    time.sleep(0.1)


def flush_qemu_input(q):
    """With -display none, QEMU 8.2 delivers queued sendkey events only after
    the main loop wakes up. One backspace byte on the serial port wakes it and
    is a no-op for the shell when the input line is empty, so the pending
    PS/2 scancodes follow."""
    time.sleep(0.4)
    q.p.stdin.write(b"\x08")
    q.p.stdin.flush()
    time.sleep(0.3)


def main():
    if not os.path.exists(KERNEL):
        print("kernel not found: %s (run ./build.sh first)" % KERNEL)
        sys.exit(2)

    q = QemuSession()
    try:
        booted = q.read_until(b"ps4os> ", 15.0)
        boot_text = q.buf.decode(errors="replace")
        print("== Boot ==")
        check("kernel reaches shell prompt", booted)
        check("Stage 1: long mode + Rust kernel", "Stage 1" in boot_text)
        check("Stage 2: GDT/IDT/PIC/PIT/keyboard", "PS/2 keyboard ready" in boot_text)
        check("Stage 3: memory ready", "physical frame allocator + paging ready" in boot_text)
        check("Stage 4: scheduler ready", "preemptive scheduler ready" in boot_text)
        check("Stage 5: RamFS ready", "RamFS mounted at /" in boot_text)

        print("== Shell basics (serial) ==")
        out = q.serial_cmd("echo hello ps4os")
        check("echo", "hello ps4os" in out)
        out = q.serial_cmd("help")
        check("help lists commands", "Available commands" in out and "memtest" in out)
        out = q.serial_cmd("info")
        check("info", "x86_64 bare-metal kernel" in out and "active tasks" in out)
        out = q.serial_cmd("uname")
        check("uname", "ps4os 0.1.0 x86_64" in out)
        out = q.serial_cmd("bogus")
        check("unknown command message", "unknown command" in out)
        out = q.serial_cmd("ticks")
        check("timer ticks advancing", "ticks = " in out)
        out = q.serial_cmd("clear")
        check("clear returns to prompt", "ps4os>" in out)

        print("== Memory / paging ==")
        out = q.serial_cmd("mem")
        check("mem stats", "physical frames" in out)
        out = q.serial_cmd("memtest")
        check("paging memtest", "memtest: PASS" in out)

        print("== Preemptive scheduler ==")
        out = q.serial_cmd("spawn w1")
        check("spawn w1", "spawned task" in out)
        out = q.serial_cmd("spawn w2")
        check("spawn w2", "spawned task" in out)
        time.sleep(0.6)
        out = q.serial_cmd("tasks")
        check("tasks list has worker + shell", "shell" in out and "w1" in out and "w2" in out)
        check("preemptive task switches > 0", "switches = 0" not in out)
        out = q.serial_cmd("kill 2")
        check("kill task", "killed task 2" in out)

        print("== RamFS ==")
        out = q.serial_cmd("ls")
        check("ls empty root", "(empty)" in out)
        out = q.serial_cmd("mkdir docs")
        check("mkdir", "error" not in out and "mkdir:" not in out)
        out = q.serial_cmd("cd docs")
        out = q.serial_cmd("pwd")
        check("pwd after cd", "/docs" in out)
        out = q.serial_cmd("write note.txt hello from ps4os")
        check("write", "wrote" in out)
        out = q.serial_cmd("cat note.txt")
        check("cat", "hello from ps4os" in out)
        out = q.serial_cmd("touch empty")
        out = q.serial_cmd("ls")
        check("ls shows files", "note.txt" in out and "empty" in out)
        out = q.serial_cmd("cd ..")
        out = q.serial_cmd("rm docs")
        check("rm non-empty dir fails", "directory not empty" in out)
        out = q.serial_cmd("rm docs/note.txt")
        check("rm file", "rm:" not in out)
        out = q.serial_cmd("cat docs/note.txt")
        check("removed file gone", "no such file" in out)

        print("== PS/2 keyboard (QEMU monitor sendkey) ==")
        mon = q.keyboard_connect()
        check("monitor socket", mon is not None)
        if mon is not None:
            q.buf = b""
            send_keys(mon, "echo kb-ok")
            flush_qemu_input(q)
            q.read_until(b"ps4os> ", 8.0)
            kb_text = q.buf.decode(errors="replace")
            check("keyboard input reaches shell", "kb-ok" in kb_text)
            q.buf = b""
            send_keys(mon, "tasks")
            flush_qemu_input(q)
            q.read_until(b"ps4os> ", 8.0)
            check("keyboard command runs (tasks)", "ID  STATE" in q.buf.decode(errors="replace"))
            mon.close()

        print("== Poweroff ==")
        q.p.stdin.write(b"poweroff\r")
        q.p.stdin.flush()
        try:
            code = q.p.wait(timeout=5)
        except subprocess.TimeoutExpired:
            code = None
        check("poweroff exits QEMU via isa-debug-exit (33)", code == 33)
    finally:
        q.close()

    print()
    if FAILS:
        print("FAILED (%d): %s" % (len(FAILS), ", ".join(FAILS)))
        sys.exit(1)
    print("ALL CHECKS PASSED")


if __name__ == "__main__":
    main()
