//! PS/2 mouse driver on IRQ12 (auxiliary port of the 8042 controller).

use crate::cpu;
use crate::gfx;

static mut X: i32 = gfx::W as i32 / 2;
static mut Y: i32 = gfx::H as i32 / 2;
static mut BTN: u8 = 0;
static mut EVENTS: u32 = 0;
static mut CYCLE: u8 = 0;
static mut PKT: [u8; 3] = [0; 3];

unsafe fn wait_write() {
    let mut t = 100_000u32;
    while t > 0 {
        t -= 1;
        if cpu::inb(0x64) & 0x02 == 0 {
            return;
        }
    }
}

unsafe fn wait_read() -> bool {
    let mut t = 100_000u32;
    while t > 0 {
        t -= 1;
        if cpu::inb(0x64) & 0x01 != 0 {
            return true;
        }
    }
    false
}

unsafe fn ctrl_cmd(cmd: u8) {
    wait_write();
    cpu::outb(0x64, cmd);
}

unsafe fn ctrl_write(val: u8) {
    ctrl_cmd(0x60);
    wait_write();
    cpu::outb(0x60, val);
}

unsafe fn mouse_write(val: u8) {
    ctrl_cmd(0xD4);
    wait_write();
    cpu::outb(0x60, val);
    if wait_read() {
        let _ = cpu::inb(0x60); // ACK
    }
}

pub fn init() {
    unsafe {
        // IRQ2 (cascade) and IRQ12 (auxiliary port) must be unmasked.
        crate::pic::unmask(2);
        crate::pic::unmask(12);

        for _ in 0..16 {
            if cpu::inb(0x64) & 0x01 != 0 {
                let _ = cpu::inb(0x60);
            }
        }

        ctrl_cmd(0xA8); // enable auxiliary (mouse) port
        // Controller configuration byte: IRQ1 + IRQ12 enabled, scan-code
        // translation on, both clocks enabled (0x43).
        ctrl_write(0x43);

        mouse_write(0xF6); // set defaults
        mouse_write(0xF4); // enable data reporting

        X = gfx::W as i32 / 2;
        Y = gfx::H as i32 / 2;
        BTN = 0;
        EVENTS = 0;
        CYCLE = 0;
    }
}

/// Called from the IRQ12 handler.
pub fn on_irq() {
    unsafe {
        let st = cpu::inb(0x64);
        if st & 0x01 == 0 {
            return;
        }
        let data = cpu::inb(0x60);
        // Only process auxiliary-port bytes (bit 5 of status).
        if st & 0x20 == 0 {
            return;
        }
        match CYCLE {
            0 => {
                // First byte must have bit 3 set.
                if data & 0x08 != 0 {
                    PKT[0] = data;
                    CYCLE = 1;
                }
            }
            1 => {
                PKT[1] = data;
                CYCLE = 2;
            }
            _ => {
                PKT[2] = data;
                CYCLE = 0;
                let p0 = PKT[0];
                let mut dx = PKT[1] as i32;
                if p0 & 0x10 != 0 {
                    dx -= 256;
                }
                let mut dy = PKT[2] as i32;
                if p0 & 0x20 != 0 {
                    dy -= 256;
                }
                X = (X + dx).clamp(0, gfx::W as i32 - 1);
                Y = (Y - dy).clamp(0, gfx::H as i32 - 1);
                BTN = p0 & 0x07;
                EVENTS = EVENTS.wrapping_add(1);
            }
        }
    }
}

/// Latest mouse state: (x, y, buttons bitmask, event counter).
pub fn state() -> (i32, i32, u8, u32) {
    unsafe { (X, Y, BTN, EVENTS) }
}
