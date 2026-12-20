//! Interactive text shell with built-in commands (input from keyboard or COM1).

use crate::memory::paging;
use crate::{console, cpu, kprint, kprintln, memory, pit, ramfs, task};

pub fn run() -> ! {
    kprintln!("Type 'help' to list commands.");
    let mut line = [0u8; 128];
    let mut cwd: usize = 0;
    loop {
        kprint!("ps4os> ");
        let len = read_line(&mut line);
        if len == 0 {
            continue;
        }
        let s = core::str::from_utf8(&line[..len]).unwrap_or("");
        exec_line(s, &mut cwd);
    }
}

/// Run one shell command line. Used by the desktop terminal (and by `run`).
pub fn exec_line(line: &str, cwd: &mut usize) {
    let s = line.trim();
    if s.is_empty() {
        return;
    }
    let (cmd, rest) = split_first(s);
    if cmd == "clear" {
        crate::desktop::term_clear();
        return;
    }
    handle(cmd, rest, cwd);
}

fn read_line(buf: &mut [u8]) -> usize {
    let mut len = 0usize;
    loop {
        let c = console::read_char();
        match c {
            b'\r' | b'\n' => {
                kprintln!();
                return len;
            }
            0x08 | 0x7F => {
                if len > 0 {
                    len -= 1;
                    kprint!("\x08 \x08");
                }
            }
            c if (0x20..0x7F).contains(&c) => {
                if len < buf.len() {
                    buf[len] = c;
                    len += 1;
                    kprint!("{}", c as char);
                }
            }
            _ => {}
        }
    }
}

fn split_first(s: &str) -> (&str, &str) {
    match s.find(' ') {
        Some(i) => (&s[..i], s[i + 1..].trim_start()),
        None => (s, ""),
    }
}

fn handle(cmd: &str, rest: &str, cwd: &mut usize) {
    match cmd {
        "help" => help(),
        "echo" => kprintln!("{}", rest),
        "info" => info(),
        "uname" => kprintln!("ps4os 0.1.0 x86_64"),
        "mem" => mem(),
        "memtest" => {
            if paging::mem_test() {
                kprintln!("memtest: PASS (map 2 pages at {:#x}, write/read, translate, unmap)", 0x0000_4000_0000_0000u64);
            } else {
                kprintln!("memtest: FAIL");
            }
        }
        "ticks" => kprintln!("ticks = {} ({} Hz)", pit::ticks(), pit::HZ),
        "tasks" => tasks_list(),
        "spawn" => {
            let name = if rest.is_empty() { "worker" } else { rest };
            match task::spawn(name, task::worker_entry) {
                Some(id) => kprintln!("spawned task {} '{}'", id, name),
                None => kprintln!("spawn failed: no free task slots"),
            }
        }
        "kill" => match rest.trim().parse::<usize>() {
            Ok(id) => {
                if task::kill(id) {
                    kprintln!("killed task {}", id);
                } else {
                    kprintln!("kill failed: invalid task id");
                }
            }
            Err(_) => kprintln!("usage: kill <id>"),
        },
        "ls" => ls(if rest.is_empty() { None } else { Some(rest) }, *cwd),
        "cd" => cd(rest, cwd),
        "pwd" => pwd(*cwd),
        "mkdir" => mkdir(rest, *cwd),
        "touch" => touch(rest, *cwd),
        "rm" => rm(rest, *cwd),
        "cat" => cat(rest, *cwd),
        "write" => write(rest, *cwd),
        "poweroff" => {
            unsafe {
                cpu::outl(0xF4, 0x10);
            }
            kprintln!("poweroff requested");
            cpu::halt_loop();
        }
        "halt" => {
            kprintln!("halting");
            cpu::halt_loop();
        }
        "" => {}
        _ => kprintln!("unknown command: '{}' (try 'help')", cmd),
    }
}

fn help() {
    kprintln!("Available commands:");
    kprintln!("  help                - show this help");
    kprintln!("  clear               - clear the screen");
    kprintln!("  echo <text>         - print text");
    kprintln!("  info / uname        - system information");
    kprintln!("  mem                 - physical memory statistics");
    kprintln!("  memtest             - paging virtual memory test");
    kprintln!("  ticks               - timer ticks");
    kprintln!("  tasks / spawn / kill - task list and worker tasks");
    kprintln!("  ls [path]           - list directory");
    kprintln!("  cd <path> / pwd     - change / print working directory");
    kprintln!("  mkdir <dir>         - create directory");
    kprintln!("  touch <file>        - create empty file");
    kprintln!("  write <file> <text> - create/overwrite file");
    kprintln!("  cat <file>          - print file");
    kprintln!("  rm <name>           - remove file or empty directory");
    kprintln!("  poweroff / halt     - stop the machine");
}

fn info() {
    let (total, free, used) = memory::stats();
    kprintln!("ps4os 0.1.0 - x86_64 bare-metal kernel (Rust no_std)");
    kprintln!("boot: Multiboot 1 -> 32-bit protected mode -> long mode");
    kprintln!("memory: {} KiB total, {} KiB free, {} KiB used", total * 4, free * 4, used * 4);
    kprintln!("timer: PIT {} Hz, ticks = {}", pit::HZ, pit::ticks());
    kprintln!("filesystem: RamFS (/), nodes used: {}/{}", ramfs::used_nodes(), ramfs::MAX_NODES);
    kprintln!("scheduler: round-robin preemptive, task switches = {}", task::switches());
    kprintln!("active tasks = {}", task::active_count());
}

fn mem() {
    let (total, free, used) = memory::stats();
    kprintln!("physical frames (4 KiB):");
    kprintln!("  total = {} ({} KiB)", total, total * 4);
    kprintln!("  used  = {} ({} KiB)", used, used * 4);
    kprintln!("  free  = {} ({} KiB)", free, free * 4);
}

fn tasks_list() {
    kprintln!("ID  STATE    TICKS    NAME");
    for i in 0..task::MAX_TASKS {
        if let Some(t) = task::get(i) {
            let st = match t.state {
                task::State::Unused => continue,
                task::State::Ready => "ready",
                task::State::Running => "running",
                task::State::Dead => "dead",
            };
            kprintln!("{}   {:<8} {:<8} {}", i, st, t.ticks, task::name_of(&t.name));
        }
    }
    kprintln!("switches = {}, worker loops (total) = {}", task::switches(), task::worker_loops());
}

fn ls(path: Option<&str>, cwd: usize) {
    let target = match path {
        Some(p) => match ramfs::resolve(cwd, p) {
            Some(n) => n,
            None => {
                kprintln!("ls: {}: no such file or directory", p);
                return;
            }
        },
        None => cwd,
    };
    if !ramfs::is_dir(target) {
        kprintln!("{}", ramfs::node_name(target));
        return;
    }
    let mut count = 0usize;
    let mut idx = 0usize;
    while let Some(child) = ramfs::nth_child(target, idx) {
        let name = ramfs::node_name(child);
        if ramfs::is_dir(child) {
            kprint!("{}/  ", name);
        } else {
            kprint!("{}  ", name);
        }
        count += 1;
        idx += 1;
    }
    if count == 0 {
        kprintln!("(empty)");
    } else {
        kprintln!();
    }
}

fn cd(path: &str, cwd: &mut usize) {
    if path.is_empty() {
        *cwd = 0;
        return;
    }
    match ramfs::resolve(*cwd, path) {
        Some(n) if ramfs::is_dir(n) => *cwd = n,
        Some(_) => kprintln!("cd: {}: not a directory", path),
        None => kprintln!("cd: {}: no such directory", path),
    }
}

fn pwd(node: usize) {
    if node == 0 {
        kprintln!("/");
        return;
    }
    let mut buf = [0u8; 256];
    let mut pos = 256usize;
    let mut cur = node;
    loop {
        let name = ramfs::node_name(cur).as_bytes();
        if name.len() + 1 > pos {
            break;
        }
        pos -= name.len();
        buf[pos..pos + name.len()].copy_from_slice(name);
        let parent = ramfs::parent_of(cur);
        if pos == 0 {
            break;
        }
        pos -= 1;
        buf[pos] = b'/';
        if parent == 0 {
            break;
        }
        cur = parent;
    }
    if let Ok(s) = core::str::from_utf8(&buf[pos..]) {
        kprintln!("{}", s);
    }
}

fn mkdir(name: &str, cwd: usize) {
    if name.is_empty() {
        kprintln!("usage: mkdir <name>");
        return;
    }
    match ramfs::resolve_parent(cwd, name) {
        Some((parent, base)) => {
            if let Err(e) = ramfs::create(parent, base, true) {
                kprintln!("mkdir: {}: {}", name, e);
            }
        }
        None => kprintln!("mkdir: {}: invalid path", name),
    }
}

fn touch(name: &str, cwd: usize) {
    if name.is_empty() {
        kprintln!("usage: touch <file>");
        return;
    }
    let (parent, base) = match ramfs::resolve_parent(cwd, name) {
        Some(v) => v,
        None => {
            kprintln!("touch: {}: invalid path", name);
            return;
        }
    };
    match ramfs::find_child(parent, base) {
        Some(n) => {
            if ramfs::is_dir(n) {
                kprintln!("touch: {}: is a directory", name);
            } else {
                ramfs::truncate(n);
            }
        }
        None => {
            if let Err(e) = ramfs::create(parent, base, false) {
                kprintln!("touch: {}: {}", name, e);
            }
        }
    }
}

fn rm(name: &str, cwd: usize) {
    if name.is_empty() {
        kprintln!("usage: rm <name>");
        return;
    }
    match ramfs::resolve_parent(cwd, name) {
        Some((parent, base)) => {
            if let Err(e) = ramfs::remove(parent, base) {
                kprintln!("rm: {}: {}", name, e);
            }
        }
        None => kprintln!("rm: {}: invalid path", name),
    }
}

fn cat(name: &str, cwd: usize) {
    if name.is_empty() {
        kprintln!("usage: cat <file>");
        return;
    }
    let node = match ramfs::resolve(cwd, name) {
        Some(n) => n,
        None => {
            kprintln!("cat: {}: no such file", name);
            return;
        }
    };
    if ramfs::is_dir(node) {
        kprintln!("cat: {}: is a directory", name);
        return;
    }
    let data = ramfs::read_file(node);
    match core::str::from_utf8(data) {
        Ok(s) => {
            kprint!("{}", s);
            if !data.is_empty() && data[data.len() - 1] != b'\n' {
                kprintln!();
            }
        }
        Err(_) => kprintln!("<binary file, {} bytes>", data.len()),
    }
}

fn write(rest: &str, cwd: usize) {
    if rest.is_empty() {
        kprintln!("usage: write <file> <text>");
        return;
    }
    let (name, text) = split_first(rest);
    match ramfs::resolve_parent(cwd, name) {
        Some((parent, base)) => match ramfs::write_file(parent, base, text.as_bytes()) {
            Ok(n) => kprintln!("wrote {} byte(s) to {}", n, name),
            Err(e) => kprintln!("write: {}: {}", name, e),
        },
        None => kprintln!("write: {}: invalid path", name),
    }
}
