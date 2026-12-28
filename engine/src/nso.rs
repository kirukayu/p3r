//! A module of the game's program: three segments, each packed on its own and named by its checksum.

use sha2::{Digest, Sha256};

use crate::zstd;
use crate::{Fail, Res, u32_at};

pub struct Module {
    /// Text, read-only and data at their places, gaps filled with zeros.
    pub image: Vec<u8>,
    /// (place in memory, size) of the three.
    pub segments: [(u32, u32); 3],
    pub bss: u32,
    pub build: [u8; 32],
    pub header: [u8; 0x100],
    pub name: Vec<u8>,
}

pub fn read(b: &[u8]) -> Res<Module> {
    let short = || Fail::damaged("a module of the game's program is cut short");
    if b.get(..4) != Some(b"NSO0") || b.len() < 0x100 {
        return Err(Fail::damaged("the game's program does not begin as one"));
    }
    let flags = u32_at(b, 0xC);
    let mut segments = [(0, 0); 3];
    let mut image = Vec::new();
    for k in 0..3 {
        let (at, mem, size, stored) = (u32_at(b, 0x10 + 0x10 * k) as usize, u32_at(b, 0x14 + 0x10 * k), u32_at(b, 0x18 + 0x10 * k), u32_at(b, 0x60 + 4 * k) as usize);
        if size as usize > 1 << 30 {
            return Err(short());
        }
        let packed = flags >> k & 1 == 1;
        let raw = b.get(at..at + if packed { stored } else { size as usize }).ok_or_else(short)?;
        let seg = if !packed {
            raw.to_vec()
        } else if flags >> 7 & 1 == 1 {
            zstd::unpack(raw, size as usize).map_err(|e| Fail::damaged(&e.to_string()))?
        } else {
            lz4_flex::block::decompress(raw, size as usize).map_err(|_| short())?
        };
        if seg.len() != size as usize || Sha256::digest(&seg)[..] != b[0xA0 + 0x20 * k..0xC0 + 0x20 * k] {
            return Err(Fail::damaged("a module of the game's program does not have the checksum it names"));
        }
        if image.len() > mem as usize {
            return Err(short());
        }
        image.resize(mem as usize, 0);
        image.extend_from_slice(&seg);
        segments[k] = (mem, size);
    }
    let n = u32_at(b, 0x2C) as usize;
    Ok(Module {
        image,
        segments,
        bss: u32_at(b, 0x3C),
        build: b[0x40..0x60].try_into().unwrap(),
        header: b[..0x100].try_into().unwrap(),
        name: b.get(0x100..0x100 + n).ok_or_else(short)?.to_vec(),
    })
}
