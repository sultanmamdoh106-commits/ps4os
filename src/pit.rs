//! 8253/8254 PIT timer: periodic IRQ0 ticks used for preemptive scheduling.

use crate::cpu;

pub const HZ: u32 = 100;
const PIT_BASE_FREQ: u32 = 1_193_182;

static mut TICKS: u64 = 0;

pub fn init(hz: u32) {
    let divisor = (PIT_BASE_FREQ / hz) as u16;
    unsafe {
        cpu::outb(0x43, 0x36); // channel 0, lobyte/hibyte, mode 3 square wave
        cpu::outb(0x40, (divisor & 0xFF) as u8);
        cpu::outb(0x40, (divisor >> 8) as u8);
    }
}

pub fn on_tick() {
    unsafe {
        TICKS = TICKS.wrapping_add(1);
    }
}

pub fn ticks() -> u64 {
    unsafe { TICKS }
}
