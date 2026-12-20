//! VGA text mode (80x25) driver at physical 0xB8000.

use core::ptr::{read_volatile, write_volatile};

const WIDTH: usize = 80;
const HEIGHT: usize = 25;
const BUFFER: *mut u16 = 0xB8000 as *mut u16;
const DEFAULT_COLOR: u8 = 0x07; // light grey on black

static mut ROW: usize = 0;
static mut COL: usize = 0;
static mut COLOR: u8 = DEFAULT_COLOR;

pub fn init() {
    clear();
}

pub fn clear() {
    unsafe {
        let blank = ((COLOR as u16) << 8) | (b' ' as u16);
        for i in 0..(WIDTH * HEIGHT) {
            write_volatile(BUFFER.add(i), blank);
        }
        ROW = 0;
        COL = 0;
        update_cursor();
    }
}

unsafe fn update_cursor() {
    let pos = (ROW * WIDTH + COL) as u16;
    crate::cpu::outb(0x3D4, 0x0F);
    crate::cpu::outb(0x3D5, (pos & 0xFF) as u8);
    crate::cpu::outb(0x3D4, 0x0E);
    crate::cpu::outb(0x3D5, ((pos >> 8) & 0xFF) as u8);
}

unsafe fn scroll() {
    for r in 1..HEIGHT {
        for c in 0..WIDTH {
            let v = read_volatile(BUFFER.add(r * WIDTH + c));
            write_volatile(BUFFER.add((r - 1) * WIDTH + c), v);
        }
    }
    let blank = ((COLOR as u16) << 8) | (b' ' as u16);
    for c in 0..WIDTH {
        write_volatile(BUFFER.add((HEIGHT - 1) * WIDTH + c), blank);
    }
    ROW = HEIGHT - 1;
    COL = 0;
}

pub fn put_byte(b: u8) {
    unsafe {
        match b {
            b'\n' => {
                COL = 0;
                ROW += 1;
            }
            b'\r' => {
                COL = 0;
            }
            0x08 => {
                if COL > 0 {
                    COL -= 1;
                    let attr = (COLOR as u16) << 8;
                    write_volatile(BUFFER.add(ROW * WIDTH + COL), attr | (b' ' as u16));
                }
            }
            _ => {
                let attr = (COLOR as u16) << 8;
                write_volatile(BUFFER.add(ROW * WIDTH + COL), attr | (b as u16));
                COL += 1;
                if COL >= WIDTH {
                    COL = 0;
                    ROW += 1;
                }
            }
        }
        if ROW >= HEIGHT {
            scroll();
        }
        update_cursor();
    }
}
