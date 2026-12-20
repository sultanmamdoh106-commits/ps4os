//! PS/2 keyboard driver (scancode set 1) on IRQ1.

use crate::console;
use crate::cpu;

const SCANCODE_MAP: [u8; 58] = [
    0, 27, b'1', b'2', b'3', b'4', b'5', b'6', b'7', b'8', b'9', b'0', b'-', b'=', 0x08, b'\t',
    b'q', b'w', b'e', b'r', b't', b'y', b'u', b'i', b'o', b'p', b'[', b']', b'\n', 0,
    b'a', b's', b'd', b'f', b'g', b'h', b'j', b'k', b'l', b';', b'\'', b'`', 0, b'\\',
    b'z', b'x', b'c', b'v', b'b', b'n', b'm', b',', b'.', b'/', 0, b'*', 0, b' ',
];

static mut SHIFT: bool = false;
static mut EXTENDED: bool = false;

pub fn init() {
    // Flush any pending byte so a stale IRQ does not appear later.
    unsafe {
        for _ in 0..16 {
            if (cpu::inb(0x64) & 1) != 0 {
                let _ = cpu::inb(0x60);
            }
        }
    }
}

pub fn on_irq() {
    let sc = unsafe { cpu::inb(0x60) };
    unsafe {
        if EXTENDED {
            EXTENDED = false;
            return;
        }
        if sc == 0xE0 {
            EXTENDED = true;
            return;
        }
        if sc == 0x2A || sc == 0x36 {
            SHIFT = true;
            return;
        }
        if sc == 0xAA || sc == 0xB6 {
            SHIFT = false;
            return;
        }
        if (sc & 0x80) != 0 {
            return; // key release
        }
        let code = sc as usize;
        if code >= SCANCODE_MAP.len() {
            return;
        }
        let mut ch = SCANCODE_MAP[code];
        if ch == 0 {
            return;
        }
        if SHIFT && ch.is_ascii_lowercase() {
            ch = ch.to_ascii_uppercase();
        }
        console::push_input(ch);
    }
}
