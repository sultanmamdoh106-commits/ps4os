//! Preemptive round-robin scheduler (kernel tasks, one shared address space).
//!
//! On every PIT tick the timer IRQ handler calls `on_timer(rsp)`. It saves the
//! interrupted task's stack pointer and returns the next task's stack pointer.
//! The assembly ISR stub then restores that stack and executes `iretq`,
//! resuming the other task exactly where it was interrupted.

use crate::cpu;
use crate::idt::TrapFrame;
use core::mem::size_of;

pub const MAX_TASKS: usize = 8;
pub const STACK_SIZE: usize = 16384;

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum State {
    Unused,
    Ready,
    Running,
    Dead,
}

#[derive(Clone, Copy)]
pub struct Task {
    pub state: State,
    pub name: [u8; 16],
    pub saved_rsp: u64,
    pub ticks: u64,
    pub is_main: bool,
}

const EMPTY_TASK: Task = Task {
    state: State::Unused,
    name: [0; 16],
    saved_rsp: 0,
    ticks: 0,
    is_main: false,
};

static mut TASKS: [Task; MAX_TASKS] = [EMPTY_TASK; MAX_TASKS];
static mut STACKS: [[u8; STACK_SIZE]; MAX_TASKS] = [[0; STACK_SIZE]; MAX_TASKS];
static mut CURRENT: usize = 0;
static mut STARTED: bool = false;
static mut SWITCHES: u64 = 0;
static mut WORKER_LOOPS: u64 = 0;

pub fn init() {
    unsafe {
        CURRENT = 0;
        STARTED = true;
        SWITCHES = 0;
        for i in 0..MAX_TASKS {
            TASKS[i] = EMPTY_TASK;
        }
        TASKS[0].state = State::Running;
        TASKS[0].is_main = true;
        set_name(0, "shell");
    }
}

unsafe fn set_name(i: usize, name: &str) {
    let nb = name.as_bytes();
    let mut k = 0;
    while k < 16 && k < nb.len() {
        TASKS[i].name[k] = nb[k];
        k += 1;
    }
    while k < 16 {
        TASKS[i].name[k] = 0;
        k += 1;
    }
}

/// Create a new kernel task that starts at `entry` on its own 16 KiB stack.
pub fn spawn(name: &str, entry: extern "C" fn() -> !) -> Option<usize> {
    unsafe {
        for i in 1..MAX_TASKS {
            if TASKS[i].state == State::Unused || TASKS[i].state == State::Dead {
                let base = core::ptr::addr_of!(STACKS[i]) as *const u8 as u64;
                let top = (base + STACK_SIZE as u64) & !0xFu64;
                let frame_ptr = (top - size_of::<TrapFrame>() as u64) as *mut TrapFrame;
                let frame = TrapFrame {
                    r15: 0,
                    r14: 0,
                    r13: 0,
                    r12: 0,
                    r11: 0,
                    r10: 0,
                    r9: 0,
                    r8: 0,
                    rbp: 0,
                    rdi: 0,
                    rsi: 0,
                    rdx: 0,
                    rcx: 0,
                    rbx: 0,
                    rax: 0,
                    vector: 0,
                    error_code: 0,
                    rip: entry as usize as u64,
                    cs: 0x08,
                    rflags: 0x202,
                    rsp: top,
                    ss: 0x10,
                };
                core::ptr::write(frame_ptr, frame);

                TASKS[i] = EMPTY_TASK;
                TASKS[i].state = State::Ready;
                TASKS[i].saved_rsp = frame_ptr as u64;
                TASKS[i].ticks = 0;
                TASKS[i].is_main = false;
                set_name(i, name);
                return Some(i);
            }
        }
        None
    }
}

/// Terminate a task (task 0, the shell, cannot be killed).
pub fn kill(id: usize) -> bool {
    unsafe {
        if id == 0 || id >= MAX_TASKS {
            return false;
        }
        if TASKS[id].state == State::Unused || TASKS[id].state == State::Dead {
            return false;
        }
        TASKS[id].state = State::Dead;
        true
    }
}

/// Called from the timer interrupt (interrupts disabled). Returns the stack
/// pointer to resume: the same one, or the next ready task's stack pointer.
pub fn on_timer(rsp: u64) -> u64 {
    unsafe {
        if !STARTED {
            return rsp;
        }
        let cur = CURRENT;
        TASKS[cur].saved_rsp = rsp;
        TASKS[cur].ticks += 1;

        for offset in 1..=MAX_TASKS {
            let idx = (cur + offset) % MAX_TASKS;
            if idx == cur {
                continue;
            }
            if TASKS[idx].state == State::Ready {
                if TASKS[cur].state == State::Running {
                    TASKS[cur].state = State::Ready;
                }
                TASKS[idx].state = State::Running;
                CURRENT = idx;
                SWITCHES += 1;
                return TASKS[idx].saved_rsp;
            }
        }
        rsp
    }
}

pub fn get(i: usize) -> Option<Task> {
    if i >= MAX_TASKS {
        return None;
    }
    unsafe { Some(TASKS[i]) }
}

pub fn switches() -> u64 {
    unsafe { SWITCHES }
}

pub fn worker_loops() -> u64 {
    unsafe { WORKER_LOOPS }
}

pub fn active_count() -> usize {
    unsafe {
        let mut c = 0;
        for i in 0..MAX_TASKS {
            if TASKS[i].state == State::Ready || TASKS[i].state == State::Running {
                c += 1;
            }
        }
        c
    }
}

pub fn name_of(name: &[u8; 16]) -> &str {
    let mut len = 0;
    while len < 16 && name[len] != 0 {
        len += 1;
    }
    core::str::from_utf8(&name[..len]).unwrap_or("?")
}

/// Demo worker task: burns a few cycles then idles until the next interrupt.
pub extern "C" fn worker_entry() -> ! {
    loop {
        unsafe {
            WORKER_LOOPS = WORKER_LOOPS.wrapping_add(1);
            cpu::hlt();
        }
    }
}
