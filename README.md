# ps4os — a small x86_64 OS kernel from scratch (Rust, no_std)

A bare-metal operating system kernel that is **not** based on Linux, POSIX, GNU
or any existing kernel code. It boots with Multiboot 1 in QEMU, enters long
mode, sets up GDT/IDT/PIC/PIT, manages physical and virtual memory, schedules
kernel tasks preemptively, runs a text shell and has an in-memory filesystem.

Target: **x86_64** (best for fast QEMU testing, Multiboot 1 flat binary).
Language: **Rust** (`no_std`, no external crates) + **x86 assembly** for boot
and interrupt/task-switch glue.

## Repository layout

```
ps4os/
├── build.sh              # compiles Rust staticlib, assembles boot.S, links, makes flat binary
├── linker.ld             # 1 MiB load address, .boot first, stack inside .bss
├── README.md
├── src/
│   ├── boot.S            # Multiboot header, 32->64 bit switch, ISR stubs, ISR table
│   ├── main.rs           # kmain: boot sequence + panic handler
│   ├── vga.rs            # 80x25 VGA text mode at 0xB8000 (scroll, cursor)
│   ├── serial.rs         # COM1 0x3F8 output + polled input (test/mirror console)
│   ├── console.rs        # console layer, input queue, kprint!/kprintln! macros
│   ├── cpu.rs            # port I/O, cli/sti, CR2/CR3, invlpg, RFLAGS save/restore
│   ├── gdt.rs            # GDT (kernel/user code+data) + 64-bit TSS
│   ├── idt.rs            # IDT, TrapFrame, exception/IRQ dispatcher
│   ├── pic.rs            # 8259 PIC remap (IRQ0..15 -> vectors 32..47)
│   ├── pit.rs            # 8253/8254 timer, 100 Hz tick
│   ├── keyboard.rs       # PS/2 keyboard, scancode set 1, IRQ1
│   ├── memory/
│   │   ├── mod.rs        # memory init + stats
│   │   ├── pfa.rs        # physical frame allocator (bitmap, 4 KiB frames, Multiboot mmap)
│   │   └── paging.rs     # 4-level paging, identity map 1 GiB, map/unmap/translate, memtest
│   ├── task.rs           # preemptive round-robin scheduler (8 tasks, 16 KiB stacks)
│   ├── ramfs.rs          # RamFS: hierarchical in-memory FS (32 nodes, 2 KiB/file)
│   ├── shell.rs          # interactive shell (commands used by the desktop terminal)
│   ├── gfx.rs            # VGA graphics mode 13h (320x200, 256 colors) + drawing primitives
│   ├── font.rs           # 5x7 bitmap font (ASCII 32..126)
│   ├── mouse.rs          # PS/2 mouse driver on IRQ12 (3-byte packets)
│   └── desktop.rs        # graphical desktop: panel, icons, windows, cursor, terminal
├── tools/
│   └── smoke_test.py     # automated QEMU test (serial + PS/2 keyboard + filesystem)
└── build/                # generated: libps4os.a, boot.o, kernel.elf, kernel.bin
```

## Build

Requirements: Rust (with `x86_64-unknown-none` target), binutils (`as`,
`objcopy`), `rust-lld` (comes with Rust), QEMU (`qemu-system-x86_64`).

```bash
# one-time
rustup target add x86_64-unknown-none

# build
cd ps4os
./build.sh
# -> build/kernel.bin (flat binary loaded at 0x100000)
```

`build.sh` runs:

```bash
rustc --edition 2021 --target x86_64-unknown-none --crate-type staticlib \
      -C opt-level=2 -C panic=abort -C code-model=small -C relocation-model=static \
      -C target-feature=-sse,-sse2,-avx src/main.rs -o build/libps4os.a
as --64 -o build/boot.o src/boot.S
<rust-lld> -flavor gnu -T linker.ld -o build/kernel.elf build/boot.o build/libps4os.a
objcopy -O binary build/kernel.elf build/kernel.bin
```

## Run on QEMU

```bash
qemu-system-x86_64 -m 128M -kernel build/kernel.bin \
    -display none -serial stdio -monitor none -no-reboot
```

Or with a window (VGA text mode) and QEMU monitor for the `poweroff` command:

```bash
qemu-system-x86_64 -m 128M -kernel build/kernel.bin \
    -device isa-debug-exit,iobase=0xf4,iosize=0x04
```

Input works from the **PS/2 keyboard** and from **COM1 serial** (characters
echo back). `poweroff` writes 0x10 to the isa-debug-exit port (exit code 33).

## Automated verification

```bash
python3 tools/smoke_test.py
```

The script boots QEMU headless, drives the shell over COM1, types commands
through the emulated PS/2 keyboard via the monitor `sendkey` command, checks
every milestone and verifies a clean `poweroff`. All checks currently pass:

```
== Boot ==             Stage 1..5 boot messages, shell prompt
== Shell basics ==     echo, help, info, uname, unknown command, ticks, clear
== Memory / paging ==  mem stats, memtest: PASS
== Scheduler ==        spawn w1/w2, tasks list, switches > 0, kill
== RamFS ==            ls, mkdir, cd, pwd, write, cat, touch, rm (file + non-empty dir)
== Keyboard ==         PS/2 input echoed and commands run from keyboard
== Poweroff ==         QEMU exits with code 33
```

> Note: with `-display none`, QEMU 8.2 holds `sendkey` events until the main
> loop wakes up. The test writes one backspace byte (a no-op when the line is
> empty) to the serial port to wake it; the scancodes then arrive over IRQ1.

---

## Milestone 1 — Multiboot boot + screen output

Files: `src/boot.S`, `linker.ld`, `src/main.rs`, `src/vga.rs`, `src/serial.rs`,
`src/console.rs`, `src/cpu.rs`.

- `boot.S` starts with a Multiboot 1 header (flags `0x00010003`: page align,
  memory info, a.out kludge) at 1 MiB. The 32-bit entry clears boot page
  tables, identity maps 0–1 GiB with 512 × 2 MiB pages, sets CR4.PAE,
  EFER.LME, CR0.PG and far-jumps to a 64-bit code segment.
- 64-bit entry sets segment registers, loads the stack (`_stack_top`) and
  calls Rust `kmain(multiboot_info_phys)`.
- `vga.rs` writes directly to the 0xB8000 text buffer (80×25, newline, CR,
  backspace, scrolling, hardware cursor). `serial.rs` mirrors all output to
  COM1 so the boot output can be captured headlessly.
- Stage 1 successfully prints the banner, it was verified in the QEMU log.

## Milestone 2 — GDT/IDT, interrupts, keyboard

Files: `src/gdt.rs`, `src/idt.rs`, `src/pic.rs`, `src/pit.rs`,
`src/keyboard.rs`, ISR stubs in `src/boot.S`.

- GDT: null, kernel code `0x08`, kernel data `0x10`, user data `0x18`, user
  code `0x20`, 16-byte TSS at `0x28` (with `rsp0` stack and I/O map base),
  loaded with `lgdt`, reloaded segments, `ltr`.
- IDT: 256 entries, vectors 0–47 point to assembly stubs from
  `isr_stub_table`. Exceptions push a dummy error code when the CPU does not;
  the common stub saves all 15 GPRs, calls `isr_handler(TrapFrame*)`, restores
  from the returned stack pointer and executes `iretq`.
- Exceptions print vector name, error code, RIP/CS/RFLAGS, registers and CR2
  (page fault) then halt.
- PIC remapped: master 0x20, slave 0x28; IRQ0 and IRQ1 unmasked. PIT channel 0
  runs at 100 Hz. Keyboard IRQ1 reads port 0x60, translates set-1 scancodes
  (with shift) and queues characters in the console input queue.
- Verification: boot prints `GDT + TSS loaded`, `IDT loaded`, `PIC remapped,
  PIT 100 Hz, PS/2 keyboard ready`; `ticks` increases; keyboard test passes.

## Milestone 3 — Memory management (physical + paging)

Files: `src/memory/mod.rs`, `src/memory/pfa.rs`, `src/memory/paging.rs`.

- Physical allocator: 1 bit per 4 KiB frame for the first 1 GiB (32 KiB
  bitmap in `.bss`). `pfa::init` reads the Multiboot memory map (type 1 =
  available RAM, skipping the first 1 MiB) or falls back to `mem_upper`, then
  reserves frame 0, the kernel image (`_kernel_start.._bss_end`) and the
  Multiboot info page. `alloc_frame` returns zeroed frames, `free_frame`
  returns them. Interrupts are disabled around allocator operations.
- Paging: builds new 4-level page tables, identity maps 0–1 GiB with 2 MiB
  pages (so all physical frames stay reachable), switches CR3. Then exposes
  `map_page`, `unmap_page`, `translate` for 4 KiB mappings, allocating
  intermediate tables from the frame allocator and using `invlpg`.
- `memtest` command maps two fresh frames at virtual `0x0000400000000000`,
  writes/reads two 64-bit magic values through the virtual mapping, checks
  `translate()` returns the physical frames, unmaps them and checks the
  translation is gone. Output: `memtest: PASS`. `mem`/`info` show
  total/free/used frames.

## Milestone 4 — Scheduler + shell

Files: `src/task.rs`, `src/shell.rs`, timer hook in `src/idt.rs`.

- Preemptive round-robin scheduler: up to 8 kernel tasks, each with its own
  16 KiB static stack. `spawn(name, entry)` places a fake `TrapFrame` on the
  task stack (RIP=entry, CS=0x08, SS=0x10, RFLAGS=0x202) and marks it Ready.
- Every timer IRQ calls `on_timer(rsp)`: saves the interrupted task's RSP and
  tick count, picks the next Ready task, and returns its saved RSP to the
  assembly stub, which restores registers and `iretq`s into it — true
  preemptive switching inside interrupt context. Task 0 is the shell.
- Shell: line editor (echo, backspace, CR/LF), reads from keyboard queue and
  serial polling, blocks with `hlt`. Commands: `help`, `clear`, `echo`,
  `info`, `uname`, `mem`, `memtest`, `ticks`, `tasks`, `spawn`, `kill`,
  `ls`, `cd`, `pwd`, `mkdir`, `touch`, `write`, `cat`, `rm`,
  `poweroff`, `halt`.
- Verification: `spawn w1`, `spawn w2` then `tasks` shows all three tasks
  with different tick counts, `switches` grows, `kill 2` removes a task.

## Milestone 5 — RamFS

Files: `src/ramfs.rs`, filesystem commands in `src/shell.rs`.

- In-memory hierarchical filesystem: static table of 32 nodes + 2 KiB data
  per node (64 KiB total in `.bss`). Node fields: used, is_dir, parent, name
  (24 bytes), length. Root node 0 is `/`.
- Operations: `resolve(cwd, path)` (absolute/relative, `.`/`..`),
  `resolve_parent`, `create`, `remove` (refuses non-empty directories),
  `find_child`, `nth_child`, `read_file`, `write_file` (truncate + overwrite),
  `truncate`.
- Shell commands support paths: `mkdir docs`, `cd docs`, `pwd` → `/docs`,
  `write note.txt hello from ps4os`, `cat note.txt`, `ls [path]`,
  `touch empty`, `rm docs/note.txt`, `rm docs` (fails while not empty).
- Data in RamFS is lost on reboot (by design, it is RAM-only).

## Milestone 6 — Graphical desktop

Files: `src/gfx.rs`, `src/font.rs`, `src/mouse.rs`, `src/desktop.rs`,
redirected console output in `src/console.rs`, IRQ12 hook in `src/idt.rs`.

After the boot messages, ps4os switches the VGA card to mode 13h
(320x200, 256 colors) with a custom palette and shows a desktop:

- Top panel: `ps4os desktop` and a clock (minutes:seconds from PIT ticks).
- Four desktop icons on the left: **Terminal**, **Files**, **Tasks**, **About**.
  Click an icon with the left mouse button to open its window.
- Windows have a title bar, a red close button and a drop shadow. Click a window
  to focus it, drag it by the title bar, close it with the red button.
  Up to four windows can be open; the focused window is drawn on top.
- **Terminal** runs the real ps4os shell inside the window: the console output
  sink is redirected to the terminal buffer (`console::set_sink(Sink::Terminal)`),
  and typed lines are executed with `shell::exec_line`. Output is still mirrored
  to COM1, so the automated test drives the same shell over serial.
- **Files** lists the RamFS root `/`, **Tasks** shows the scheduler tasks and
  counters, **About** shows version, free memory and uptime.
- PS/2 mouse: `mouse::init` enables the auxiliary port, writes controller
  config `0x43` (IRQ1 + IRQ12, translation on), then sends `0xF6`/`0xF4` to the
  mouse. IRQ12 (vector 44) assembles 3-byte packets into cursor position and
  button state. A software arrow cursor is drawn on top of the frame.
- Rendering uses a 64 KiB back buffer in `.bss`, copied to `0xA0000` with
  `rep movsb`. The desktop loop blocks with `hlt` and redraws only on input,
  window changes or once per second for the clock.

## Known limits / next ideas

- Single CPU, ring 0 only (no user mode / syscalls yet).
- Identity map and physical allocator cover the first 1 GiB only.
- RamFS is fixed-size (32 nodes, 2 KiB per file), no permissions.
- `rm` on a directory only removes empty directories; no recursive delete.
- No disk driver / persistent filesystem yet (FAT on ATA would be next).
- Desktop is 320x200 with 8x8 character cells and a 5x7 font; windows do not
  resize, and text inside windows is clipped to the screen, not the window.
- Keyboard shortcuts (Alt+Tab, etc.) and copy/paste are not implemented.
