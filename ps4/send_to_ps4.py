#!/usr/bin/env python3
"""Download a ps4os payload from GitHub, rebuild the ELF, and send it to
elfldr on a PS4 over TCP port 9021.

Payloads:
  hello    - step 1: shows a notification on the PS4 screen
  screen   - step 2: draws a ps4os desktop image with libSceVideoOut for ~10 s
  desktop  - step 3: renders the ps4os desktop (panel, icons, windows, cursor)

Usage:
  python3 send_to_ps4.py 192.168.100.10                 # send hello (port 9021)
  python3 send_to_ps4.py 192.168.100.10 --screen        # send screen test
  python3 send_to_ps4.py 192.168.100.10 --check         # test which ports are open
  python3 send_to_ps4.py 192.168.100.10 --elfldr        # load elfldr via GoldHEN (9090),
                                                        # then send hello (9021)
  python3 send_to_ps4.py 192.168.100.10 --elfldr --screen
                                                        # load elfldr, then send screen
"""

import base64
import gzip
import hashlib
import socket
import sys
import time
import urllib.request

IP = "192.168.100.10"
LOAD_ELLFDR = False
USE_SCREEN = False
USE_DESKTOP = False
CHECK = False
for arg in sys.argv[1:]:
    if arg == "--check":
        CHECK = True
    elif arg == "--elfldr":
        LOAD_ELLFDR = True
    elif arg == "--screen":
        USE_SCREEN = True
    elif arg == "--desktop":
        USE_DESKTOP = True
    else:
        IP = arg

BASE = "https://raw.githubusercontent.com/sultanmamdoh106-commits/ps4os/main/ps4/"
PAYLOADS = {
    "hello": {
        "name": "ps4os_hello.elf",
        "parts": ["ps4os_hello.elf.gz.001", "ps4os_hello.elf.gz.002", "ps4os_hello.elf.gz.003"],
        "sha256": "54a2954006f14573f593f07afaf039b7c905463e4054a58ba51c0a3e95527afd",
    },
    "screen": {
        "name": "ps4os_screen.elf",
        "parts": ["ps4os_screen.elf.gz.001", "ps4os_screen.elf.gz.002",
                  "ps4os_screen.elf.gz.003", "ps4os_screen.elf.gz.004"],
        "sha256": "e85832f7fd58e2f77f557491c34477e9d06eba78b581c7b0365c528b1d1cb0aa",
    },
    "desktop": {
        "name": "ps4os_desktop.elf",
        "parts": ["ps4os_desktop.elf.gz.001", "ps4os_desktop.elf.gz.002"],
        "sha256": "03c6bd0f4b7f7743787657e48f382f4f7d47bc3e2aa0abc80702718a01b7ca82",
    },
}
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


def build_payload(key):
    info = PAYLOADS[key]
    text = "".join(fetch(BASE + n, n).decode("utf-8").strip() for n in info["parts"])
    elf = gzip.decompress(base64.b64decode(text))
    digest = hashlib.sha256(elf).hexdigest()
    print("ELF:", info["name"], len(elf), "bytes")
    print("SHA256:  ", digest)
    if digest != info["sha256"]:
        sys.exit("SHA256 mismatch: download is corrupted")
    return elf, info["name"]


def send(data, port, label, wait=0, read_output=False):
    """Connect and send. Retry for `wait` seconds if the port is not open yet."""
    deadline = time.time() + wait
    while True:
        try:
            print(f"Connecting to {IP}:{port} and sending {label} ({len(data)} bytes)...")
            with socket.create_connection((IP, port), timeout=20) as sock:
                sock.sendall(data)
                sock.shutdown(socket.SHUT_WR)
                if read_output:
                    sock.settimeout(90)
                    chunks = []
                    try:
                        while True:
                            b = sock.recv(4096)
                            if not b:
                                break
                            chunks.append(b)
                    except socket.timeout:
                        pass
                    out = b"".join(chunks).decode("utf-8", "replace").strip()
                    if out:
                        print("--- PS4 output ---")
                        print(out)
                        print("--- end ---")
            print("Sent.")
            return True
        except OSError as e:
            if time.time() >= deadline:
                print(f"ERROR: {IP}:{port} is not reachable ({e}).")
                return False
            time.sleep(1)


def main():
    if CHECK:
        print(f"Checking {IP} ...")
        any_open = False
        for name, port in PORTS.items():
            state = "OPEN" if port_open(port) else "closed"
            any_open |= state == "OPEN"
            print(f"{IP}:{port:<5} {name:<20} {state}")
        if not any_open:
            print("No port is open. GoldHEN is not running, or the IP is wrong.")
        return 0

    if LOAD_ELLFDR:
        elfldr = fetch(ELLFDR_BIN, "elfldr.bin")
        if not send(elfldr, PORTS["GoldHEN BinLoader"], "elfldr.bin"):
            print("Hint: enable GoldHEN BinLoader (port 9090) on the PS4 first.")
            return 1
        print("Waiting 15 s for elfldr to start (it shows a notification on the PS4)...")
        time.sleep(15)

    if USE_DESKTOP:
        key = "desktop"
    elif USE_SCREEN:
        key = "screen"
    else:
        key = "hello"
    elf, name = build_payload(key)
    if not send(elf, PORTS["elfldr"], name, read_output=True):
        print("Hint: elfldr is probably not running. Load it with --elfldr,")
        print("or run --check to see which ports are open.")
        return 1
    if USE_DESKTOP:
        print("Done. The PS4 TV should now show the ps4os desktop for ~10 s,")
        print("then return to the menu and show a notification.")
    elif USE_SCREEN:
        print("Done. The PS4 TV should now show the ps4os screen for ~10 s,")
        print("then return to the menu and show a notification.")
    else:
        print("Done. Check the PS4 screen for the notification.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
