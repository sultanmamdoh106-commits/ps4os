//! IDT, exception/IRQ dispatch, timer preemption hook.

use crate::cpu;
use crate::kprintln;
use crate::keyboard;
use crate::mouse;
use crate::pic;
use crate::pit;
use crate::task;
use core::arch::asm;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct TrapFrame {
    pub r15: u64,
    pub r14: u64,
    pub r13: u64,
    pub r12: u64,
    pub r11: u64,
    pub r10: u64,
    pub r9: u64,
    pub r8: u64,
    pub rbp: u64,
    pub rdi: u64,
    pub rsi: u64,
    pub rdx: u64,
    pub rcx: u64,
    pub rbx: u64,
    pub rax: u64,
    pub vector: u64,
    pub error_code: u64,
    pub rip: u64,
    pub cs: u64,
    pub rflags: u64,
    pub rsp: u64,
    pub ss: u64,
}

#[repr(C, packed)]
struct Idtr {
    limit: u16,
    base: u64,
}

#[repr(C)]
#[derive(Clone, Copy)]
struct IdtEntry {
    offset_low: u16,
    selector: u16,
    ist: u8,
    type_attr: u8,
    offset_mid: u16,
    offset_high: u32,
    zero: u32,
}

const EMPTY_ENTRY: IdtEntry = IdtEntry {
    offset_low: 0,
    selector: 0,
    ist: 0,
    type_attr: 0,
    offset_mid: 0,
    offset_high: 0,
    zero: 0,
};

static mut IDT: [IdtEntry; 256] = [EMPTY_ENTRY; 256];

extern "C" {
    static isr_stub_table: [u64; 48];
    static isr_0: u8; // only to keep the symbol referenced
}

pub fn init() {
    unsafe {
        let _ = isr_0 as *const u8;
        let table = core::ptr::addr_of!(isr_stub_table) as *const u64;
        for i in 0..256 {
            IDT[i] = EMPTY_ENTRY;
        }
        for i in 0..48 {
            let addr = *table.add(i);
            IDT[i] = IdtEntry {
                offset_low: (addr & 0xFFFF) as u16,
                selector: 0x08,
                ist: 0,
                type_attr: 0x8E, // present, DPL 0, 64-bit interrupt gate
                offset_mid: ((addr >> 16) & 0xFFFF) as u16,
                offset_high: ((addr >> 32) & 0xFFFF_FFFF) as u32,
                zero: 0,
            };
        }
        let ptr = Idtr {
            limit: (256 * 16 - 1) as u16,
            base: core::ptr::addr_of!(IDT) as u64,
        };
        asm!("lidt [{}]", in(reg) &ptr, options(readonly, nostack, preserves_flags));
    }
}

#[no_mangle]
pub extern "C" fn isr_handler(frame: *mut TrapFrame) -> u64 {
    let vec = unsafe { (*frame).vector };

    if vec < 32 {
        exception(frame as *const TrapFrame, vec);
    }

    match vec {
        32 => {
            pit::on_tick();
            pic::eoi(0);
            unsafe { task::on_timer(frame as u64) }
        }
        33 => {
            keyboard::on_irq();
            pic::eoi(1);
            frame as u64
        }
        44 => {
            mouse::on_irq();
            pic::eoi(12);
            frame as u64
        }
        34..=47 => {
            pic::eoi((vec - 32) as u8);
            frame as u64
        }
        _ => frame as u64,
    }
}

fn exception_name(vec: u64) -> &'static str {
    match vec {
        0 => "divide error",
        1 => "debug",
        2 => "NMI",
        3 => "breakpoint",
        4 => "overflow",
        5 => "bound range",
        6 => "invalid opcode",
        7 => "device not available",
        8 => "double fault",
        10 => "invalid TSS",
        11 => "segment not present",
        12 => "stack-segment fault",
        13 => "general protection fault",
        14 => "page fault",
        16 => "x87 floating point",
        17 => "alignment check",
        18 => "machine check",
        19 => "SIMD floating point",
        20 => "virtualization",
        21 => "control protection",
        _ => "unknown exception",
    }
}

fn exception(frame: *const TrapFrame, vec: u64) -> ! {
    let f = unsafe { &*frame };
    kprintln!("");
    kprintln!("!!! CPU EXCEPTION {}: {} !!!", vec, exception_name(vec));
    if vec == 14 {
        kprintln!("CR2 (fault address) = {:#x}", cpu::read_cr2());
    }
    kprintln!("error code = {:#x}", f.error_code);
    kprintln!("RIP = {:#x}  CS = {:#x}  RFLAGS = {:#x}", f.rip, f.cs, f.rflags);
    kprintln!("RAX = {:#x}  RBX = {:#x}  RCX = {:#x}  RDX = {:#x}", f.rax, f.rbx, f.rcx, f.rdx);
    kprintln!("System halted.");
    cpu::halt_loop();
}
