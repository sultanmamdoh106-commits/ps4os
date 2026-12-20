#![no_std]
#![no_main]
#![allow(static_mut_refs)]
#![allow(dead_code)]

mod console;
mod cpu;
mod desktop;
mod font;
mod gdt;
mod gfx;
mod idt;
mod keyboard;
mod mouse;
mod memory;
mod pic;
mod pit;
mod ramfs;
mod serial;
mod shell;
mod task;
mod vga;

use core::panic::PanicInfo;

pub const OS_NAME: &str = "ps4os";
pub const OS_VERSION: &str = "0.1.0";

#[no_mangle]
pub extern "C" fn kmain(mb_info: u64) -> ! {
    vga::init();
    serial::init();

    kprintln!("==============================================");
    kprintln!("  {} {} - x86_64 bare-metal kernel (Rust, no_std)", OS_NAME, OS_VERSION);
    kprintln!("==============================================");
    kprintln!("[boot] Stage 1: Multiboot -> long mode -> Rust kernel OK");

    gdt::init();
    kprintln!("[boot] Stage 2: GDT + TSS loaded");
    idt::init();
    kprintln!("[boot] Stage 2: IDT loaded (exceptions + IRQ stubs)");
    pic::init();
    pit::init(pit::HZ);
    keyboard::init();
    kprintln!("[boot] Stage 2: PIC remapped, PIT {} Hz, PS/2 keyboard ready", pit::HZ);

    memory::init(mb_info);
    kprintln!("[boot] Stage 3: physical frame allocator + paging ready");

    task::init();
    kprintln!("[boot] Stage 4: preemptive scheduler ready");

    ramfs::init();
    kprintln!("[boot] Stage 5: RamFS mounted at /");

    cpu::interrupts_enable();
    kprintln!("[boot] interrupts enabled, boot complete.");
    kprintln!("");

    desktop::init();
    desktop::run();
}

#[panic_handler]
fn panic(info: &PanicInfo) -> ! {
    kprintln!("");
    kprintln!("!!! KERNEL PANIC !!!");
    kprintln!("{}", info);
    cpu::halt_loop();
}
