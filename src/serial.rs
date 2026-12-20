//! Serial port COM1 (0x3F8) driver: output + polled input.

use crate::cpu;

const COM1: u16 = 0x3F8;

pub fn init() {
    unsafe {
        cpu::outb(COM1 + 1, 0x00); // disable interrupts
        cpu::outb(COM1 + 3, 0x80); // enable DLAB
        cpu::outb(COM1 + 0, 0x03); // divisor 3 = 38400 baud
        cpu::outb(COM1 + 1, 0x00);
        cpu::outb(COM1 + 3, 0x03); // 8 bits, no parity, 1 stop bit
        cpu::outb(COM1 + 2, 0xC7); // enable FIFO
        cpu::outb(COM1 + 4, 0x0B); // IRQs enabled, RTS/DSR set
    }
}

pub fn write_byte(b: u8) {
    unsafe {
        while (cpu::inb(COM1 + 5) & 0x20) == 0 {}
        cpu::outb(COM1, b);
    }
}

pub fn try_read() -> Option<u8> {
    unsafe {
        if (cpu::inb(COM1 + 5) & 0x01) != 0 {
            Some(cpu::inb(COM1))
        } else {
            None
        }
    }
}

pub fn write_str(s: &str) {
    for b in s.bytes() {
        if b == b'\n' {
            write_byte(b'\r');
        }
        write_byte(b);
    }
}
