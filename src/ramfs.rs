//! RamFS: small in-memory hierarchical filesystem (32 nodes, 2 KiB per file).

pub const MAX_NODES: usize = 32;
pub const MAX_NAME: usize = 24;
pub const MAX_DATA: usize = 2048;

#[derive(Clone, Copy)]
struct Node {
    used: bool,
    is_dir: bool,
    parent: usize,
    name: [u8; MAX_NAME],
    len: usize,
}

const NO_NODE: usize = usize::MAX;

const EMPTY_NODE: Node = Node {
    used: false,
    is_dir: false,
    parent: NO_NODE,
    name: [0; MAX_NAME],
    len: 0,
};

static mut NODES: [Node; MAX_NODES] = [EMPTY_NODE; MAX_NODES];
static mut DATA: [[u8; MAX_DATA]; MAX_NODES] = [[0; MAX_DATA]; MAX_NODES];
static mut USED_NODES: usize = 0;

pub fn init() {
    unsafe {
        USED_NODES = 0;
        for i in 0..MAX_NODES {
            NODES[i] = EMPTY_NODE;
        }
        // Root node 0: directory "/", parent points to itself.
        NODES[0].used = true;
        NODES[0].is_dir = true;
        NODES[0].parent = 0;
        NODES[0].name[0] = b'/';
        USED_NODES = 1;
    }
}

pub fn used_nodes() -> usize {
    unsafe { USED_NODES }
}

pub fn is_dir(idx: usize) -> bool {
    unsafe { idx < MAX_NODES && NODES[idx].used && NODES[idx].is_dir }
}

pub fn parent_of(idx: usize) -> usize {
    unsafe { NODES[idx].parent }
}

pub fn node_name(idx: usize) -> &'static str {
    unsafe {
        let arr = &NODES[idx].name;
        let mut len = 0;
        while len < MAX_NAME && arr[len] != 0 {
            len += 1;
        }
        core::str::from_utf8_unchecked(core::slice::from_raw_parts(arr.as_ptr(), len))
    }
}

fn name_matches(arr: &[u8; MAX_NAME], name: &str) -> bool {
    let nb = name.as_bytes();
    if nb.len() >= MAX_NAME {
        return false;
    }
    for i in 0..nb.len() {
        if arr[i] != nb[i] {
            return false;
        }
    }
    arr[nb.len()] == 0
}

pub fn find_child(parent: usize, name: &str) -> Option<usize> {
    unsafe {
        for i in 1..MAX_NODES {
            if NODES[i].used && NODES[i].parent == parent && name_matches(&NODES[i].name, name) {
                return Some(i);
            }
        }
    }
    None
}

pub fn nth_child(parent: usize, n: usize) -> Option<usize> {
    unsafe {
        let mut count = 0;
        for i in 1..MAX_NODES {
            if NODES[i].used && NODES[i].parent == parent {
                if count == n {
                    return Some(i);
                }
                count += 1;
            }
        }
    }
    None
}

pub fn create(parent: usize, name: &str, is_dir_flag: bool) -> Result<usize, &'static str> {
    if name.is_empty() {
        return Err("empty name");
    }
    if name == "." || name == ".." {
        return Err("invalid name");
    }
    if name.len() >= MAX_NAME {
        return Err("name too long");
    }
    if name.as_bytes().contains(&b'/') {
        return Err("name contains '/'") ;
    }
    if !is_dir(parent) {
        return Err("not a directory");
    }
    if find_child(parent, name).is_some() {
        return Err("already exists");
    }
    let mut slot: Option<usize> = None;
    unsafe {
        for i in 1..MAX_NODES {
            if !NODES[i].used {
                slot = Some(i);
                break;
            }
        }
    }
    match slot {
        None => Err("filesystem full"),
        Some(i) => {
            unsafe {
                NODES[i] = EMPTY_NODE;
                NODES[i].used = true;
                NODES[i].is_dir = is_dir_flag;
                NODES[i].parent = parent;
                NODES[i].len = 0;
                let nb = name.as_bytes();
                let mut k = 0;
                while k < nb.len() {
                    NODES[i].name[k] = nb[k];
                    k += 1;
                }
                USED_NODES += 1;
            }
            Ok(i)
        }
    }
}

pub fn remove(parent: usize, name: &str) -> Result<(), &'static str> {
    if name.is_empty() {
        return Err("empty name");
    }
    let node = match find_child(parent, name) {
        Some(n) => n,
        None => return Err("no such file or directory"),
    };
    unsafe {
        if NODES[node].is_dir {
            let mut has_child = false;
            for i in 1..MAX_NODES {
                if NODES[i].used && NODES[i].parent == node {
                    has_child = true;
                    break;
                }
            }
            if has_child {
                return Err("directory not empty");
            }
        }
        NODES[node] = EMPTY_NODE;
        USED_NODES -= 1;
    }
    Ok(())
}

/// Resolve an absolute or relative path from `cwd` to a node index.
pub fn resolve(cwd: usize, path: &str) -> Option<usize> {
    let mut cur = if path.starts_with('/') { 0 } else { cwd };
    for part in path.split('/') {
        if part.is_empty() || part == "." {
            continue;
        }
        if part == ".." {
            cur = unsafe { NODES[cur].parent };
            continue;
        }
        cur = find_child(cur, part)?;
    }
    Some(cur)
}

/// Split a path into (parent directory node, final component name).
pub fn resolve_parent(cwd: usize, path: &str) -> Option<(usize, &str)> {
    let p = path.trim_end_matches('/');
    if p.is_empty() {
        return None;
    }
    match p.rfind('/') {
        Some(0) => Some((0, &p[1..])),
        Some(i) => resolve(cwd, &p[..i]).map(|d| (d, &p[i + 1..])),
        None => Some((cwd, p)),
    }
}

pub fn read_file(idx: usize) -> &'static [u8] {
    unsafe {
        let len = NODES[idx].len.min(MAX_DATA);
        let ptr = core::ptr::addr_of!(DATA[idx]) as *const u8;
        core::slice::from_raw_parts(ptr, len)
    }
}

pub fn write_file(parent: usize, name: &str, data: &[u8]) -> Result<usize, &'static str> {
    if name.is_empty() {
        return Err("empty name");
    }
    let idx = match find_child(parent, name) {
        Some(i) => {
            if unsafe { NODES[i].is_dir } {
                return Err("is a directory");
            }
            i
        }
        None => create(parent, name, false)?,
    };
    let len = if data.len() > MAX_DATA { MAX_DATA } else { data.len() };
    unsafe {
        let ptr = core::ptr::addr_of_mut!(DATA[idx]) as *mut u8;
        core::ptr::copy_nonoverlapping(data.as_ptr(), ptr, len);
        NODES[idx].len = len;
    }
    Ok(len)
}

pub fn truncate(idx: usize) {
    unsafe {
        if idx < MAX_NODES && NODES[idx].used && !NODES[idx].is_dir {
            NODES[idx].len = 0;
        }
    }
}
