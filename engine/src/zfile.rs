//! The port's large files as its title has them: packed, in blocks that can be read one by one. The runtime gives them out as they were (runtime/src/runtime/portfs.c).

use std::sync::Mutex;
use std::sync::atomic::{AtomicUsize, Ordering};

use crate::tight::Packer;

/// Which of them: the translated shaders and the lists of triangles. Each lies there under its name with this behind it.
pub const LARGE: [&str; 3] = ["shaders.pack", "shaders.slist", "shaders.lod"];
pub const END: &str = ".z";
/// So much of the file in each block: a shader is read by itself, and has some seven thousand bytes.
const BLOCK: usize = 32 << 10;

type Files = Vec<(String, Vec<u8>)>;

/// The port's files as the title has them.
pub fn into_title(port: Files, threads: usize) -> Files {
    let mut all: Files = port.into_iter().map(|(n, b)| if LARGE.contains(&n.as_str()) { (n + END, packed(&b, threads)) } else { (n, b) }).collect();
    all.sort_by(|a, b| a.0.cmp(&b.0));
    all
}

/// And as they were.
pub fn out_of_title(port: Files) -> Files {
    port.into_iter().filter_map(|(n, b)| match n.strip_suffix(END).filter(|n| LARGE.contains(n)) {
        Some(was) => Some((was.to_string(), plain(&b)?)),
        None => Some((n, b)),
    }).collect()
}

/// A head (the file's size, the blocks' size, how many), where each block begins, the blocks.
pub fn packed(b: &[u8], threads: usize) -> Vec<u8> {
    let blocks: Vec<&[u8]> = b.chunks(BLOCK).collect();
    let (next, done) = (AtomicUsize::new(0), Mutex::new(vec![Vec::new(); blocks.len()]));
    std::thread::scope(|s| {
        for _ in 0..threads.max(1) {
            s.spawn(|| {
                let mut p = Packer::new();
                loop {
                    let i = next.fetch_add(1, Ordering::Relaxed);
                    let Some(d) = blocks.get(i) else { break };
                    let x = p.pack(d, 0, None, 19).filter(|x| x.len() < d.len()).unwrap_or_else(|| d.to_vec());
                    done.lock().unwrap()[i] = x;
                }
            });
        }
    });
    let done = done.into_inner().unwrap();
    let mut o = b"O2NZFIL1".to_vec();
    o.extend((b.len() as u64).to_le_bytes());
    o.extend((BLOCK as u32).to_le_bytes());
    o.extend((done.len() as u32).to_le_bytes());
    let mut at = 0u32;
    o.extend(at.to_le_bytes());
    for x in &done {
        at += x.len() as u32;
        o.extend(at.to_le_bytes());
    }
    done.iter().for_each(|x| o.extend(x));
    o
}

/// The file again, out of that.
pub fn plain(b: &[u8]) -> Option<Vec<u8>> {
    let (size, block, n) = (crate::u64_at(b.get(..24)?, 8) as usize, crate::u32_at(b, 16) as usize, crate::u32_at(b, 20) as usize);
    if !b.starts_with(b"O2NZFIL1") || block == 0 || n != size.div_ceil(block) {
        return None;
    }
    let (at, data) = (b.get(24..28 + 4 * n)?, &b[28 + 4 * n..]);
    let mut p = Packer::new();
    let mut o = Vec::with_capacity(size);
    for i in 0..n {
        let (x, whole) = (data.get(crate::u32_at(at, 4 * i) as usize..crate::u32_at(at, 4 * i + 4) as usize)?, block.min(size - o.len()));
        if x.len() == whole {
            o.extend_from_slice(x);
        } else {
            o.extend(p.unpack(x, whole, None)?);
        }
    }
    Some(o)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn in_and_out() {
        let mut x = 1u32;
        let mut noise = |n: usize, m: u32| -> Vec<u8> {
            (0..n)
                .map(|_| {
                    x = x.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
                    ((x >> 16) % m) as u8
                })
                .collect()
        };
        // what does not get smaller lies there as it is
        let mixed = [noise(BLOCK, 256), noise(BLOCK + 77, 3)].concat();
        for d in [noise(1, 256), noise(BLOCK, 5), noise(3 * BLOCK + 1, 5), mixed] {
            for threads in [1, 7] {
                let z = packed(&d, threads);
                assert_eq!(plain(&z).unwrap(), d);
                assert_eq!(z, packed(&d, 3));
            }
        }
        assert!(plain(b"O2NZFIL1").is_none() && plain(&[0; 40]).is_none());
        let port = vec![("shaders.pack".to_string(), noise(99_999, 4)), ("game.ini".to_string(), noise(50, 9))];
        let title = into_title(port.clone(), 2);
        assert_eq!((title[0].0.as_str(), title[1].0.as_str(), &title[0].1), ("game.ini", "shaders.pack.z", &port[1].1));
        let mut back = out_of_title(title);
        back.reverse();
        assert_eq!(back, port);
    }
}
