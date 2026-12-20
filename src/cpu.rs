//! Low-level CPU helpers: port I/O, interrupt flags and control registers.

use core::arch::asm;

#[inline(always)]
pub unsafe fn inb(port: u16) -> u8 {
    let val: u8;
    asm!("in al, dx", out("al") val, in("dx") port, options(nomem, nostack, preserves_flags));
    val
}

#[inline(always)]
pub unsafe fn outb(port: u16, val: u8) {
    asm!("out dx, al", in("dx") port, in("al") val, options(nomem, nostack, preserves_flags));
}

#[inline(always)]
pub unsafe fn outw(port: u16, val: u16) {
    asm!("out dx, ax", in("dx") port, in("ax") val, options(nomem, nostack, preserves_flags));
}

#[inline(always)]
pub unsafe fn outl(port: u16, val: u32) {
    asm!("out dx, eax", in("dx") port, in("eax") val, options(nomem, nostack, preserves_flags));
}

#[inline(always)]
pub unsafe fn io_wait() {
    outb(0x80, 0);
}

pub fn interrupts_enable() {
    unsafe { asm!("sti", options(nomem, nostack, preserves_flags)); }
}

pub fn interrupts_disable() {
    unsafe { asm!("cli", options(nomem, nostack, preserves_flags)); }
}

#[inline]
pub unsafe fn hlt() {
    asm!("hlt", options(nomem, nostack, preserves_flags));
}

pub fn halt_loop() -> ! {
    loop {
        unsafe {
            asm!("cli", "hlt", options(nomem, nostack));
        }
    }
}

/// Save RFLAGS and disable interrupts. Use with `irq_restore`.
pub fn irq_save() -> u64 {
    let flags: u64;
    unsafe {
        asm!("pushfq", "pop {}", out(reg) flags, options(nomem, nostack));
    }
    flags
}

pub fn irq_restore(flags: u64) {
    unsafe {
        asm!("push {}", "popfq", in(reg) flags, options(nomem, nostack));
    }
}

/// Disable interrupts and return the previous RFLAGS value.
pub fn irq_save_disable() -> u64 {
    let flags = irq_save();
    interrupts_disable();
    flags
}

pub fn read_cr2() -> u64 {
    let v: u64;
    unsafe { asm!("mov {}, cr2", out(reg) v, options(nomem, nostack, preserves_flags)); }
    v
}

pub fn read_cr3() -> u64 {
    let v: u64;
    unsafe { asm!("mov {}, cr3", out(reg) v, options(nomem, nostack, preserves_flags)); }
    v
}

pub unsafe fn write_cr3(v: u64) {
    asm!("mov cr3, {}", in(reg) v, options(nostack));
}

pub unsafe fn invlpg(addr: u64) {
    asm!("invlpg [{}]", in(reg) addr, options(nostack, preserves_flags));
}
