//! GDT with kernel/user code+data segments and a 64-bit TSS.

use core::arch::asm;
use core::mem::size_of;

const KERNEL_CODE: u64 = 0x00AF_9A00_0000_FFFF;
const KERNEL_DATA: u64 = 0x00AF_9200_0000_FFFF;
const USER_DATA: u64 = 0x00AF_F200_0000_FFFF;
const USER_CODE: u64 = 0x00AF_FA00_0000_FFFF;

#[repr(C, packed)]
struct DescriptorTablePointer {
    limit: u16,
    base: u64,
}

#[repr(C, packed)]
struct Tss {
    reserved0: u32,
    rsp0: u64,
    rsp1: u64,
    rsp2: u64,
    reserved1: u64,
    ist: [u64; 7],
    reserved2: u64,
    reserved3: u16,
    iomap_base: u16,
}

static mut GDT: [u64; 7] = [0; 7];

static mut TSS: Tss = Tss {
    reserved0: 0,
    rsp0: 0,
    rsp1: 0,
    rsp2: 0,
    reserved1: 0,
    ist: [0; 7],
    reserved2: 0,
    reserved3: 0,
    iomap_base: 0,
};

static mut TSS_STACK: [u8; 4096] = [0; 4096];

pub fn init() {
    unsafe {
        let tss = core::ptr::addr_of_mut!(TSS);
        let stack_top = core::ptr::addr_of!(TSS_STACK) as u64 + 4096;
        (*tss).rsp0 = stack_top;
        (*tss).iomap_base = size_of::<Tss>() as u16;

        let base = tss as u64;
        let limit = (size_of::<Tss>() - 1) as u64;

        GDT[0] = 0;
        GDT[1] = KERNEL_CODE;
        GDT[2] = KERNEL_DATA;
        GDT[3] = USER_DATA;
        GDT[4] = USER_CODE;
        GDT[5] = (limit & 0xFFFF)
            | ((base & 0xFF_FFFF) << 16)
            | (0x89u64 << 40)
            | (((limit >> 16) & 0xF) << 48)
            | (((base >> 24) & 0xFF) << 56);
        GDT[6] = (base >> 32) & 0xFFFF_FFFF;

        let ptr = DescriptorTablePointer {
            limit: (size_of::<[u64; 7]>() - 1) as u16,
            base: core::ptr::addr_of!(GDT) as u64,
        };

        asm!(
            "lgdt [{ptr}]",
            "mov ax, 0x10",
            "mov ds, ax",
            "mov es, ax",
            "mov fs, ax",
            "mov gs, ax",
            "mov ss, ax",
            ptr = in(reg) &ptr,
            out("ax") _,
            options(nostack)
        );

        // Load task register with TSS selector 0x28 (entry 5).
        asm!("mov ax, 0x28", "ltr ax", out("ax") _, options(nomem, nostack));
    }
}

#[allow(dead_code)]
pub fn read_tr() -> u16 {
    let v: u16;
    unsafe { asm!("str {0:x}", out(reg) v, options(nomem, nostack, preserves_flags)); }
    v
}

#[allow(dead_code)]
pub fn kernel_cs() -> u16 {
    let v: u16;
    unsafe { asma!("mov {0:x}, cs", out(reg) v, options(nomem, nostack, preserves_flags)); }
    v
}
