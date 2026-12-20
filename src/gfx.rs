//! VGA graphics mode 13h (320x200, 256 colors) driver with a back buffer,
//! basic drawing primitives and 5x7 bitmap text.

use crate::cpu;
use crate::font;
use core::arch::asm;

pub const W: usize = 320;
pub const H: usize = 200;
const FB: usize = 0xA0000;

// Palette indices (see PALETTE below).
pub const BLACK: u8 = 0;
pub const WHITE: u8 = 1;
pub const LGRAY: u8 = 2;
pub const DGRAY: u8 = 3;
pub const BG: u8 = 4;
pub const BG2: u8 = 5;
pub const PANEL: u8 = 6;
pub const PANEL_HI: u8 = 7;
pub const WIN: u8 = 8;
pub const TITLE: u8 = 9;
pub const TITLE_OFF: u8 = 10;
pub const RED: u8 = 11;
pub const INK: u8 = 12;
pub const ACCENT: u8 = 13;
pub const GREEN: u8 = 14;
pub const YELLOW: u8 = 15;
pub const CYAN: u8 = 16;
pub const GOLD: u8 = 17;
pub const TERM_BG: u8 = 18;
pub const TERM_FG: u8 = 19;
pub const SHADOW: u8 = 20;

// 6-bit RGB values (0..63) for the custom palette.
const PALETTE: [(u8, u8, u8); 21] = [
    (0, 0, 0),     // 0  BLACK
    (63, 63, 63),  // 1  WHITE
    (48, 52, 56),  // 2  LGRAY
    (24, 28, 36),  // 3  DGRAY
    (10, 22, 44),  // 4  BG (desktop)
    (4, 12, 28),   // 5  BG2 (shadow / stripes)
    (20, 32, 52),  // 6  PANEL
    (46, 62, 86),  // 7  PANEL_HI
    (60, 60, 56),  // 8  WIN
    (16, 44, 60),  // 9  TITLE (active)
    (34, 42, 52),  // 10 TITLE_OFF
    (58, 18, 18),  // 11 RED (close button)
    (6, 10, 16),   // 12 INK (text / borders on light)
    (20, 58, 60),  // 13 ACCENT
    (28, 58, 28),  // 14 GREEN
    (60, 54, 18),  // 15 YELLOW
    (24, 56, 60),  // 16 CYAN
    (52, 40, 12),  // 17 GOLD
    (4, 6, 10),    // 18 TERM_BG
    (40, 58, 36),  // 19 TERM_FG
    (22, 26, 34),  // 20 SHADOW
];

static mut BACK: [u8; W * H] = [0; W * H];

/// Switch VGA to mode 13h (320x200, 256 colors) and load the palette.
pub fn init() {
    unsafe {
        // Misc output: 25 MHz dot clock, color, 320x200.
        cpu::outb(0x3C2, 0x63);

        // Sequencer registers.
        let seq: [u8; 5] = [0x03, 0x01, 0x0F, 0x00, 0x0E];
        for (i, v) in seq.iter().enumerate() {
            cpu::outb(0x3C4, i as u8);
            cpu::outb(0x3C5, *v);
        }

        // CRTC: unlock CR0..CR7, then program for 320x200 mode 13h.
        cpu::outb(0x3D4, 0x11);
        let v = cpu::inb(0x3D5) & 0x7F;
        cpu::outb(0x3D4, 0x11);
        cpu::outb(0x3D5, v);
        let crtc: [u8; 25] = [
            0x5F, 0x4F, 0x50, 0x82, 0x54, 0x80, 0xBF, 0x1F, 0x00, 0x41, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x9C, 0x0E, 0x8F, 0x28, 0x40, 0x96, 0xB9, 0xA3, 0xFF,
        ];
        for (i, val) in crtc.iter().enumerate() {
            cpu::outb(0x3D4, i as u8);
            cpu::outb(0x3D5, *val);
        }

        // Graphics controller registers.
        let gc: [u8; 9] = [0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x05, 0x0F, 0xFF];
        for (i, val) in gc.iter().enumerate() {
            cpu::outb(0x3CE, i as u8);
            cpu::outb(0x3CF, *val);
        }

        // Attribute controller: 256-color graphics mode.
        let _ = cpu::inb(0x3DA); // reset flip-flop
        cpu::outb(0x3C0, 0x10); // mode control index
        cpu::outb(0x3C0, 0x41); // graphics mode + 8-bit color
        cpu::outb(0x3C0, 0x11);
        cpu::outb(0x3C0, 0x00); // overscan
        cpu::outb(0x3C0, 0x12);
        cpu::outb(0x3C0, 0x0F); // color plane enable
        cpu::outb(0x3C0, 0x13);
        cpu::outb(0x3C0, 0x00); // horizontal panning
        cpu::outb(0x3C0, 0x14);
        cpu::outb(0x3C0, 0x00); // vertical panning
        for i in 0..16u8 {
            cpu::outb(0x3C0, i);
            cpu::outb(0x3C0, i);
        }
        cpu::outb(0x3C0, 0x20); // enable video output

        // DAC palette.
        for (i, &(r, g, b)) in PALETTE.iter().enumerate() {
            cpu::outb(0x3C8, i as u8);
            cpu::outb(0x3C9, r);
            cpu::outb(0x3C9, g);
            cpu::outb(0x3C9, b);
        }
    }
    clear(BG);
}

pub fn clear(color: u8) {
    unsafe {
        for p in BACK.iter_mut() {
            *p = color;
        }
    }
}

#[inline]
pub fn pixel(x: i32, y: i32, color: u8) {
    if x < 0 || y < 0 || x >= W as i32 || y >= H as i32 {
        return;
    }
    unsafe {
        BACK[y as usize * W + x as usize] = color;
    }
}

pub fn fill_rect(x: i32, y: i32, w: i32, h: i32, color: u8) {
    if w <= 0 || h <= 0 {
        return;
    }
    let x0 = x.max(0);
    let y0 = y.max(0);
    let x1 = (x + w).min(W as i32);
    let y1 = (y + h).min(H as i32);
    if x0 >= x1 || y0 >= y1 {
        return;
    }
    unsafe {
        for yy in y0..y1 {
            let row = yy as usize * W;
            for xx in x0..x1 {
                BACK[row + xx as usize] = color;
            }
        }
    }
}

pub fn rect(x: i32, y: i32, w: i32, h: i32, color: u8) {
    fill_rect(x, y, w, 1, color);
    fill_rect(x, y + h - 1, w, 1, color);
    fill_rect(x, y, 1, h, color);
    fill_rect(x + w - 1, y, 1, h, color);
}

pub fn put_char(x: i32, y: i32, ch: u8, color: u8) {
    let idx = if ch >= font::FIRST_CHAR && ch <= font::LAST_CHAR {
        (ch - font::FIRST_CHAR) as usize
    } else {
        (b'?' - font::FIRST_CHAR) as usize
    };
    let glyph = &font::FONT[idx];
    for col in 0..font::GLYPH_W {
        let bits = glyph[col as usize];
        for row in 0..font::GLYPH_H {
            if (bits >> row) & 1 != 0 {
                pixel(x + col, y + row, color);
            }
        }
    }
}

/// Draw a string with the 5x7 font. Returns the x coordinate after the last char.
pub fn text(x: i32, y: i32, s: &str, color: u8) -> i32 {
    let mut cx = x;
    for &b in s.as_bytes() {
        if b >= 0x20 {
            put_char(cx, y, b, color);
        }
        cx += 6;
    }
    cx
}

pub fn text_width(s: &str) -> i32 {
    s.len() as i32 * 6
}

/// Copy the back buffer to the VGA framebuffer at 0xA0000.
pub fn present() {
    unsafe {
        let src = core::ptr::addr_of!(BACK) as *const u8;
        let dst = FB as *mut u8;
        asm!(
            "cld",
            "rep movsb",
            in("rdi") dst,
            in("rsi") src,
            in("rcx") W * H,
            options(nostack, preserves_flags)
        );
    }
}
