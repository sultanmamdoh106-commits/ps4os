//! Console: VGA + serial output, keyboard + serial input queue, print macros.

use crate::cpu;
use crate::serial;
use crate::vga;
use core::fmt::{self, Write};

pub fn _print(args: fmt::Arguments) {
    let flags = cpu::irq_save_disable();
    let mut w = Writer;
    let _ = w.write_fmt(args);
    cpu::irq_restore(flags);
}

struct Writer;

impl fmt::Write for Writer {
    fn write_str(&mut self, s: &str) -> fmt::Result {
        for b in s.bytes() {
            put_byte(b);
        }
        Ok(())
    }
}

fn put_byte(b: u8) {
    vga::put_byte(b);
    if b == b'\n' {
        serial::write_byte(b'\r');
    }
    serial::write_byte(b);
}

#[macro_export]
macro_rules! kprint {
    ($($arg:tt)*) => {{
        $crate::console::_print(format_args!($($arg)*));
    }};
}

#[macro_export]
macro_rules! kprintln {
    () => {{
        $crate::console::_print(format_args!("\n"));
    }};
    ($($arg:tt)*) => {{
        $crate::console::_print(format_args!("{}\n", format_args!($($arg)*)));
    }};
}

/* ---------------- input queue ---------------- */

const INPUT_SIZE: usize = 64;
static mut INPUT: [u8; INPUT_SIZE] = [0; INPUT_SIZE];
static mut IN_HEAD: usize = 0;
static mut IN_TAIL: usize = 0;

pub fn push_input(c: u8) {
    let flags = cpu::irq_save_disable();
    unsafe {
        let next = (IN_HEAD + 1) % INPUT_SIZE;
        if next != IN_TAIL {
            INPUT[IN_HEAD] = c;
            IN_HEAD = next;
        }
    }
    cpu::irq_restore(flags);
}

pub fn pop_input() -> Option<u8> {
    let flags = cpu::irq_save_disable();
    let r = unsafe {
        if IN_TAIL == IN_HEAD {
            None
        } else {
            let c = INPUT[IN_TPRSNÂˆS—ÕRSH
S—ÕRS
ÈJH	HS”UÔÒV‘NÂˆÛÛYJÊBˆBˆNÂˆÜNŽš\œWÜ™\ÝÜ™J›YÜÊNÂˆ‚ŸB‚‹ËËÈ›ØÚÈ[[Û™HÚ\˜XÝ\ˆ\œš]™\È
Ù^X›Ø\™T”HÜˆÙ\šX[Ü
K‚œXˆ›ˆ™XYØÚ\Š
HOˆNÂˆÛÜÂˆYˆ]ÛÛYJÊHHÜÚ[œ]

HÂˆ™]\›ˆÎÂˆBˆYˆ]ÛÛYJÊHHÙ\šX[ŽžWÜ™XY

HÂˆ™]\›ˆÎÂˆBˆ[œØY™HÂˆÜNŽš[\œ\×Ù[˜X›J
NÂˆÜNŽš

NÂˆBˆBŸB