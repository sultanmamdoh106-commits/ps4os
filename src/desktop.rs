//! Graphical desktop: top panel with clock, desktop icons, movable windows
//! (Terminal, Files, Tasks, About), PS/2 mouse cursor and keyboard/serial input.

use crate::console;
use crate::cpu;
use crate::{kprint, kprintln};
use crate::gfx::{self, *};
use crate::memory;
use crate::mouse;
use crate::pit;
use crate::ramfs;
use crate::shell;
use crate::task;
use core::fmt::Write;

/* ---------------- terminal buffer ---------------- */

pub const TERM_COLS: usize = 41;
pub const TERM_LINES: usize = 96;

static mut TERM: [[u8; TERM_COLS]; TERM_LINES] = [[b' '; TERM_COLS]; TERM_LINES];
static mut TERM_ROW: usize = 0;
static mut TERM_COL: usize = 0;

static mut LINE_BUF: [u8; TERM_COLS] = [0; TERM_COLS];
static mut LINE_LEN: usize = 0;

fn term_reset() {
    unsafe {
        TERM = [[b' '; TERM_COLS]; TERM_LINES];
        TERM_ROW = 0;
        TERM_COL = 0;
        LINE_LEN = 0;
    }
}

fn term_scroll() {
    unsafe {
        for r in 1..TERM_LINES {
            TERM[r - 1] = TERM[r];
        }
        TERM[TERM_LINES - 1] = [b' '; TERM_COLS];
        TERM_ROW = TERM_LINES - 1;
    }
}

fn term_newline() {
    unsafe {
        TERM_COL = 0;
        TERM_ROW += 1;
        if TERM_ROW >= TERM_LINES {
            term_scroll();
        }
    }
}

/// Output byte sink for the console when the desktop is active.
pub fn term_put(b: u8) {
    unsafe {
        match b {
            b'\n' => term_newline(),
            b'\r' => TERM_COL = 0,
            0x08 => {
                if TERM_COL > 0 {
                    TERM_COL -= 1;
                    TERM[TERM_ROW][TERM_COL] = b' ';
                }
            }
            c if c >= 0x20 => {
                TERM[TERM_ROW][TERM_COL] = c;
                TERM_COL += 1;
                if TERM_COL >= TERM_COLS {
                    term_newline();
                }
            }
            _ => {}
        }
    }
}

/// Clear the terminal screen (used by the `clear` shell command).
pub fn term_clear() {
    term_reset();
    unsafe {
        DIRTY = true;
    }
}

/* ---------------- window state ---------------- */

const WIN_COUNT: usize = 4;
const K_TERM: usize = 0;
const K_FILES: usize = 1;
const K_TASKS: usize = 2;
const K_ABOUT: usize = 3;

#[derive(Clone, Copy)]
struct Win {
    open: bool,
    x: i32,
    y: i32,
    w: i32,
    h: i32,
    title: &'static str,
}

const fn make_win(x: i32, y: i32, w: i32, h: i32, title: &'static str) -> Win {
    Win {
        open: false,
        x,
        y,
        w,
        h,
        title,
    }
}

const DEFAULT_WINS: [Win; WIN_COUNT] = [
    make_win(62, 22, 252, 146, "Terminal"),
    make_win(72, 28, 172, 120, "Files - RamFS /"),
    make_win(80, 30, 190, 130, "Tasks"),
    make_win(90, 40, 190, 100, "About ps4os"),
];

const ICONS: [(i32, i32, usize, &str); 4] = [
    (12, 24, K_TERM, "Terminal"),
    (12, 58, K_FILES, "Files"),
    (12, 92, K_TASKS, "Tasks"),
    (12, 126, K_ABOUT, "About"),
];

static mut WINS: [Win; WIN_COUNT] = DEFAULT_WINS;
static mut ZORDER: [usize; WIN_COUNT] = [3, 2, 1, 0]; // back .. front
static mut FOCUS: i32 = 0;
static mut DRAG: i32 = -1;
static mut DRAG_DX: i32 = 0;
static mut DRAG_DY: i32 = 0;
static mut CWD: usize = 0;
static mut DIRTY: bool = true;
static mut LAST_SEC: u64 = u64::MAX;

fn bring_front(k: usize) {
    unsafe {
        let mut pos = 0usize;
        for i in 0..WIN_COUNT {
            if ZORDER[i] == k {
                pos = i;
                break;
            }
        }
        for i in pos..WIN_COUNT - 1 {
            ZORDER[i] = ZORDER[i + 1];
        }
        ZORDER[WIN_COUNT - 1] = k;
    }
}

fn open_window(k: usize) {
    unsafe {
        if !WINS[k].open {
            WINS[k] = DEFAULT_WINS[k];
            WINS[k].open = true;
        }
        bring_front(k);
        FOCUS = k as i32;
        DIRTY = true;
    }
}

/* ---------------- drawing ---------------- */

const PANEL_H: i32 = 14;

fn draw_panel() {
    fill_rect(0, 0, W as i32, PANEL_H, PANEL);
    fill_rect(0, PANEL_H - 1, W as i32, 1, PANEL_HI);
    text(4, 3, "ps4os", WHITE);
    text(38, 3, "desktop", LGRAY);

    let secs = pit::ticks() / 100;
    let mut mm = (secs / 60) % 100;
    let mut ss = secs % 60;
    let mut clock = [b'0'; 5];
    clock[0] = b'0' + (mm / 10) as u8;
    clock[1] = b'0' + (mm % 10) as u8;
    mm = 0;
    let _ = mm;
    clock[2] = b':';
    clock[3] = b'0' + (ss / 10) as u8;
    clock[4] = b'0' + (ss % 10) as u8;
    ss = 0;
    let _ = ss;
    let cx = W as i32 - 6 - 5 * 6;
    for (i, &b) in clock.iter().enumerate() {
        put_char(cx + i as i32 * 6, 3, b, WHITE);
    }
}

fn draw_icon(ix: i32, iy: i32, kind: usize, label: &str) {
    match kind {
        K_TERM => {
            fill_rect(ix, iy, 24, 22, TERM_BG);
            rect(ix, iy, 24, 22, LGRAY);
            text(ix + 4, iy + 7, ">_", GREEN);
        }
        K_FILES => {
            fill_rect(ix + 1, iy + 3, 10, 4, GOLD);
            fill_rect(ix + 1, iy + 6, 22, 14, YELLOW);
            rect(ix, iy + 2, 24, 19, INK);
        }
        K_TASKS => {
            fill_rect(ix, iy, 24, 22, PANEL);
            rect(ix, iy, 24, 22, LGRAY);
            fill_rect(ix + 3, iy + 14, 4, 5, GREEN);
            fill_rect(ix + 9, iy + 9, 4, 10, CYAN);
            fill_rect(ix + 15, iy + 5, 4, 14, YELLOW);
        }
        _ => {
            fill_rect(ix, iy, 24, 22, TITLE);
            rect(ix, iy, 24, 22, LGRAY);
            text(ix + 10, iy + 7, "i", WHITE);
        }
    }
    let lw = text_width(label);
    text(ix + 12 - lw / 2, iy + 24, label, LGRAY);
}

fn draw_icons() {
    for &(ix, iy, kind, label) in ICONS.iter() {
        draw_icon(ix, iy, kind, label);
    }
}

fn draw_window(k: usize) {
    let w = unsafe { WINS[k] };
    let focused = unsafe { FOCUS == k as i32 };
    // Drop shadow.
    fill_rect(w.x + 3, w.y + 3, w.w, w.h, SHADOW);
    fill_rect(w.x, w.y, w.w, w.h, WIN);
    rect(w.x, w.y, w.w, w.h, INK);
    fill_rect(
        w.x + 1,
        w.y + 1,
        w.w - 2,
        12,
        if focused { TITLE } else { TITLE_OFF },
    );
    text(w.x + 4, w.y + 4, w.title, WHITE);
    // Close button.
    fill_rect(w.x + w.w - 11, w.y + 3, 8, 8, RED);
    text(w.x + w.w - 9, w.y + 4, "x", WHITE);

    match k {
        K_TERM => draw_term_win(w),
        K_FILES => draw_files_win(w),
        K_TASKS => draw_tasks_win(w),
        _ => draw_about_win(w),
    }
}

fn draw_term_win(w: Win) {
    let cx = w.x + 1;
    let cy = w.y + 14;
    let cw = w.w - 2;
    let chh = w.h - 15;
    fill_rect(cx, cy, cw, chh, TERM_BG);
    let vis_rows = ((chh - 2) / 8).max(1) as usize;
    unsafe {
        let start = if TERM_ROW + 1 >= vis_rows {
            TERM_ROW + 1 - vis_rows
        } else {
            0
        };
        for r in start..=TERM_ROW {
            let row_y = cy + 2 + (r - start) as i32 * 8;
            let line = &TERM[r];
            let len = if r == TERM_ROW { TERM_COL } else { TERM_COLS };
            for c in 0..len {
                let ch = line[c];
                if ch != b' ' {
                    put_char(cx + 3 + c as i32 * 6, row_y, ch, TERM_FG);
                }
            }
        }
        if FOCUS == K_TERM as i32 {
            let cur_y = cy + 2 + (TERM_ROW - start) as i32 * 8;
            fill_rect(
                cx + 3 + TERM_COL as i32 * 6,
                cur_y + 7,
                5,
                1,
                TERM_FG,
            );
        }
    }
}

fn draw_files_win(w: Win) {
    fill_rect(w.x + 1, w.y + 14, w.w - 2, w.h - 15, WIN);
    let mut y = w.y + 17;
    let x = w.x + 5;
    text(x, y, "/", ACCENT);
    y += 9;
    let mut idx = 0usize;
    let mut shown = 0usize;
    while let Some(child) = ramfs::nth_child(0, idx) {
        if shown >= 8 {
            break;
        }
        let name = ramfs::node_name(child);
        let end = text(x, y, name, INK);
        if ramfs::is_dir(child) {
            text(end, y, "/", ACCENT);
        }
        y += 9;
        shown += 1;
        idx += 1;
    }
    if shown == 0 {
        text(x, y, "(empty)", DGRAY);
    }
}

struct StrBuf {
    buf: [u8; 64],
    len: usize,
}

impl StrBuf {
    fn new() -> Self {
        StrBuf {
            buf: [0; 64],
            len: 0,
        }
    }
    fn as_str(&self) -> &str {
        core::str::from_utf8(&self.buf[..self.len]).unwrap_or("")
    }
}

impl Write for StrBuf {
    fn write_str(&mut self, s: &str) -> core::fmt::Result {
        for &b in s.as_bytes() {
            if self.len < self.buf.len() {
                self.buf[self.len] = b;
                self.len += 1;
            }
        }
        Ok(())
    }
}

fn draw_tasks_win(w: Win) {
    fill_rect(w.x + 1, w.y + 14, w.w - 2, w.h - 15, WIN);
    let x = w.x + 5;
    let mut y = w.y + 17;
    text(x, y, "ID NAME      STATE    TICKS", ACCENT);
    y += 9;
    for i in 0..task::MAX_TASKS {
        if y > w.y + w.h - 20 {
            break;
        }
        if let Some(t) = task::get(i) {
            let st = match t.state {
                task::State::Unused => continue,
                task::State::Ready => "ready",
                task::State::Running => "running",
                task::State::Dead => "dead",
            };
            let mut line = StrBuf::new();
            let _ = write!(
                line,
                "{}  {:<9} {:<8} {}",
                i,
                task::name_of(&t.name),
                st,
                t.ticks
            );
            text(x, y, line.as_str(), INK);
            y += 9;
        }
    }
    let mut line = StrBuf::new();
    let _ = write!(
        line,
        "switches={} loops={}",
        task::switches(),
        task::worker_loops()
    );
    text(x, y, line.as_str(), DGRAY);
}

fn draw_about_win(w: Win) {
    fill_rect(w.x + 1, w.y + 14, w.w - 2, w.h - 15, WIN);
    let x = w.x + 5;
    let mut y = w.y + 17;
    let (total, free, _used) = memory::stats();
    let up = pit::ticks() / 100;
    let _ = total;
    let mut l2 = StrBuf::new();
    let _ = write!(l2, "mem free: {} KiB", free * 4);
    let mut l3 = StrBuf::new();
    let _ = write!(l3, "uptime: {} s", up);
    text(x, y, "ps4os 0.1.0 - x86_64 kernel", ACCENT);
    y += 10;
    text(x, y, "Rust no_std, Multiboot 1", INK);
    y += 9;
    text(x, y, "GDT/IDT/PIC/PIT, paging,", INK);
    y += 9;
    text(x, y, "preemptive tasks, RamFS", INK);
    y += 9;
    text(x, y, "and this graphical desktop.", INK);
    y += 11;
    text(x, y, l2.as_str(), DGRAY);
    y += 9;
    text(x, y, l3.as_str(), DGRAY);
}

const CURSOR: [&str; 17] = [
    "X          ",
    "XX         ",
    "X.X        ",
    "X..X       ",
    "X...X      ",
    "X....X     ",
    "X.....X    ",
    "X......X   ",
    "X.......X  ",
    "X........X ",
    "X.....XXXXX",
    "X..X..X    ",
    "X.X X..X   ",
    "XX  X..X   ",
    "X    X..X  ",
    "     X..X  ",
    "      XX   ",
];

fn draw_cursor() {
    let (mx, my, _, _) = mouse::state();
    for (row, line) in CURSOR.iter().enumerate() {
        for (col, ch) in line.bytes().enumerate() {
            match ch {
                b'X' => pixel(mx + col as i32, my + row as i32, BLACK),
                b'.' => pixel(mx + col as i32, my + row as i32, WHITE),
                _ => {}
            }
        }
    }
}

fn draw() {
    clear(BG);
    // Subtle darker band at the bottom of the wallpaper.
    fill_rect(0, 150, W as i32, 50, BG2);
    fill_rect(0, 18, W as i32, 1, BG2);
    draw_icons();
    for pos in 0..WIN_COUNT {
        let k = unsafe { ZORDER[pos] };
        if unsafe { WINS[k].open } {
            draw_window(k);
        }
    }
    draw_panel();
    draw_cursor();
    present();
    unsafe {
        DIRTY = false;
    }
}

/* ---------------- input ---------------- */

fn handle_key(c: u8) {
    unsafe {
        if !WINS[K_TERM].open {
            return;
        }
        FOCUS = K_TERM as i32;
        match c {
            b'\r' | b'\n' => {
                term_put(b'\n');
                let len = LINE_LEN;
                LINE_LEN = 0;
                let mut tmp = [0u8; TERM_COLS];
                let mut i = 0;
                while i < len {
                    tmp[i] = LINE_BUF[i];
                    i += 1;
                }
                let s = match core::str::from_utf8(&tmp[..len]) {
                    Ok(s) => s,
                    Err(_) => "",
                };
                shell::exec_line(s, &mut CWD);
                kprint!("ps4os> ");
            }
            0x08 | 0x7F => {
                if LINE_LEN > 0 {
                    LINE_LEN -= 1;
                    term_put(0x08);
                }
            }
            c if (0x20..0x7F).contains(&c) => {
                if LINE_LEN < TERM_COLS - 1 {
                    LINE_BUF[LINE_LEN] = c;
                    LINE_LEN += 1;
                    term_put(c);
                }
            }
            _ => {}
        }
        DIRTY = true;
    }
}

fn handle_mouse(mx: i32, my: i32, btn: u8, prev_btn: u8) {
    unsafe {
        let pressed = (btn & 1) != 0;
        let was = (prev_btn & 1) != 0;
        if pressed && !was {
            // Desktop icons first.
            for &(ix, iy, kind, _) in ICONS.iter() {
                if mx >= ix && mx < ix + 24 && my >= iy && my < iy + 24 {
                    open_window(kind);
                    return;
                }
            }
            // Windows, from front to back.
            for pos in (0..WIN_COUNT).rev() {
                let k = ZORDER[pos];
                let w = WINS[k];
                if !w.open {
                    continue;
                }
                if mx >= w.x && mx < w.x + w.w && my >= w.y && my < w.y + w.h {
                    bring_front(k);
                    FOCUS = k as i32;
                    if mx >= w.x + w.w - 11 && mx < w.x + w.w - 3 && my >= w.y + 3 && my < w.y + 11
                    {
                        WINS[k].open = false;
                        FOCUS = -1;
                        DRAG = -1;
                    } else if my < w.y + PANEL_H {
                        DRAG = k as i32;
                        DRAG_DX = mx - w.x;
                        DRAG_DY = my - w.y;
                    }
                    DIRTY = true;
                    return;
                }
            }
            FOCUS = -1;
            DIRTY = true;
        } else if pressed && was {
            if DRAG >= 0 {
                let k = DRAG as usize;
                let w = &mut WINS[k];
                let nx = mx - DRAG_DX;
                let ny = my - DRAG_DY;
                w.x = nx.clamp(-w.w + 48, W as i32 - 48);
                w.y = ny.clamp(PANEL_H, H as i32 - 16);
                DIRTY = true;
            }
        } else if !pressed && was {
            DRAG = -1;
        }
    }
}

/* ---------------- init + main loop ---------------- */

pub fn init() {
    mouse::init();
    gfx::init();
    console::set_sink(console::Sink::Terminal);
    term_reset();
    unsafe {
        WINS = DEFAULT_WINS;
        WINS[K_TERM].open = true;
        ZORDER = [3, 2, 1, 0];
        FOCUS = K_TERM as i32;
        LAST_SEC = u64::MAX;
    }
    kprintln!("[desktop] ps4os graphical desktop (VGA 320x200, mode 13h)");
    kprintln!("Icons: Terminal, Files, Tasks, About.");
    kprintln!("Click an icon to open a window; drag by the title bar.");
    kprintln!("Terminal runs the ps4os shell: type 'help' and press Enter.");
    kprint!("ps4os> ");
}

pub fn run() -> ! {
    let mut last_ev: u32 = u32::MAX;
    let mut last_btn: u8 = 0;
    loop {
        let mut dirty = false;
        // Keyboard queue (IRQ1) and serial (COM1) input.
        loop {
            let c = match console::pop_input() {
                Some(c) => c,
                None => match crate::serial::try_read() {
                    Some(c) => c,
                    None => break,
                },
            };
            handle_key(c);
            dirty = true;
        }
        // Mouse state.
        let (mx, my, btn, ev) = mouse::state();
        if ev != last_ev {
            handle_mouse(mx, my, btn, last_btn);
            last_ev = ev;
            last_btn = btn;
            dirty = true;
        }
        // Clock refresh once per second.
        let sec = pit::ticks() / 100;
        unsafe {
            if sec != LAST_SEC {
                LAST_SEC = sec;
                dirty = true;
            }
        }
        if dirty || unsafe { DIRTY } {
            draw();
        }
        unsafe {
            cpu::interrupts_enable();
            cpu::hlt();
        }
    }
}
