//! Physical frame allocator (bitmap, 4 KiB frames, first 1 GiB identity-mapped).

use crate::cpu;

pub const PAGE_SIZE: u64 = 4096;
/// We only handle RAM inside the first 1 GiB (identity map created at boot).
pub const MAX_FRAMES: usize = 1 << 18; // 262144 frames = 1 GiB
const BITMAP_SIZE: usize = MAX_FRAMES / 8;

static mut BITMAP: [u8; BITMAP_SIZE] = [0xFF; BITMAP_SIZE];
static mut TOTAL_FRAMES: u64 = 0;
static mut FREE_FRAMES: u64 = 0;
static mut HINT: usize = 1;

extern "C" {
    static _kernel_start: u8;
    static _bss_end: u8;
}

#[inline]
fn is_used(frame: usize) -> bool {
    unsafe { (BITMAP[frame / 8] & (1 << (frame % 8))) != 0 }
}

#[inline]
fn set_used(frame: usize, used: bool) {
    unsafe {
        let mask = 1u8 << (frame % 8);
        if used {
            BITMAP[frame / 8] |= mask;
        } else {
            BITMAP[frame / 8] &= !mask;
        }
    }
}

fn mark_free_range(base: u64, len: u64) {
    if len == 0 {
        return;
    }
    let start = (base + PAGE_SIZE - 1) / PAGE_SIZE;
    let end = ((base + len) / PAGE_SIZE).min(MAX_FRAMES as u64);
    let mut f = start;
    while f < end {
        let i = f as usize;
        if is_used(i) {
            set_used(i, false);
            unsafe {
                FREE_FRAMES += 1;
                TOTAL_FRAMES += 1;
            }
        }
        f += 1;
    }
}

fn reserve_range(base: u64, len: u64) {
    if len == 0 {
        return;
    }
    let start = base / PAGE_SIZE;
    let end = ((base + len + PAGE_SIZE - 1) / PAGE_SIZE).min(MAX_FRAMES as u64);
    let mut f = start;
    while f < end {
        let i = f as usize;
        if !is_used(i) {
            set_used(i, true);
            unsafe {
                FREE_FRAMES -= 1;
            }
        }
        f += 1;
    }
}

pub fn kernel_start() -> u64 {
    unsafe { core::ptr::addr_of!(_kernel_start) as u64 }
}

pub fn kernel_end() -> u64 {
    unsafe { core::ptr::addr_of!(_bss_end) as u64 }
}

pub fn init(mb: u64) {
    unsafe {
        FREE_FRAMES = 0;
        TOTAL_FRAMES = 0;
        HINT = 1;
        let mut i = 0;
        while i < BITMAP_SIZE {
            BITMAP[i] = 0xFF;
            i += 1;
        }
    }

    unsafe {
        let flags = core::ptr::read_unaligned(mb as *const u32);
        if (flags & (1 << 6)) != 0 {
            // Multiboot memory map (mmap_length at offset 44, mmap_addr at 48).
            let mmap_len = core::ptr::read_unaligned((mb + 44) as *const u32) as u64;
            let mmap_addr = core::ptr::read_unaligned((mb + 48) as *const u32) as u64;
            let mut ptr = mmap_addr;
            let end = mmap_addr + mmap_len;
            let mut guard = 0;
            while ptr < end && guard < 128 {
                let size = core::ptr::read_unaligned(ptr as *const u32) as u64;
                let base = core::ptr::read_unaligned((ptr + 4) as *const u64);
                let len = core::ptr::read_unaligned((ptr + 12) as *const u64);
                let typ = core::ptr::read_unaligned((ptr + 20) as *const u32);
                // Type 1 = available RAM. Skip the first 1 MiB (BIOS/VGA/low memory).
                if typ == 1 && base >= 0x100000 {
                    mark_free_range(base, len);
                }
                ptr += size + 4;
                guard += 1;
            }
        } else if (flags & 1) != 0 {
            // Fallback: mem_upper (KiB above 1 MiB) at offset 8.
            let mem_upper = core::ptr::read_unaligned((mb + 8) as *const u32) as u64;
            mark_free_range(0x100000, mem_upper * 1024);
        }

        // Reserve the kernel image, frame 0 and the Multiboot info page.
        let kstart = kernel_start();
        let kend = kernel_end();
        reserve_range(kstart, kend.saturating_sub(kstart));
        reserve_range(0, PAGE_SIZE);
        reserve_range(mb & !(PAGE_SIZE - 1), PAGE_SIZE);
    }
}

pub fn stats() -> (u64, u64) {
    unsafe { (TOTAL_FRAMES, FREE_FRAMES) }
}

/// Allocate one zeroed 4 KiB physical frame. Returns 0 on out-of-memory.
pub fn alloc_frame() -> u64 {
    let flags = cpu::irq_save_disable();
    let mut result = 0u64;
    unsafe {
        let mut f = HINT;
        let mut found: Option<usize> = None;
        let mut scanned = 0usize;
        while scanned < MAX_FRAMES {
            if !is_used(f) {
                found = Some(f);
                break;
            }
            f += 1;
            if f >= MAX_FRAMES {
                f = 0;
            }
            scanned += 1;
        }
        if let Some(frame) = found {
            set_used(frame, true);
            FREE_FRAMES -= 1;
            HINT = (frame + 1) % MAX_FRAMES;
            result = (frame as u64) * PAGE_SIZE;
            core::ptr::write_bytes(result as *mut u8, 0, PAGE_SIZE as usize);
        }
    }
    cpu::irq_restore(flags);
    result
}

pub fn free_frame(addr: u64) {
    let flags = cpu::irq_save_disable();
    unsafe {
        let frame = (addr / PAGE_SIZE) as usize;
        if frame < MAX_FRAMES && is_used(frame) {
            set_used(frame, false);
            FREE_FRAMES += 1;
        }
    }
    cpu::irq_restore(flags);
}
