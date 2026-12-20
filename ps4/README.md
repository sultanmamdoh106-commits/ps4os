# ps4os on real PS4 hardware — step 1: test payload

This folder starts the port of ps4os to a jailbroken PlayStation 4.

The first milestone is small: a payload that shows a message on the TV.
It proves that code built for this project can be loaded and run on the
console (userland ELF via GoldHEN / elfldr). It is **not** ps4os itself yet;
the kernel port (framebuffer, USB, memory map) comes next.

## Requirements

- PS4 (Slim: southbridge Baikal or Belize), firmware **9.00**, jailbroken.
- GoldHEN running on the console.
- An ELF loader on the console: **elfldr** (listens on TCP port 9021).
  GoldHEN's own BinLoader (port 9090) takes `.bin` payloads, not this ELF.
  Load `elfldr.bin` once per boot, or use GoldHEN's ELF loader if it has one.
- A PC on the same network as the PS4.

## Files

- `hello_notify/main.c` — payload source: sends a PS4 system notification
  (`sceKernelSendNotificationRequest`).
- `hello_notify/Makefile` — build with ps4-payload-sdk.
- `ps4os_hello.elf` — prebuilt payload (ready to send). It is not stored as a
  single file in git; it is stored as three base64 parts (see below).
- `ps4os_hello.elf.gz.001`, `.002`, `.003` — the same prebuilt payload,
  gzip-compressed and split into three base64 text parts.
- `send_to_ps4.py` — ready script: downloads the parts, checks the ELF, sends it.

## Quick send (Python 3 on the PC)

```bash
# 1. Test the network and open ports.
python3 send_to_ps4.py 192.168.100.10 --check

# 2a. If 9021 is OPEN: send the payload.
python3 send_to_ps4.py 192.168.100.10

# 2b. If 9021 is closed (9090 OPEN): load elfldr.bin via GoldHEN BinLoader,
#     then send the payload automatically.
python3 send_to_ps4.py 192.168.100.10 --elfldr
```

`--check` prints the state of ports 9021 (elfldr), 9090 (BinLoader),
2121 (FTP) and 3232 (klog). If all are closed, GoldHEN is not running or the
IP is wrong.

## Get the prebuilt payload manually

Download the three parts from this repository (branch `main`) and rebuild the
ELF (any Linux, macOS or WSL shell):

```bash
for n in 001 002 003; do
  curl -fsSLO "https://raw.githubusercontent.com/sultanmamdoh106-commits/ps4os/main/ps4/ps4os_hello.elf.gz.$n"
done
cat ps4os_hello.elf.gz.00* | base64 -d | gunzip > ps4os_hello.elf
```

Check the result:

```bash
sha256sum ps4os_hello.elf
# 54a2954006f14573f593f07afaf039b7c905463e4054a58ba51c0a3e95527afd  ps4os_hello.elf
```

The file is 73,656 bytes (ELF64 PIE).

## Build (only needed if you change the source)

1. Download the binary SDK:
   `https://github.com/ps4-payload-dev/sdk/releases/latest/download/ps4-payload-sdk.zip`
   and unzip it (for example to `/opt`).
2. Install `clang-18`, `lld-18` and `llvm-18` (the SDK needs `llvm-config-18`).
3. Build:

```bash
export PS4_PAYLOAD_SDK=/opt/ps4-payload-sdk
make -C ps4/hello_notify
# -> ps4/ps4os_hello.elf
```

## Load elfldr (once per PS4 boot)

GoldHEN's BinLoader on port 9090 takes `.bin` files. Get `elfldr.bin` from
`https://github.com/ps4-payload-dev/elfldr/releases/latest` and send it:

```bash
nc -q0 192.168.100.10 9090 < elfldr.bin
```

When elfldr starts, the PS4 shows a notification ("elfldr" / port 9021).
After a reboot, load elfldr again.

## Send the payload to the PS4

The console used for this test has the IP address **192.168.100.10**.
Change it if your router gives the PS4 another address
(Settings -> Network -> View Connection Status on the PS4).

With elfldr running on the console (port 9021), from the PC:

```bash
nc -q0 192.168.100.10 9021 < ps4/ps4os_hello.elf
```

or with Python:

```python
import socket
data = open("ps4os_hello.elf", "rb").read()
s = socket.create_connection(("192.168.100.10", 9021), timeout=10)
s.sendall(data)
s.shutdown(socket.SHUT_WR)
s.close()
```

## Expected result

A popup notification appears on the TV:

```
ps4os test payload
Hello from ps4os on PS4 (firmware 9.00)!
```

## If nothing appears

1. Run `python3 send_to_ps4.py 192.168.100.10 --check`.
   - Nothing is OPEN: GoldHEN is not running, or the PS4 IP is different.
   - Only 9090 OPEN: elfldr is not loaded. Run `--elfldr` or load `elfldr.bin`.
   - 9021 OPEN: elfldr is ready; check the PS4 notifications (top-left) for an
     error from elfldr, and look at `/data/elfldr.log` if present.
2. A sent payload that does not show a popup may have crashed in elfldr.
   Try to send it again and watch the PS4 screen right away.

## Next steps

1. Confirm the test payload works on the console.
2. Port display: draw ps4os from our own code into the PS4 framebuffer
   (replacing VGA).
3. Port input: USB keyboard/controller via xHCI (replacing PS/2).
4. Boot the ps4os kernel itself as a payload via kexec (like ps4-linux-loader).
