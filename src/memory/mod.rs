//! Memory management: physical frame allocator + paging.

pub mod paging;
pub mod pfa;

use crate::kprintln;

pub fn init(mb_info: u64) {
    pfa::init(mb_info);
    paging::init();
    let (total, free, _used) = stats();
    kprintln!(
        "[mem] physical frames (4 KiB): total={} ({} KiB), free={} ({} KiB)",
        total,
        total * 4,
        free,
        free * 4
    );
    kprintln!(
        "[mem] kernel image: {:#x}..{:#x}, paging root CR3={:#x}",
        pfa::kernel_start(),
        pfa::kernel_end(),
        paging::root_phys()
    );
}

/// Returns (total, free, used) frames. Each frame is 4 KiB.
pub fn stats() -> (u64, u64, u64) {
    let (total, free) = pfa::stats();
    (total, free, total - free)
}
