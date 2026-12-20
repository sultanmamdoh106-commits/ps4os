#!/usr/bin/env python3
"""Download the ps4os test payload from GitHub, rebuild the ELF, and send it
to elfldr on a PS4 over TCP port 9021.

Usage:
  python3 send_to_ps4.py 192.168.100.10            # send the payload (port 9021)
  python3 send_to_ps4.py 192.168.100.10 --check    # test which ports are open
  python3 send_to_ps4.py 192.168.100.10 --elfldr   # load elfldr via GoldHEN (9090),
                                                   # then send the payload (9021)
"""

import base64
import gzip
import hashlib
import socket
import sys
import time
import urllib.request

IP = "192.168.100.10"
MODE = "send"
for arg in sys.argv[1:]:
    if arg in ("--check", "--elfldr"):
        MODE = arg[2:]
    else:
        IP = arg

BASE = "https://raw.githubusercontent.com/sultanmamdoh106-commits/ps4os/main/ps4/"
PARTS = ["ps4os_hello.elf.gz.001", "ps4os_hello.elf.gz.002", "ps4os_hello.elf.gz.003"]
SHA256 = "54a2954006f14573f593f07afaf039b7c905463e4054a58ba51c0a3e95527afd"
ELLFDR_BIN = "https://github.com/ps4-payload-dev/elfldr/releases/download/v0.7/elfldr.bin"
PORTS = {"elfldr": 9021, "GoldHEN BinLoader": 9090, "GoldHEN FTP": 2121, "GoldHEN klog": 3232}


def port_open(port, timeout=3):
    try:
        with socket.create_connection((IP, port), timeout=timeout):
            return True
    except OSError:
        return False


def fetch(url, label):
    print("Downloading", label)
    req = urllib.request.Request(url, headers={"User-Agent": "ps4os-sender/1.0"})
    with urllib.request.urlopen(req, timeout=60) as r:
        return r.read()


def build_payload():
    text = "".join(fetch(BASE + n, n).decode("utf-8").strip() for n in PARTS)
    elf = gzip.decompress(base64.b64decode(text))
    digest = hashlib.sha256(elf).hexdigest()
    print("ELF size:", len(elf), "bytes")
    print("SHA256:  ", digest)
    if digest != SHA256:
        sys.exit("SHA256 mismatch: download is corrupted")
    return elf


def send(data, port, label, wait=0):
    """Connect and send. Retry for `wait` seconds if the port is not open yet."""
    deadline = time.time() + wait
    while True:
        try:
            print(f"Connecting to {IP}:{port} and sending {label} ({len(data)} bytes)...")
            with socket.create_connection((IP, port), timeout=20) as sock:
                sock.sendall(data)
                sock.shutdown(socket.SHUT_WR)
            print("Sent.")
            return True
        except OSError as e:
            if time.time() >= deadline:
                print(f"ERROR: {IP}:{port} is not reachable ({e}).")
                return False
            time.sleep(1)


def main():
    if MODE == "check":
        print(f"Checking {IP} ...")
        any_open = False
        for name, port in PORTS.items():
            state = "OPEN" if port_open(port) else "closed"
            any_open |= state == "OPEN"
            print(f"{IP}:{port:<5} {name:<20} {state}")
        if not any_open:
            print("No port is open. GoldHEN is not running, or the IP is wrong.")
        return 0

    if MODE == "elfldr":
        elfldr = fetch(ELLFDR_BIN, "elfldr.bin")
        if not send(elfldr, PORTS["GoldHEN BinLoader"], "elfldr.bin"):
            print("Hint: enable GoldHEN BinLoader (port 9090) on the PS4 first.")
            return 1
        print("Waiting 15 s for elfldr to start (it shows a notification on the PS4)...")
        time.sleep(15)
        elf = build_payload()
        if not send(elf, PORTS["elfldr"], "ps4os_hello.elf"):
            print("elfldr did not open port 9021. Check the PS4 screen (GoldHEN notifications).")
            return 1
        print("Done. Check the PS4 screen for the notification.")
        return 0

    elf = build_payload()
    if not send(elf, PORTS["elfldr"], "ps4os_hello.elf"):
        print("Hint: elfldr is probably not running. Load it with --elfldr,")
        print("or run --check to see which ports are open.")
        return 1
    print("Done. Check the PS4 screen for the notification.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
