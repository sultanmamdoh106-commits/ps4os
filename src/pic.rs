//! 8259 PIC driver (remap IRQ 0..15 to vectors 32..47).

use crate::cpu;

const PIC1_CMD: u16 = 0x20;
const PIC1_DATA: u16 = 0x21;
const PIC2_CMD: u16 = 0xA0;
const PIC2_DATA: u16 = 0xA1;

pub fn init() {
    unsafe {
        cpu::outb(PIC1_CMD, 0x11);
        cpu::io_wait();
        cpu::outb(PIC2_CMD, 0x11);
        cpu::io_wait();
        cpu::outb(PIC1_DATA, 0x20); // master offset = 32
        cpu::io_wait();
        cpu::outb(PIC2_DATA, 0x28); // slave offset = 40
        cpu::io_wait();
        cpu::outb(PIC1_DATA, 0x04); // slave on IRQ2
        cpu::io_wait();
        cpu::outb(PIC2_DATA, 0x02);
        cpu::io_wait();
        cpu::outb(PIC1_DATA, 0x01); // 8086 mode
        cpu::io_wait();
        cpu::outb(PIC2_DATA, 0x01);
        cpu::io_wait();
        // Mask everything except IRQ0 (timer) and IRQ1 (keyboard).
        cpu::outb(PIC1_DATA, 0xFC);
        cpu::outb(PIC2_DATA, 0xFF);
    }
}

pub fn eoi(irq: u8) {
    unsafe {
        if irq >= 8 {
            cpu::outb(PIC2_CMD, 0x20);
        }
        cpu::outb(PIC1_CMD, 0x20);
    }
}

#[allow(dead_code)]
pub fn unmask(irq: u8) {
    unsafe {
        let (port, bit) = if irq < 8 {
            (PIC1_DATA, irq)
        } else {
            (PIC2_DATA, irq - 8)
        };
        let mask = cpu::inb(port) & !(1 << bit);
        cpu::outb(port, mask);
    }
}

pub fn mask_irq(irq: u8) {
    unsafe {
        let (port, bit) = if irq < 8 {
            (PIC1_DATA, irq)
        } else {
            (PIC2_DATA, irq - 8)
        };
        let mask = cpu::inb(port) | (1 << bit);
        cpu::outb(port, mask);
    }
}
