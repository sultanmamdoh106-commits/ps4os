//! 4-level x86_64 paging. Identity maps the first 1 GiB with 2 MiB pages,
//! then supports 4 KiB virtual mappings through map_page()/unmap_page().

use super::pfa::{self, PAGE_SIZE};
use crate::cpu;

pub const PAGE_PRESENT: u64 = 1 << 0;
pub const PAGE_WRITABLE: u64 = 1 << 1;
pub const PAGE_USER: u64 = 1 << 2;
pub const PAGE_HUGE: u64 = 1 << 7;
pub const PAGE_NX: u64 = 1 << 63;

const ADDR_MASK: u64 = 0x000F_FFFF_FFFF_F000;
const TEST_VADDR: u64 = 0x0000_4000_0000_0000;

static mut ROOT: u64 = 0;

pub fn root_phys() -> u64 {
    unsafe { ROOT }
}

pub fn init() {
    unsafe {
        let root = pfa::alloc_frame();
        let pdpt = pfa::alloc_frame();
        let pd = pfa::alloc_frame();
        if root == 0 || pdpt == 0 || pd == 0 {
            crate::kprintln!("[mem] PANIC: out of memory building page tables");
            cpu::halt_loop();
        }

        // PML4[0] -> PDPT, PDPT[0] -> PD
        *(root as *mut u64) = pdpt | PAGE_PRESENT | PAGE_WRITABLE;
        *(pdpt as *mut u64) = pd | PAGE_PRESENT | PAGE_WRITABLE;

        // Identity map 0 .. 1 GiB using 512 x 2 MiB huge pages.
        let pd_ptr = pd as *mut u64;
        for i in 0..512u64 {
            *pd_ptr.add(i as usize) =
                (i * 0x20_0000) | PAGE_PRESENT | PAGE_WRITABLE | PAGE_HUGE;
        }

        ROOT = root;
        cpu::write_cr3(root);
    }
}

unsafe fn ensure_table(entry: *mut u64, user: bool) -> u64 {
    let val = *entry;
    if (val & PAGE_PRESENT) != 0 {
        return val & ADDR_MASK;
    }
    let frame = pfa::alloc_frame();
    if frame == 0 {
        crate::kprintln!("[mem] PANIC: out of memory allocating page table");
        cpu::halt_loop();
    }
    let mut flags = PAGE_PRESENT | PAGE_WRITABLE;
    if user {
        flags |= PAGE_USER;
    }
    *entry = frame | flags;
    frame
}

/// Map one 4 KiB virtual page to a physical frame.
pub unsafe fn map_page(virt: u64, phys: u64, flags: u64) {
    let root = ROOT as *mut u64;
    let i4 = ((virt >> 39) & 0x1FF) as usize;
    let i3 = ((virt >> 30) & 0x1FF) as usize;
    let i2 = ((virt >> 21) & 0x1FF) as usize;
    let i1 = ((virt >> 12) & 0x1FF) as usize;
    let user = (flags & PAGE_USER) != 0;

    let pdpt = ensure_table(root.add(i4), user);
    let pd = ensure_table((pdpt as *mut u64).add(i3), user);
    let pt = ensure_table((pd as *mut u64).add(i2), user);
    *((pt as *mut u64).add(i1)) = (phys & ADDR_MASK) | (flags & !ADDR_MASK) | PAGE_PRESENT;
    cpu::invlpg(virt);
}

/// Remove a 4 KiB mapping (does not free page-table frames).
pub unsafe fn unmap_page(virt: u64) {
    if ROOT == 0 {
        return;
    }
    let root = ROOT as *mut u64;
    let i4 = ((virt >> 39) & 0x1FF) as usize;
    let i3 = ((virt >> 30) & 0x1FF) as usize;
    let i2 = ((virt >> 21) & 0x1FF) as usize;
    let i1 = ((virt >> 12) & 0x1FF) as usize;

    let e4 = *root.add(i4);
    if (e4 & PAGE_PRESENT) == 0 {
        return;
    }
    let e3 = *((e4 & ADDR_MASK) as *mut u64).add(i3);
    if (e3 & PAGE_PRESENT) == 0 {
        return;
    }
    let e2 = *((e3 & ADDR_MASK) as *mut u64).add(i2);
    if (e2 & PAGE_PRESENT) == 0 || (e2 & PAGE_HUGE) != 0 {
        return;
    }
    let pt = (e2 & ADDR_MASK) as *mut u64;
    *pt.add(i1) = 0;
    cpu::invlpg(virt);
}

/// Translate a virtual address to a physical address (handles huge pages).
pub fn translate(virt: u64) -> Option<u64> {
    unsafe {
        if ROOT == 0 {
            return None;
        }
        let mut table = ROOT;
        for shift in [39u32, 30, 21, 12] {
            let idx = ((virt >> shift) & 0x1FF) as usize;
            let entry = *((table as *mut u64).add(idx));
            if (entry & PAGE_PRESENT) == 0 {
                return None;
            }
            if shift > 12 && (entry & PAGE_HUGE) != 0 {
                let size = if shift == 21 { 0x20_0000u64 } else { 0x4000_0000u64 };
                return Some((entry & ADDR_MASK & !(size - 1)) | (virt & (size - 1)));
            }
            if shift == 12 {
                return Some((entry & ADDR_MASK) | (virt & 0xFFF));
            }
            table = entry & ADDR_MASK;
        }
        None
    }
}

/// Map two freshly allocated frames at a high virtual address, write/read a
/// magic value through the virtual mapping, check translation, unmap and free.
pub fn mem_test() -> bool {
    unsafe {
        let f1 = pfa::alloc_frame();
        let f2 = pfa::alloc_frame();
        if f1 == 0 || f2 == 0 {
            return false;
        }
        map_page(TEST_VADDR, f1, PAGE_WRITABLE);
        map_page(TEST_VADDR + PAGE_SIZE, f2, PAGE_WRITABLE);

        let p1 = TEST_VADDR as *mut u64;
        let p2 = (TEST_VADDR + PAGE_SIZE) as *mut u64;
        core::ptr::write_volatile(p1, 0x1122_3344_5566_7788u64);
        core::ptr::write_volatile(p2, 0xDEAD_BEEF_CAFE_BABEu64);

        let ok = core::ptr::read_volatile(p1) == 0x1122_3344_5566_7788u64
            && core::ptr::read_volatile(p2) == 0xDEAD_BEEF_CAFE_BABEu64
            && translate(TEST_VADDR) == Some(f1)
            && translate(TEST_VADDR + PAGE_SIZE) == Some(f2);

        unmap_page(TEST_VADDR);
        unmap_page(TEST_VADDR + PAGE_SIZE);
        let unmapped = translate(TEST_VADDR).is_none();
        pfa::free_frame(f1);
        pfa::free_frame(f2);
        ok && unmapped
    }
}
