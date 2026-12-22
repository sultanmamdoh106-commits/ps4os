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
  python3 send_to_ps4.py 192.168.100.10 --pkg           # download the screen app fake PKG
                                                        # and upload it to /data/pkg via FTP
  python3 send_to_ps4.py 192.168.100.10 --desktop-pkg   # download the desktop app fake PKG
                                                        # and upload it to /data/pkg via FTP
  python3 send_to_ps4.py 192.168.100.10 --system-pkg    # download the full ps4os system PKG
                                                        # and upload it to /data/pkg via FTP
  python3 send_to_ps4.py 192.168.100.10 --boot-pkg      # download the ps4os boot app PKG (it
                                                        # starts the system app) and upload it
  python3 send_to_ps4.py 192.168.100.10 --autoboot      # send the ps4os autoboot payload to
                                                        # elfldr (9021): starts ps4os System now
  python3 send_to_ps4.py 192.168.100.10 --log           # read /data/ps4os-screen.log via FTP
  python3 send_to_ps4.py 192.168.100.10 --desktop-log   # read /data/ps4os-desktop.log via FTP
  python3 send_to_ps4.py 192.168.100.10 --system-log    # read /data/ps4os.log via FTP
  python3 send_to_ps4.py 192.168.100.10 --boot-log      # read /data/ps4os-boot.log via FTP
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
USE_PKG = False
USE_DESKTOP_PKG = False
USE_SYSTEM_PKG = False
USE_BOOT_PKG = False
USE_AUTOBOOT = False
FETCH_LOG = False
FETCH_DESKTOP_LOG = False
FETCH_SYSTEM_LOG = False
FETCH_BOOT_LOG = False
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
    elif arg == "--pkg":
        USE_PKG = True
    elif arg == "--desktop-pkg":
        USE_DESKTOP_PKG = True
    elif arg == "--system-pkg":
        USE_SYSTEM_PKG = True
    elif arg == "--boot-pkg":
        USE_BOOT_PKG = True
    elif arg == "--autoboot":
        USE_AUTOBOOT = True
    elif arg == "--log":
        FETCH_LOG = True
    elif arg == "--desktop-log":
        FETCH_DESKTOP_LOG = True
    elif arg == "--system-log":
        FETCH_SYSTEM_LOG = True
    elif arg == "--boot-log":
        FETCH_BOOT_LOG = True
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
AUTOBOOT_PAYLOAD = {
    "name": "ps4os_autoboot.elf",
    "url": BASE + "ps4os_autoboot.elf",
    "sha256": "a2efec72caaecaca5ac40228bdb5612429966b277465b202c04053e3b0ca4a35",
}
ELLFDR_BIN = "https://github.com/ps4-payload-dev/elfldr/releases/download/v0.7/elfldr.bin"
PORTS = {"elfldr": 9021, "GoldHEN BinLoader": 9090, "GoldHEN FTP": 2121, "GoldHEN klog": 3232}

SCREEN_APP = {
    "name": "ps4os_screen_app.pkg",
    "url": BASE + "ps4os_screen_app.pkg",
    "sha256": "ff5728e56c59bf37934e9d81b4ff647f460d34d56c87a818157091c303c4b530",
    "remote_dir": "/data/pkg",
    "remote_name": "ps4os_screen_app.pkg",
    "title": "ps4os screen test",
    "log": "/data/ps4os-screen.log",
}

DESKTOP_APP = {
    "name": "ps4os_desktop_app.pkg",
    "url": BASE + "ps4os_desktop_app.pkg",
    "sha256": "b1f11d75314e17ec6a3068053ade7cc24261231d251beaa0cb140968ab6af4f8",
    "remote_dir": "/data/pkg",
    "remote_name": "ps4os_desktop_app.pkg",
    "title": "ps4os desktop test",
    "log": "/data/ps4os-desktop.log",
}

SYSTEM_APP = {
    "name": "ps4os_system.pkg",
    "url": BASE + "ps4os_system.pkg",
    "sha256": "0cc6947b056b0bf9b9eb6db71bfbe4e02ab82c44673fd12603a1fb5199f1dac7",
    "remote_dir": "/data/pkg",
    "remote_name": "ps4os_system.pkg",
    "title": "ps4os System",
    "log": "/data/ps4os.log",
}

BOOT_APP = {
    "name": "ps4os_boot.pkg",
    "url": BASE + "ps4os_boot.pkg",
    "sha256": "d864b5ca5d22ae9f3eb0ac495a5cae4489c28bea85ebfd3d68b19b987cbe288d",
    "remote_dir": "/data/pkg",
    "remote_name": "ps4os_boot.pkg",
    "title": "ps4os",
    "log": "/data/ps4os-boot.log",
}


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


def ftp_open(timeout=20):
    import ftplib
    ftp = ftplib.FTP()
    ftp.connect(IP, PORTS["GoldHEN FTP"], timeout=timeout)
    try:
        ftp.login()
    except Exception:
        ftp.login("anonymous", "")
    return ftp


def ftp_upload(data, remote_path):
    import io
    ftp = ftp_open()
    try:
        parts = [p for p in remote_path.split("/") if p]
        ftp.cwd("/")
        for p in parts[:-1]:
            try:
                ftp.cwd(p)
            except Exception:
                ftp.mkd(p)
                ftp.cwd(p)
        ftp.storbinary("STOR " + parts[-1], io.BytesIO(data))
    finally:
        try:
            ftp.quit()
        except Exception:
            ftp.close()


def ftp_read(path):
    ftp = ftp_open()
    chunks = []
    try:
        ftp.retrbinary("RETR " + path, chunks.append)
    finally:
        try:
            ftp.quit()
        except Exception:
            ftp.close()
    return b"".join(chunks)


def main():
    if FETCH_LOG or FETCH_DESKTOP_LOG or FETCH_SYSTEM_LOG or FETCH_BOOT_LOG:
        if FETCH_BOOT_LOG:
            app = BOOT_APP
        elif FETCH_SYSTEM_LOG:
            app = SYSTEM_APP
        elif FETCH_DESKTOP_LOG:
            app = DESKTOP_APP
        else:
            app = SCREEN_APP
        try:
            data = ftp_read(app["log"])
            print("--- app log (" + app["log"] + ") ---")
            print(data.decode("utf-8", "replace").strip())
            print("--- end ---")
        except Exception as e:
            print("ERROR: cannot read " + app["log"] + " via FTP (" + str(e) + ").")
            print("Enable GoldHEN FTP server (port 2121) and run the app first.")
            return 1
        return 0

    if USE_PKG or USE_DESKTOP_PKG or USE_SYSTEM_PKG or USE_BOOT_PKG:
        if USE_BOOT_PKG:
            app = BOOT_APP
        elif USE_SYSTEM_PKG:
            app = SYSTEM_APP
        elif USE_DESKTOP_PKG:
            app = DESKTOP_APP
        else:
            app = SCREEN_APP
        raw = fetch(app["url"], app["name"])
        digest = hashlib.sha256(raw).hexdigest()
        print("PKG:", app["name"], len(raw), "bytes")
        print("SHA256:", digest)
        if digest != app["sha256"]:
            print("SHA256 mismatch: download is corrupted")
            return 1
        try:
            ftp_upload(raw, app["remote_dir"] + "/" + app["remote_name"])
            print("Uploaded to PS4 " + app["remote_dir"] + "/" + app["remote_name"] + " via FTP.")
        except Exception as e:
            print("FTP upload failed:", e)
            print("Enable GoldHEN FTP server (port 2121), or copy the .pkg to a USB drive.")
            return 1
        print()
        print("Now on the PS4:")
        print("  1. Open GoldHEN -> Debug Settings -> Package Installer.")
        print("  2. Set Package Source to Hdd [hdd:/data/pkg/] (or All).")
        print("  3. Open Package Installer and install " + app["remote_name"] + ".")
        print("  4. Launch '" + app["title"] + "' from the home screen.")
        if app is BOOT_APP:
            print()
            print("Install ps4os_system.pkg first (--system-pkg). The boot app")
            print("starts the system app when you open 'ps4os'.")
        if app is SYSTEM_APP:
            print()
            print("ps4os controls (DualShock 4):")
            print("  left stick / d-pad : move the pointer")
            print("  X                  : click; hold on a title bar to move a window")
            print("                        or on the corner grip to resize it")
            print("  O                  : close the window under the pointer")
            print("  Triangle           : open the on-screen keyboard (Terminal)")
            print("  OPTIONS            : open / close the Start menu")
            print("  on keyboard        : d-pad / stick move, X type, O close")
        return 0

    if CHECK:
        print(f"Checking {IP} ...")
        any_open = False
        for name, port in PORTS.items():
            if name == "GoldHEN BinLoader":
                # Do not probe 9090: an empty connection uses up the GoldHEN
                # BinLoader server and it stops listening until toggled off/on.
                print(f"{IP}:{port:<5} {name:<20} skipped (a probe stops it)")
                continue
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
        print("Waiting for elfldr to start (it shows a notification on the PS4)...")
        time.sleep(3)

    if USE_AUTOBOOT:
        data = fetch(AUTOBOOT_PAYLOAD["url"], AUTOBOOT_PAYLOAD["name"])
        digest = hashlib.sha256(data).hexdigest()
        print("ELF:", AUTOBOOT_PAYLOAD["name"], len(data), "bytes")
        print("SHA256:  ", digest)
        if digest != AUTOBOOT_PAYLOAD["sha256"]:
            print("SHA256 mismatch: download is corrupted")
            return 1
        if not send(data, PORTS["elfldr"], AUTOBOOT_PAYLOAD["name"], wait=30, read_output=True):
            print("Hint: elfldr is probably not running. Add --elfldr, or use")
            print("GoldHEN -> Utilities -> Payloader (put the ELF in /data/payloads).")
            return 1
        print("Done. The PS4 should start ps4os System now (install")
        print("ps4os_system.pkg first). This changes nothing on the console.")
        return 0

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
