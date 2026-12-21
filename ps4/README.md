# ps4os on real PS4 hardware — step 1: test payload

This folder starts the port of ps4os to a jailbroken PlayStation 4.

The first milestone is small: a payload that shows a message on the TV.
It proves that code built for this project can be loaded and run on the
console (userland ELF via GoldHEN / elfldr). It is **not** ps4os itself yet;
the kernel port (framebuffer, USB, memory map) comes next.

**Status:** the notification test payload was confirmed working on a real
PS4 Slim, firmware 9.00 (December 2026). The screen test payload (step 2) is
ready to try.

## Requirements

- PS4 (Slim: southbridge Baikal or Belize), firmware **9.00**, jailbroken.
- GoldHEN running on the console.
- An ELF loader on the console: **elfldr** (listens on TCP port 9021).
  GoldHEN's own BinLoader (port 9090) takes `.bin` payloads, not this ELF.
  Load `elfldr.bin` once per boot, or use GoldHEN's ELF loader if it has one.
- A PC or Android phone (Termux) on the same network as the PS4.

## Files

- `hello_notify/main.c` — payload 1: sends a PS4 notification.
- `screen_test/main.c` — payload 2: draws a ps4os desktop image into the PS4
  framebuffer via libSceVideoOut for ~10 seconds.
- `ps4os_hello.elf.gz.001..003` — prebuilt payload 1 (gzip + base64 parts).
- `ps4os_screen.elf.gz.001..004` — prebuilt payload 2 (gzip + base64 parts).
- `ps4os_desktop.elf.gz.001..002` — prebuilt payload 3 (gzip + base64 parts).
- `send_to_ps4.py` — ready script: downloads the parts, checks the ELF, sends it.

## Quick send (Python 3 on the PC, or Termux on a phone)

```bash
# 1. Test the network and open ports.
python3 send_to_ps4.py 192.168.100.10 --check

# 2a. If 9021 is OPEN: send payload 1 (notification).
python3 send_to_ps4.py 192.168.100.10

# 2b. Send payload 2 (screen test, ~10 s image on the TV).
python3 send_to_ps4.py 192.168.100.10 --screen

# 2c. Send payload 3 (desktop: panel, icons, windows, cursor).
python3 send_to_ps4.py 192.168.100.10 --desktop

# 2c. If 9021 is closed (9090 OPEN): load elfldr.bin via GoldHEN BinLoader
#     first, then send payload 1.
python3 send_to_ps4.py 192.168.100.10 --elfldr

# 2d. Same, then send payload 2.
python3 send_to_ps4.py 192.168.100.10 --elfldr --screen
```

`--check` prints the state of ports 9021 (elfldr), 9090 (BinLoader),
2121 (FTP) and 3232 (klog). If only FTP and klog are open, GoldHEN is running
but BinLoader is off: enable it in GoldHEN settings (see below).

## Get the prebuilt payloads manually

```bash
for n in 001 002 003; do
  curl -fsSLO "https://raw.githubusercontent.com/sultanmamdoh106-commits/ps4os/main/ps4/ps4os_hello.elf.gz.$n"
done
cat ps4os_hello.elf.gz.00* | base64 -d | gunzip > ps4os_hello.elf
sha256sum ps4os_hello.elf
# 54a2954006f14573f593f07afaf039b7c905463e4054a58ba51c0a3e95527afd

for n in 001 002 003 004; do
  curl -fsSLO "https://raw.githubusercontent.com/sultanmamdoh106-commits/ps4os/main/ps4/ps4os_screen.elf.gz.$n"
done
cat ps4os_screen.elf.gz.00* | base64 -d | gunzip > ps4os_screen.elf
sha256sum ps4os_screen.elf
# e85832f7fd58e2f77f557491c34477e9d06eba78b581c7b0365c528b1d1cb0aa

for n in 001 002; do
  curl -fsSLO "https://raw.githubusercontent.com/sultanmamdoh106-commits/ps4os/main/ps4/ps4os_desktop.elf.gz.$n"
done
cat ps4os_desktop.elf.gz.00* | base64 -d | gunzip > ps4os_desktop.elf
sha256sum ps4os_desktop.elf
# 03c6bd0f4b7f7743787657e48f382f4f7d47bc3e2aa0abc80702718a01b7ca82
```

## Build (only needed if you change the source)

1. Download the binary SDK:
   `https://github.com/ps4-payload-dev/sdk/releases/latest/download/ps4-payload-sdk.zip`
   and unzip it (for example to `/opt`).
2. Install `clang-18`, `lld-18` and `llvm-18` (the SDK needs `llvm-config-18`).
3. Build:

```bash
export PS4_PAYLOAD_SDK=/opt/ps4-payload-sdk
make -C ps4/hello_notify      # -> ps4/ps4os_hello.elf
make -C ps4/screen_test       # -> ps4/ps4os_screen.elf
```

## Load elfldr (once per PS4 boot)

1. Enable GoldHEN **BinLoader Server** (port 9090) in GoldHEN settings.
2. Run `python3 send_to_ps4.py 192.168.100.10 --elfldr` (sends `elfldr.bin`
   from `https://github.com/ps4-payload-dev/elfldr/releases`), or manually:

```bash
nc -q0 192.168.100.10 9090 < elfldr.bin
```

When elfldr starts, the PS4 shows a notification (port 9021). After a reboot,
load elfldr again.

## Expected result

Payload 1: a popup notification on the TV:

```
ps4os test payload
Hello from ps4os on PS4 (firmware 9.00)!
```

Payload 2: the TV shows a ps4os desktop image (dark blue background, two
windows, big "ps4os" logo, progress bar) for about 10 seconds. After that it
closes VideoOut, returns to the PS4 menu and shows:

```
ps4os screen test OK
Drawn to the PS4 framebuffer via VideoOut.
```

If payload 2 fails, it shows a notification with the failing call and error
code (for example `sceVideoOutOpen failed (0x...)`).

## If nothing appears

1. Run `python3 send_to_ps4.py 192.168.100.10 --check`.
   - Nothing is OPEN: GoldHEN is not running, or the PS4 IP is different.
   - Only 2121/3232 OPEN: BinLoader is off. Enable it in GoldHEN settings.
   - Only 9090 OPEN: elfldr is not loaded. Run `--elfldr` or load `elfldr.bin`.
   - 9021 OPEN: elfldr is ready; check the PS4 notifications (top-left) for an
     error from elfldr.
2. A sent payload that shows no popup may have crashed in elfldr. Try again
   and watch the PS4 screen right away.

## Next steps

1. Confirm the screen and desktop payloads work on the console.
2. Port input: USB keyboard/controller via xHCI (replacing PS/2).
3. Boot the ps4os kernel itself as a payload via kexec (like ps4-linux-loader).
