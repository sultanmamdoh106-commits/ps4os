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
  Start it from GoldHEN (ElfLoader/BinLoader) once per boot.
- A PC on the same network as the PS4.

## Files

- `hello_notify/main.c` — payload source: sends a PS4 system notification
  (`sceKernelSendNotificationRequest`).
- `hello_notify/Makefile` — build with ps4-payload-sdk.
- `ps4os_hello.elf` — prebuilt payload (ready to send). It is not stored as a
  single file in git; it is stored as three base64 parts (see below).
- `ps4os_hello.elf.gz.001`, `.002`, `.003` — the same prebuilt payload,
  gzip-compressed and split into three base64 text parts.

## Get the prebuilt payload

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

## Send the payload to the PS4

The console used for this test has the IP address **192.168.100.10**.
Change it if your router gives the PS4 another address
(Settings -> Network -> View Connection Status on the PS4).

With elfldr running on the console (port 9021), from the PC:

```bash
nc -q0 192.168.100.10 9021 < ps4/ps4os_hello.elf
```

or with curl:

```bash
curl --data-binary @ps4/ps4os_hello.elf "http://192.168.100.10:9021/ps4os_hello.elf"
```

or with Python (any PC with Python 3):

```python
import socket
data = open("ps4os_hello.elf", "rb").read()
s = socket.create_connection(("192.168.100.10", 9021), timeout=10)
s.sendall(data)
s.shutdown(socket.SHUT_WR)
s.close()
```

If elfldr is not running yet, send it to GoldHEN's payload loader first
(GoldHEN -> Servers/Payloader settings; port 9090 for `.bin` payloads, or the
ELF loader page), then send `ps4os_hello.elf` as above.

## Expected result

A popup notification appears on the TV:

```
ps4os test payload
Hello from ps4os on PS4 (firmware 9.00)!
```

If nothing appears: make sure GoldHEN is active, elfldr is listening on 9021,
and the PC and PS4 are on the same network.

## Next steps

1. Confirm the test payload works on the console.
2. Port display: draw ps4os from our own code into the PS4 framebuffer
   (replacing VGA).
3. Port input: USB keyboard/controller via xHCI (replacing PS/2).
4. Boot the ps4os kernel itself as a payload via kexec (like ps4-linux-loader).
