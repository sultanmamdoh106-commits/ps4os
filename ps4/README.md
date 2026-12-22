# ps4os on real PS4 hardware — step 1: test payload

This folder starts the port of ps4os to a jailbroken PlayStation 4.

The first milestone is small: a payload that shows a message on the TV.
It proves that code built for this project can be loaded and run on the
console (userland ELF via GoldHEN / elfldr). It is **not** ps4os itself yet;
the kernel port (framebuffer, USB, memory map) comes next.

**Status:** the notification test payload was confirmed working on a real
PS4 Slim, firmware 9.00 (December 2026).

Important: a userland payload loaded by elfldr **cannot show an image on the
TV**. Its VideoOut calls may return success and SubmitFlip works, but the
home menu keeps drawing on the screen (the payload gets the notification
"ps4os screen test OK" and no picture). This was confirmed on the console.
To get a picture, the test must run as a foreground application: use the
fake PKG `ps4os_screen_app.pkg` (source in `screen_app/`).

## Requirements

- PS4 (Slim: southbridge Baikal or Belize), firmware **9.00**, jailbroken.
- GoldHEN running on the console.
- An ELF loader on the console: **elfldr** (listens on TCP port 9021).
  GoldHEN's own BinLoader (port 9090) takes `.bin` payloads, not this ELF.
  Load `elfldr.bin` once per boot, or use GoldHEN's ELF loader if it has one.
- A PC or Android phone (Termux) on the same network as the PS4.

## Files

- `hello_notify/main.c` — payload 1: sends a PS4 notification.
- `screen_test/main.c` — payload 2: VideoOut test ELF (returns success but
  shows no image because the home menu owns the TV).
- `screen_app/` — **screen test application (foreground fake PKG)**: draws the
  ps4os screen into VideoOut for ~20 seconds. This is the one that shows on TV.
- `system_app/` — **ps4os system application (foreground fake PKG)**: the full
  system: boot, desktop, terminal with on-screen keyboard, ramfs, files, tasks,
  settings, about. Title ID `PSYS00001`, package `ps4os_system.pkg`.
- `desktop_app/` — desktop test application (foreground fake PKG, old version).
- `desktop_test/main.c` — desktop drawing code (payload 3).
- `ps4os_hello.elf.gz.001..003` — prebuilt payload 1 (gzip + base64 parts).
- `ps4os_screen.elf.gz.001..004` — prebuilt payload 2 (gzip + base64 parts).
- `ps4os_desktop.elf.gz.001..002` — prebuilt payload 3 (gzip + base64 parts).
- `autoboot_payload/` — **autoboot payload (ELF)**: temporary payload that
  starts the installed ps4os System PKG through the launch service. Loaded
  by elfldr or GoldHEN AutoRun; nothing on the PS4 is changed.
- `ps4os_autoboot.elf` — prebuilt autoboot payload.
- `ps4os_screen_app.pkg` — prebuilt screen test application (fake PKG).
- `ps4os_system.pkg` — prebuilt **ps4os system application** (fake PKG).
- `ps4os_desktop_app.pkg` — prebuilt desktop test application (fake PKG).
- `send_to_ps4.py` — ready script: downloads the parts, checks the ELF, sends
  them, uploads the PKG, or reads the app log.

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

`--check` prints the state of ports 9021 (elfldr), 2121 (FTP) and
3232 (klog). Port 9090 (BinLoader) is skipped on purpose: a probe uses up the
BinLoader server. Send the payload to 9090 directly instead. If only FTP and
klog are open, GoldHEN is running but BinLoader is off: enable it in GoldHEN
settings (see below).

## Install the screen test app (fake PKG) — this one shows on the TV

1. On the PS4, enable GoldHEN **FTP Server** (port 2121).
2. On the PC/phone run:

```bash
python3 send_to_ps4.py 192.168.100.10 --pkg
```

   The script downloads `ps4os_screen_app.pkg` from this repo, checks its
   SHA256 and uploads it to `/data/pkg/ps4os_screen_app.pkg` on the PS4.
3. On the PS4: open **GoldHEN → Debug Settings → Package Installer**, set
   **Package Source** to `Hdd [hdd:/data/pkg/]` (or `All`), then open
   **Package Installer** and install `ps4os_screen_app.pkg`.
4. Launch **ps4os screen test** from the home screen.
5. Watch the TV: the ps4os screen appears for ~20 seconds, then the app exits
   to the home menu and shows the notification `ps4os screen test OK`.

If FTP is not available, download `ps4os_screen_app.pkg` from this folder,
copy it to a USB drive (exFAT/FAT32), and pick `Usb [usb:/]` as the Package
Source in step 3.

After the run, read the app log:

```bash
python3 send_to_ps4.py 192.168.100.10 --log
```

## ps4os boot app (fake PKG) — open `ps4os` to boot the system

`ps4os_boot.pkg` (source in `boot_app/`, TITLE_ID `PSYS00002`, name
**ps4os**) is a small boot app. Its only job is to boot the ps4os system:

1. It shows the ps4os boot screen (logo + progress bar).
2. It releases VideoOut.
3. It starts the installed system app (`ps4os System`, TITLE_ID `PSYS00001`)
   through the console's launcher service (`sceLncUtil`).
4. It ends itself cleanly (no error dialog).

If the system app is not installed, the boot app shows the error code on the
TV and on a notification, and retries. Close it with the PS button.

Install both apps, then open **ps4os** from the home screen:

```bash
python3 send_to_ps4.py 192.168.100.10 --system-pkg
python3 send_to_ps4.py 192.168.100.10 --boot-pkg
```

or copy `ps4os_system.pkg` and `ps4os_boot.pkg` to a USB drive. Install
them with GoldHEN -> Debug Settings -> Package Installer. The home screen
shows **ps4os** (boot app) and **ps4os System** (the system). Open **ps4os**.

Log of the boot app (shows the launch call and its result code):

```bash
python3 send_to_ps4.py 192.168.100.10 --boot-log
```

## ps4os autoboot payload (temporary) — start ps4os after GoldHEN

`ps4os_autoboot.elf` (source in `autoboot_payload/`) is a small temporary
payload. It does **not** replace anything on the PS4 and it is not installed.
It only asks the launch service (`sceLncUtilLaunchApp`, with GoldHEN's
jailbreak) to start the already installed `ps4os System` PKG, then it ends.
The system UI itself still runs from the fake PKG, because a plain payload
cannot draw on the TV (the home menu owns VideoOut).

Use it in one of these ways (install `ps4os_system.pkg` first):

1. Send it now (PC with elfldr running):

```bash
python3 send_to_ps4.py 192.168.100.10 --elfldr --autoboot
```

Important (GoldHEN BinLoader, port 9090): the server takes **one payload per
jailbreak**. An empty connection also uses it up. So do not test port 9090
with `--check` (the script now skips 9090) or with `nc`. If a send to 9090
fails: toggle BinLoader off and on in GoldHEN, then run
`--elfldr --autoboot` right away, without any check in between. After
`--elfldr` has loaded elfldr, send the autoboot payload to port 9021 only
(`--autoboot`, no second `--elfldr`).

2. GoldHEN AutoRun (GoldHEN 2.4b18.10 or newer) — ps4os starts by itself
   each time GoldHEN loads:
   - copy `ps4os_autoboot.elf` to `/data/payloads/` on the PS4 (FTP, port
     2121, or USB);
   - GoldHEN -> Utilities -> Payloader -> Launchpad: pick
     `ps4os_autoboot.elf` (runs it once now);
   - press Square on it to add it to AutoRun (saved in
     `/data/GoldHEN/payloads.ini`, line `/user/data/payloads/ps4os_autoboot.elf = 1`).

After that, each jailbreak opens ps4os directly. To remove it, delete the
line from GoldHEN's AutoRun list or the file. Logs: `/data/ps4os-boot.log`
and the PS4 notification show the launch result code.

## ps4os system app (fake PKG) — the full system

`ps4os_system.pkg` (source in `system_app/`, name **ps4os System**) is the
complete ps4os system in one app. It boots to a desktop and stays on the TV
until you close it (PS button -> Close Application). It does not exit by
itself. The **ps4os** boot app starts it for you.

What is inside (version 0.6.0):
- Full PS4 screen: the UI is drawn on a 640x360 frame and shown on the
  whole 1920x1080 screen (exact 3x scale, no black bars).
- Boot screen: ps4os logo, boot log, progress bar.
- Desktop: top panel (real clock HH:MM, FPS counter, hint), 8 icons in two
  columns, a taskbar at the bottom. Dark blue dithered wallpaper with a
  faint grid and a ps4os mark.
- Taskbar: Start button on the left, a button for every open window
  (click: focus, click again: minimize, click when minimized: restore),
  RAM usage on the right.
- Start menu: click **ps4os** on the taskbar (or press OPTIONS on the
  DualShock 4) to open it. Items: Terminal, Files, Tasks, Settings,
  About ps4os, Calculator, Clock, Snake.
- Windows: move a window by holding X on its title bar and moving the
  stick. `+` maximizes and restores it. The bottom-right grip resizes it.
  Red `x` closes it. O closes the window under the pointer. Window content
  is clipped to the window, so a small window never draws on the desktop.
- Terminal: interactive shell with an in-RAM filesystem. Press Triangle
  (or click the Terminal) to open the on-screen keyboard: d-pad/stick moves,
  X types, O closes the keyboard, OK runs the command, SHIFT gives capitals.
  Commands: help clear echo date uptime info uname mem ticks version
  tasks spawn <name> kill <id> ls [path] cd <dir> pwd mkdir <dir>
  touch <file> write <file> <text> cat <file> rm <name> whoami
  open term|files|tasks|settings|about|calc|clock|snake.
- Calculator: click the buttons; digits, decimal point, + - * /, C and =.
- Clock: big local time, date, UTC offset, uptime, FPS.
- Snake: click the game window (or press X) to start. D-pad turns the
  snake. Eat the red food to grow; hitting a wall or yourself ends the
  game. X restarts.
- USB mouse (libSceMouse): moves the pointer (delta / 2 on the 640x360
  frame). Left = click and drag windows, right = close the window under
  the pointer, middle = toggle the Start menu, back button = close the
  on-screen keyboard or the Start menu. Clicking the on-screen keyboard
  buttons also works.
- USB keyboard (libSceKeyboard, US layout): type in the Terminal
  directly (Enter runs, Backspace deletes, Delete clears the line),
  digits and + - * / . Enter in the Calculator, arrows/WASD and
  Enter/Space in Snake, F1 or Menu toggles the Start menu, Esc closes
  the on-screen keyboard or the Start menu. The taskbar shows `kbd` and
  `mouse` in green when they gave data.
- Files: browse the REAL PS4 filesystem with the kernel calls
  (sceKernelOpen / sceKernelGetdents / sceKernelRead / sceKernelStat).
  The root shows `/data`, `/mnt` (USB drives: usb0, usb1, ext0 ...) and
  `/app0`. Click a folder to enter it, click a text file to read it (first
  1.5 KB), click ".." to go up. This reads the same files you put on the
  console or on a USB drive.
- App files: the folder `/data/ps4os/apps` holds the desktop apps as plain
  files. At boot, and again about every 5 seconds, the system reads the
  folder and puts one icon per file on the desktop (right side). File
  format (plain text, one `key=value` per line):

  ```
  name=My app            (icon label, optional)
  open=about             (a built-in window: term files tasks settings
                          about calc clock snake)
  title=PSYS00002        (or: an installed PS4 app/game title id)
  ```

  A file with `title=` starts that installed title with the launch service
  (GoldHEN jailbreak + sceLncUtilLaunchApp, the same calls the boot app
  uses). The first start writes `/data/ps4os/apps/example.app`
  (`name=About ps4os` / `open=about`) so you can see the format on the PS4
  and copy it. Drop your own files there with FTP or a USB drive.
- Boot script: `/data/ps4os/boot.rc` holds shell commands, one per line
  (`#` starts a comment). The system runs them at boot, before the desktop
  is shown, for example `open files` or `open term`. The first start writes
  a template file.
- Tasks: live task list (desktop, terminal, files, workers), switches,
  uptime, FPS.
- Settings: cursor speed (slow/normal/fast), clock offset UTC+/-N,
  FPS display on/off. Click a line to change it. Saved in
  `/data/ps4os_settings.conf` and loaded again at the next start.
- About: version and console information.

Install (same steps as the other fake PKGs):

```bash
python3 send_to_ps4.py 192.168.100.10 --system-pkg
```

or copy `ps4os_system.pkg` to a USB drive. Then GoldHEN -> Debug Settings ->
Package Installer -> install `ps4os_system.pkg` -> launch **ps4os System**
from the home screen (or launch **ps4os**, the boot app, which starts it).

Read its log (if it fails, the log shows how far it got):

```bash
python3 send_to_ps4.py 192.168.100.10 --system-log
```

## Desktop test app (fake PKG) — stays on screen

`ps4os_desktop_app.pkg` (source in `desktop_app/`) draws the ps4os desktop
(top panel, icons, windows, cursor) and **stays on the TV** until you close
it (PS button -> Close Application). It does not exit by itself.

Controls (DualShock 4):
- Left stick / D-pad: move the mouse pointer.
- X (cross): click. Opens/focuses an app icon, focuses a window, or closes a
  window with its red x.
- O (circle): close the window under the pointer.

Live data on screen:
- Top panel: real time (HH:MM from the PS4 clock) and FPS counter.
- Files window: lists the entries of `/data`.
- Tasks window: uptime, FPS, time.
- Terminal: welcome text on start.

Only changed areas of the 320x200 frame are copied to the VideoOut buffers,
so moving the pointer runs at about 60 FPS.

1. Put the PKG on the PS4 with FTP:

```bash
python3 send_to_ps4.py 192.168.100.10 --desktop-pkg
```

   or copy `ps4os_desktop_app.pkg` to a USB drive.
2. Install it in GoldHEN -> Debug Settings -> Package Installer (same as the
   screen app; the app shows as **ps4os desktop test**).
3. Launch **ps4os desktop test** from the home screen.
4. To close it: press PS -> Close Application.

Read its log:

```bash
python3 send_to_ps4.py 192.168.100.10 --desktop-log
```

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

### Payloads (elfldr)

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

### Screen app (fake PKG)

1. Download the OpenOrbis PS4 toolchain release (Linux):
   `https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/latest/download/toolchain-llvm-18.tar.gz`
   and extract it; set `OO_PS4_TOOLCHAIN` to the `OpenOrbis/PS4Toolchain` folder.
2. Install LLVM 18 (`clang-18`, `lld-18`). PkgTool.Core needs `libssl1.1`
   (on Ubuntu 24.04 copy `libssl.so.1.1` and `libcrypto.so.1.1` into
   `LD_LIBRARY_PATH`).
3. Build:

```bash
export OO_PS4_TOOLCHAIN=/opt/OpenOrbis/PS4Toolchain
make -C ps4/screen_app        # -> ps4/screen_app/IV0000-PSOS00001_00-PSOSSCREEN000000.pkg
make -C ps4/desktop_app       # -> ps4/desktop_app/IV0000-PSOD00001_00-PSODDESKTOP00000.pkg
```

Note: `TITLE_ID` must be 4 uppercase letters followed by 5 digits
(`PSOS00001`). A digit in the letters part (for example `PS4O00001`) makes
Package Installer reject the PKG with `-2137456555`
(`SCE_BGFT_ERROR_INVALID_CONTENTID`).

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

Payload 2 and 3 (ELF via elfldr): they end with the success notification but
no image appears. Do not use them to test the display; use the screen app
(fake PKG) instead.

Screen app (`ps4os screen test`): the TV shows the ps4os screen (dark blue
background, two windows, big "ps4os" logo, progress bar) for about 20 seconds.
After that it closes VideoOut, returns to the home menu and shows:

```
ps4os screen test OK
Drawn to the PS4 framebuffer via VideoOut.
```

If the app fails, it shows a notification with the failing call and error code
(for example `sceVideoOutOpen failed (0x...)`). The log
`/data/ps4os-screen.log` records every step (`--log` reads it over FTP).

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
