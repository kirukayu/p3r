//! The game's newer archives (.utoc, .ucas) packed anew: smaller by a third, and to the bit the same once they are unpacked. The pieces are larger (a megabyte for
//! packages, which the engine reads whole, an eighth of one for what it streams), the packer is Zstandard (1.6, by Meta, BSD), the bytes of textures and meshes are sorted by
//! their fields first, and what lies in an earlier piece already is taken from there. Only the port's own runtime reads them (runtime/src/runtime/untight.c).
//! The one thing that is not the same: the Switch 2's shader code, which cannot run on the older console, is left out of the materials (stubs.rs).
//!
//! Which way each piece goes was found once, by trying all of them (examples/tight_table.rs), and lies in port/tight.tab: numbers, nothing of the game's.

use std::collections::{BTreeMap, HashMap};
use std::io::{self, Read};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{Receiver, SyncSender, sync_channel};
use std::sync::{Arc, Condvar, Mutex};

use crate::paks::Lock;
use crate::stubs;
use crate::{Fail, Kind, Res, u32_at, u64_at, z};

/// Where the archives lie.
pub const DIR: &str = "romfs/xrd777/Content/Paks/";
/// The archives there will be: their name, the one they are made of, and which of its chunks (`Part`). The runtime knows them by their number here.
pub const TARGETS: [(&str, &str, Part); 8] = [
    ("pakchunk0-Sage", "pakchunk0-Sage", Part::Packages),
    ("pakchunk0-SageB", "pakchunk0-Sage", Part::Bulk),
    ("pakchunk1-Sage", "pakchunk1-Sage", Part::Packages),
    ("pakchunk1-SageB", "pakchunk1-Sage", Part::Bulk),
    ("pakchunk2-Sage", "pakchunk2-Sage", Part::All),
    ("pakchunk3-Sage", "pakchunk3-Sage", Part::All),
    ("pakchunk4-Sage", "pakchunk4-Sage", Part::All),
    ("pakchunk5-Sage", "pakchunk5-Sage", Part::All),
];
/// An archive without files stands beside each pair of a table and its data: the engine looks for that one. This is the game's own.
pub const EMPTY: &str = "romfs/xrd777/Content/Paks/pakchunk3-Sage.pak";

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Part {
    /// Everything but what is streamed.
    Packages,
    /// What is streamed: the larger sizes of textures. It has no list of packages and no number of its own, as the engine's global one.
    Bulk,
    All,
}

impl Part {
    fn has(self, kind: u8) -> bool {
        match self {
            Part::Packages => kind != BULK,
            Part::Bulk => kind == BULK,
            Part::All => true,
        }
    }

    /// The size of a piece.
    pub fn piece(self) -> usize {
        if self == Part::Bulk { 128 << 10 } else { 1 << 20 }
    }

    /// The packer's level: the next ones take half as long again for a thousandth.
    fn level(self) -> i32 {
        if self == Part::Bulk { 17 } else { 18 }
    }
}

const BULK: u8 = 3;
const MAGIC: &[u8; 16] = b"-==--==--==--==-";
/// The first byte of a piece of ours. Zlib's has 8 in its lower half.
const MARK: u8 = 0x5A;
/// In the second byte, beside the way of sorting: twelve bytes follow the piece's own number and say where the earlier piece lies.
const AFTER: u8 = 0x10;
/// The mark, the way, four bytes for which piece it is: the archive's number in the highest one. By that the runtime finds what the port changes in it (scripts.rs).
const HEAD: usize = 6;
/// The bytes are sorted within so much.
const TILE: usize = 128 << 10;
/// A record's bytes by groups: each group of all records, then the next one.
pub const SORTS: [&[usize]; 11] = [&[], &[4, 4], &[2, 2, 4], &[2, 6, 2, 6], &[2, 6, 4, 4], &[1; 4], &[1; 8], &[1; 12], &[1; 16], &[2, 2], &[1, 1]];

/// What becomes of a piece.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum How {
    Sorted(u8),
    /// This archive has the very same piece already, by this number.
    Same(u32),
    /// Packed with an earlier piece before it: the archive's number, the piece's.
    After(u8, u32),
}

pub fn sorted(d: &[u8], how: u8) -> Vec<u8> {
    let g = SORTS[how as usize];
    let n: usize = g.iter().sum();
    if n == 0 {
        return d.to_vec();
    }
    let mut out = Vec::with_capacity(d.len());
    for t in d.chunks(TILE) {
        let (k, mut at) = (t.len() / n, 0);
        for &w in g {
            for r in 0..k {
                out.extend_from_slice(&t[r * n + at..r * n + at + w]);
            }
            at += w;
        }
        out.extend_from_slice(&t[k * n..]);
    }
    out
}

pub fn unsorted(d: &[u8], how: u8) -> Vec<u8> {
    let g = SORTS[how as usize];
    let n: usize = g.iter().sum();
    if n == 0 {
        return d.to_vec();
    }
    let mut out = vec![0; d.len()];
    for (t, o) in d.chunks(TILE).zip(out.chunks_mut(TILE)) {
        let (k, mut at, mut from) = (t.len() / n, 0, 0);
        for &w in g {
            for r in 0..k {
                o[r * n + at..r * n + at + w].copy_from_slice(&t[from..from + w]);
                from += w;
            }
            at += w;
        }
        o[k * n..].copy_from_slice(&t[k * n..]);
    }
    out
}

/// Zstandard, as much of it as is needed (zstd/zstd.h).
mod zs {
    use std::ffi::c_void;
    unsafe extern "C" {
        pub fn ZSTD_createCCtx() -> *mut c_void;
        pub fn ZSTD_freeCCtx(c: *mut c_void) -> usize;
        pub fn ZSTD_CCtx_setParameter(c: *mut c_void, p: i32, v: i32) -> usize;
        pub fn ZSTD_CCtx_refPrefix(c: *mut c_void, p: *const c_void, n: usize) -> usize;
        pub fn ZSTD_compress2(c: *mut c_void, out: *mut c_void, room: usize, d: *const c_void, n: usize) -> usize;
        pub fn ZSTD_createDCtx() -> *mut c_void;
        pub fn ZSTD_freeDCtx(c: *mut c_void) -> usize;
        pub fn ZSTD_DCtx_setParameter(c: *mut c_void, p: i32, v: i32) -> usize;
        pub fn ZSTD_DCtx_refPrefix(c: *mut c_void, p: *const c_void, n: usize) -> usize;
        pub fn ZSTD_decompressDCtx(c: *mut c_void, out: *mut c_void, room: usize, d: *const c_void, n: usize) -> usize;
        pub fn ZSTD_isError(n: usize) -> u32;
    }
}

/// The packer and the unpacker of one thread.
pub struct Packer(*mut std::ffi::c_void, *mut std::ffi::c_void);

impl Packer {
    pub fn new() -> Self {
        // SAFETY: two rooms of the library's own, freed below; the numbers are zstd.h's (format 10: no magic number, 100 level, 101 window, 200 to 202 size, sum, dictionary's number left out; 1000 the unpacker's format)
        unsafe {
            let (c, d) = (zs::ZSTD_createCCtx(), zs::ZSTD_createDCtx());
            assert!(!c.is_null() && !d.is_null());
            for (p, v) in [(10, 1), (200, 0), (201, 0), (202, 0)] {
                assert_eq!(zs::ZSTD_isError(zs::ZSTD_CCtx_setParameter(c, p, v)), 0);
            }
            assert_eq!(zs::ZSTD_isError(zs::ZSTD_DCtx_setParameter(d, 1000, 1)), 0);
            Packer(c, d)
        }
    }

    fn frame(&mut self, d: &[u8], before: Option<&[u8]>, level: i32, out: &mut Vec<u8>) {
        let from = out.len();
        out.resize(from + d.len() + (d.len() >> 8) + 1024, 0);
        // SAFETY: both slices outlive the call; the packer writes no more than the room it is told of
        let n = unsafe {
            for (p, v) in [(100, level), (101, if before.is_some() { 21 } else { 0 })] {
                assert_eq!(zs::ZSTD_isError(zs::ZSTD_CCtx_setParameter(self.0, p, v)), 0);
            }
            let b = before.unwrap_or(&[]);
            assert_eq!(zs::ZSTD_isError(zs::ZSTD_CCtx_refPrefix(self.0, if b.is_empty() { std::ptr::null() } else { b.as_ptr().cast() }, b.len())), 0);
            zs::ZSTD_compress2(self.0, out[from..].as_mut_ptr().cast(), out.len() - from, d.as_ptr().cast(), d.len())
        };
        assert_eq!(unsafe { zs::ZSTD_isError(n) }, 0);
        out.truncate(from + n);
    }

    /// A piece as it lies in the archive, but for its number: `one` puts it in. Where the earlier one lies (`After`) is not known yet: twelve noughts. Nothing: it does not get smaller, and lies there as it is.
    pub fn pack(&mut self, d: &[u8], how: u8, before: Option<&[u8]>, level: i32) -> Option<Vec<u8>> {
        let mut out = vec![MARK, if before.is_some() { AFTER } else { how }, 0xFF, 0xFF, 0xFF, 0xFF];
        match before {
            Some(b) => {
                out.extend([0; 12]);
                self.frame(d, Some(b), level, &mut out);
            }
            None if how == 0 => self.frame(d, None, level, &mut out),
            None => self.frame(&sorted(d, how), None, level, &mut out),
        }
        (out.len().next_multiple_of(16) < d.len()).then_some(out)
    }

    /// It again, out of that.
    pub fn unpack(&mut self, d: &[u8], whole: usize, before: Option<&[u8]>) -> Option<Vec<u8>> {
        let (&mark, &how) = (d.first()?, d.get(1)?);
        let from = if how & AFTER != 0 { HEAD + 12 } else { HEAD };
        if mark != MARK || (how & 15) as usize >= SORTS.len() || before.is_some() != (how & AFTER != 0) || d.len() < from {
            return None;
        }
        let mut out = vec![0; whole];
        // SAFETY: as above
        let n = unsafe {
            let b = before.unwrap_or(&[]);
            if zs::ZSTD_isError(zs::ZSTD_DCtx_refPrefix(self.1, if b.is_empty() { std::ptr::null() } else { b.as_ptr().cast() }, b.len())) != 0 {
                return None;
            }
            zs::ZSTD_decompressDCtx(self.1, out.as_mut_ptr().cast(), whole, d[from..].as_ptr().cast(), d.len() - from)
        };
        (n == whole).then(|| unsorted(&out, how & 15))
    }
}

impl Default for Packer {
    fn default() -> Self {
        Self::new()
    }
}

impl Drop for Packer {
    fn drop(&mut self) {
        // SAFETY: made in `new`, freed once
        unsafe {
            zs::ZSTD_freeCCtx(self.0);
            zs::ZSTD_freeDCtx(self.1);
        }
    }
}

/// An archive's table as the game has it.
pub struct Toc {
    bytes: Vec<u8>,
    /// Where each chunk begins in the plain data, how long it is, its kind.
    pub chunks: Vec<(u64, u64, u8)>,
    /// Where each block of 64 KiB lies, packed and plain size, whether it is packed.
    blocks: Vec<(u64, u32, u32, bool)>,
    /// What is known of each chunk beside (33 bytes), behind the list of names.
    meta: usize,
    locked: bool,
}

/// The game's blocks.
const BLOCK: u64 = 64 << 10;

impl Toc {
    pub fn read(bytes: Vec<u8>) -> Option<Self> {
        if bytes.len() < 144 || &bytes[..16] != MAGIC || bytes[16] != 3 {
            return None;
        }
        let v: Vec<usize> = (0..9).map(|i| u32_at(&bytes, 20 + 4 * i) as usize).collect();
        let (n, blocks, names, size) = (v[1], v[2], v[4], v[7]);
        let (o, flags) = (144 + 12 * n, bytes[80]);
        let meta = o + 10 * n + 12 * blocks + 32 * names + size;
        if v[0] != 144 || v[5] != 32 || v[6] as u64 != BLOCK || flags & 1 == 0 || flags & 4 != 0 || names != 1 || bytes.len() != meta + 33 * n || &bytes[o + 10 * n + 12 * blocks..][..5] != b"Zlib\0" {
            return None;
        }
        let five = |at: usize| u64::from_be_bytes([0, 0, 0, bytes[at], bytes[at + 1], bytes[at + 2], bytes[at + 3], bytes[at + 4]]);
        let three = |at: usize| u32::from_le_bytes([bytes[at], bytes[at + 1], bytes[at + 2], 0]);
        let chunks: Vec<_> = (0..n).map(|i| (five(o + 10 * i), five(o + 10 * i + 5), bytes[144 + 12 * i + 11])).collect();
        let b = o + 10 * n;
        let blocks: Vec<_> = (0..blocks).map(|i| b + 12 * i).map(|e| (u32_at(&bytes, e) as u64 | (bytes[e + 4] as u64) << 32, three(e + 5), three(e + 8), bytes[e + 11] != 0)).collect();
        // each chunk begins with a block, and all lies one behind the other
        let whole = chunks.iter().all(|c| c.0 % BLOCK == 0 && (c.0 + c.1).div_ceil(BLOCK) as usize <= blocks.len()) && blocks.windows(2).all(|w| w[0].0 + w[0].1 as u64 <= w[1].0);
        whole.then_some(Toc { chunks, blocks, meta, locked: flags & 2 != 0, bytes })
    }

    /// The chunks that go into an archive, as they lie in the data.
    pub fn of(&self, part: Part) -> Vec<usize> {
        let mut v: Vec<usize> = (0..self.chunks.len()).filter(|&i| part.has(self.chunks[i].2)).collect();
        v.sort_by_key(|&i| self.chunks[i].0);
        v
    }

    /// The blocks a chunk has.
    fn blocks_of(&self, i: usize) -> std::ops::Range<usize> {
        let c = self.chunks[i];
        (c.0 / BLOCK) as usize..(c.0 + c.1).div_ceil(BLOCK) as usize
    }
}

/// One of the archives there will be.
#[derive(Clone, Debug, PartialEq, Eq, Default)]
pub struct Way {
    /// The size of its data.
    pub size: u64,
    pub how: Vec<How>,
    /// Which of its chunks have shaders (stubs.rs), as they lie in the data.
    pub bare: Vec<u32>,
}

/// port/tight.tab.
#[derive(Clone, Debug, PartialEq, Eq, Default)]
pub struct Table(pub Vec<Way>);

impl Table {
    pub fn bytes(&self) -> Vec<u8> {
        let mut o = b"tight 2\n".to_vec();
        let mut more = Vec::new();
        for w in &self.0 {
            o.extend(w.size.to_le_bytes());
            o.extend((w.how.len() as u32).to_le_bytes());
            for (i, h) in w.how.iter().enumerate() {
                o.push(match *h {
                    How::Sorted(k) => k,
                    How::Same(k) => {
                        more.extend((i as u32 - k).to_le_bytes());
                        0x40
                    }
                    How::After(t, k) => {
                        more.extend(k.to_le_bytes());
                        0x80 | t
                    }
                });
            }
        }
        o.extend(more);
        for w in &self.0 {
            o.extend((w.bare.len() as u32).to_le_bytes());
            w.bare.iter().for_each(|i| o.extend(i.to_le_bytes()));
        }
        z::pack(&o)
    }

    pub fn read(b: &[u8]) -> Option<Self> {
        let b = z::unpack(b, 1 << 24)?;
        let mut at = 8;
        let mut ways = Vec::new();
        let mut take = |n: usize| {
            at += n;
            b.get(at - n..at)
        };
        if !b.starts_with(b"tight 2\n") {
            return None;
        }
        for _ in TARGETS {
            let size = u64_at(take(8)?, 0);
            let n = u32_at(take(4)?, 0) as usize;
            ways.push((size, take(n)?));
        }
        let mut all = Vec::new();
        for (t, (size, how)) in ways.into_iter().enumerate() {
            let mut v = Vec::with_capacity(how.len());
            for (i, &k) in how.iter().enumerate() {
                v.push(match k {
                    0x40 => How::Same((i as u32).checked_sub(u32_at(take(4)?, 0)).filter(|&j| (j as usize) < i)?),
                    k if k & 0x80 != 0 => {
                        let (w, j) = (k & 0x7F, u32_at(take(4)?, 0));
                        if !((w as usize) < t || w as usize == t && (j as usize) < i) {
                            return None;
                        }
                        How::After(w, j)
                    }
                    k if (k as usize) < SORTS.len() => How::Sorted(k),
                    _ => return None,
                });
            }
            all.push(Way { size, how: v, bare: Vec::new() });
        }
        for w in &mut all {
            let n = u32_at(take(4)?, 0) as usize;
            w.bare = take(4 * n)?.chunks_exact(4).map(|v| u32_at(v, 0)).collect();
        }
        Some(Table(all))
    }
}

/// An earlier piece that later ones are packed after: as it lies in the archive, where, and plain size.
struct Base {
    d: Arc<Vec<u8>>,
    whole: usize,
    at: u64,
    plain: bool,
    /// So many later pieces need it still.
    left: u32,
}

#[derive(Default)]
struct Common {
    bases: Mutex<HashMap<(u8, u32), Base>>,
    more: Condvar,
    /// The tables of the archives that are done.
    tables: Mutex<BTreeMap<usize, Vec<u8>>>,
}

/// The newer archives anew, for one build: one after the other, in the order of their names.
pub struct Tight {
    tocs: HashMap<&'static str, Arc<Toc>>,
    table: Arc<Table>,
    lock: [u8; 32],
    threads: usize,
    common: Arc<Common>,
    /// How many later pieces need each of the earlier ones.
    needed: Arc<HashMap<(u8, u32), u32>>,
    made: Option<std::path::PathBuf>,
    /// The shaders whose code is left out.
    stubs: Arc<stubs::Table>,
}

impl Tight {
    /// `toc` gives a file of the dump by its name.
    pub fn new(toc: &dyn Fn(&str) -> Res<Vec<u8>>, key: [u8; 32], table: Table, stubs: Arc<stubs::Table>, threads: usize) -> Res<Self> {
        let mut tocs = HashMap::new();
        for (_, from, _) in TARGETS {
            if !tocs.contains_key(from) {
                let name = format!("{DIR}{from}.utoc");
                tocs.insert(from, Arc::new(Toc::read(toc(&name)?).ok_or_else(|| Fail::new(Kind::Damaged(name), "its list is not understood"))?));
            }
        }
        for (w, (name, from, part)) in table.0.iter().zip(TARGETS) {
            let t: &Toc = &tocs[from];
            let n: usize = t.of(part).iter().map(|&i| (t.chunks[i].1 as usize).div_ceil(part.piece())).sum();
            if !w.how.is_empty() && w.how.len() != n {
                return Err(Fail::new(Kind::Damaged(format!("{DIR}{from}.utoc")), format!("{name}: {n} pieces, not {}", w.how.len())));
            }
        }
        let mut needed = HashMap::new();
        for h in table.0.iter().flat_map(|w| &w.how) {
            if let How::After(t, k) = *h {
                *needed.entry((t, k)).or_insert(0) += 1;
            }
        }
        Ok(Tight { tocs, table: Arc::new(table), lock: key, threads: threads.max(1), common: Arc::default(), needed: Arc::new(needed), made: None, stubs })
    }

    /// The archives lie in this folder already (for whoever makes the sums of all forms: examples/forms.rs).
    pub fn made(mut self, dir: std::path::PathBuf) -> Self {
        self.made = Some(dir);
        self
    }

    /// The files there will be beside the ones of the dump, or instead of them: name and size.
    pub fn files(&self) -> Vec<(String, u64)> {
        let mut v = Vec::new();
        for (k, (name, from, part)) in TARGETS.iter().enumerate() {
            let n = self.tocs[from].of(*part).len();
            v.push((format!("{DIR}{name}.ucas"), self.table.0[k].size));
            v.push((format!("{DIR}{name}.utoc"), (144 + 22 * n + 12 * self.table.0[k].how.len() + 32 + 33 * n) as u64));
        }
        v
    }

    fn number(name: &str) -> Option<(usize, bool)> {
        let n = name.strip_prefix(DIR)?;
        let (n, data) = n.strip_suffix(".ucas").map(|n| (n, true)).or_else(|| n.strip_suffix(".utoc").map(|n| (n, false)))?;
        TARGETS.iter().position(|t| t.0 == n).map(|k| (k, data))
    }

    /// Of which file of the dump this one is made; itself, if it is not one of these.
    pub fn source(name: &str) -> Option<String> {
        Self::number(name).map(|(k, data)| format!("{DIR}{}.{}", TARGETS[k].1, if data { "ucas" } else { "utoc" }))
    }

    /// One of these files. A table can be had once its data has gone by.
    pub fn open(&self, name: &str, old: Box<dyn Read + Send>) -> Option<Box<dyn Read + Send>> {
        let (k, data) = Self::number(name)?;
        if let Some(dir) = &self.made {
            return Some(match std::fs::File::open(dir.join(&name[DIR.len()..])) {
                Ok(f) => Box::new(f),
                Err(e) => {
                    let mut e = Some(e);
                    Box::new(Later(move |_: &mut [u8]| Err(e.take().unwrap_or_else(|| io::ErrorKind::NotFound.into()))))
                }
            });
        }
        if !data {
            let mut old = old;
            let common = self.common.clone();
            let mut b: Option<io::Cursor<Vec<u8>>> = None;
            return Some(Box::new(Later(move |out: &mut [u8]| {
                if b.is_none() {
                    io::copy(&mut old, &mut io::sink())?; /* the dump's own table is looked over as the other files are */
                    b = Some(io::Cursor::new(common.tables.lock().unwrap().remove(&k).ok_or_else(|| io::Error::other("its data has not been written"))?));
                }
                b.as_mut().unwrap().read(out)
            })));
        }
        Some(Box::new(Data::start(self, k, old)))
    }
}

struct Later<F>(F);

impl<F: FnMut(&mut [u8]) -> io::Result<usize>> Read for Later<F> {
    fn read(&mut self, b: &mut [u8]) -> io::Result<usize> {
        self.0(b)
    }
}

/// What a thread gets: the piece's number, the game's blocks it is made of (as they are in the dump), how long it is.
struct Job {
    k: usize,
    d: Vec<(Vec<u8>, u32, bool)>,
    size: usize,
    /// The piece as it is in full, where the chunk had shaders: it was looked over as a whole.
    plain: Option<Vec<u8>>,
}

/// A piece done: its number, as it lies in the archive, plain size, whether it is as it was.
type Out = (usize, io::Result<(Vec<u8>, usize, bool)>);

struct Data {
    target: usize,
    toc: Arc<Toc>,
    table: Arc<Table>,
    common: Arc<Common>,
    done: Receiver<Out>,
    stop: Arc<AtomicBool>,
    early: HashMap<usize, (Vec<u8>, usize, bool)>,
    /// Where each piece lies, its packed and plain size, whether it is as it was.
    laid: Vec<(u64, u32, u32, bool)>,
    at: u64,
    now: Vec<u8>,
    read: usize,
    over: bool,
}

fn sizes(t: &Toc, part: Part) -> impl Iterator<Item = (usize, usize, usize)> + '_ {
    t.of(part).into_iter().flat_map(move |i| {
        let n = t.chunks[i].1 as usize;
        (0..n.div_ceil(part.piece())).map(move |j| (i, j * part.piece(), (n - j * part.piece()).min(part.piece())))
    })
}

/// A piece's number for the runtime.
fn number(archive: u8, piece: u32) -> u32 {
    (archive as u32) << 24 | piece
}

/// Where a block of one of the game's own archives comes to lie: the number of its piece, and the place in it.
pub fn place(toc: &Toc, archive: usize, block: usize) -> Option<(u32, usize)> {
    let at = block as u64 * BLOCK;
    let i = toc.chunks.iter().position(|c| c.0 <= at && at < c.0 + c.1)?;
    let t = TARGETS.iter().position(|t| t.1 == format!("pakchunk{archive}-Sage") && t.2.has(toc.chunks[i].2))?;
    let (part, off) = (TARGETS[t].2, (at - toc.chunks[i].0) as usize);
    let k = sizes(toc, part).position(|(j, f, _)| j == i && f == off / part.piece() * part.piece())?;
    Some((number(t as u8, k as u32), off % part.piece()))
}

impl Data {
    fn start(all: &Tight, target: usize, old: Box<dyn Read + Send>) -> Self {
        let (_, from, part) = TARGETS[target];
        let (toc, table, common, needed) = (all.tocs[from].clone(), all.table.clone(), all.common.clone(), all.needed.clone());
        let stop = Arc::new(AtomicBool::new(false));
        let (jobs, todo) = sync_channel::<Job>(2 * all.threads);
        let (give, done) = sync_channel::<Out>(4 * all.threads);
        let todo = Arc::new(Mutex::new(todo));
        {
            let (toc, table, stop, give, stubs, lock) = (toc.clone(), table.clone(), stop.clone(), give.clone(), all.stubs.clone(), Lock::new(&all.lock));
            std::thread::spawn(move || {
                if let Err(e) = read_all(&toc, &table.0[target], part, old, &lock, &stubs, &jobs, &stop) {
                    let _ = give.send((usize::MAX, Err(e)));
                }
            });
        }
        for _ in 0..all.threads {
            let (todo, give, table, common, needed, stop) = (todo.clone(), give.clone(), table.clone(), common.clone(), needed.clone(), stop.clone());
            let (lock, locked) = (Lock::new(&all.lock), toc.locked);
            std::thread::spawn(move || {
                let mut p = Packer::new();
                loop {
                    let Ok(j) = todo.lock().unwrap().recv() else { break };
                    let k = j.k;
                    let r = one(&mut p, j, table.0[target].how[k], part, &common, &needed, (target as u8, k as u32), &lock, locked, &stop);
                    if r.is_err() {
                        stop.store(true, Ordering::Relaxed);
                        common.more.notify_all();
                    }
                    if give.send((k, r)).is_err() {
                        break;
                    }
                }
            });
        }
        Data { target, toc, table, common, done, stop, early: HashMap::new(), laid: Vec::new(), at: 0, now: Vec::new(), read: 0, over: false }
    }

    /// The next piece that has bytes of its own; nothing at the end.
    fn next(&mut self) -> io::Result<bool> {
        loop {
            let k = self.laid.len();
            let Some(&how) = self.table.0[self.target].how.get(k) else { return Ok(false) };
            if let How::Same(j) = how {
                let l = self.laid[j as usize];
                self.laid.push(l);
                continue;
            }
            let (mut d, whole, plain) = loop {
                if let Some(x) = self.early.remove(&k) {
                    break x;
                }
                match self.done.recv() {
                    Ok((i, Ok(x))) => {
                        self.early.insert(i, x);
                    }
                    Ok((_, Err(e))) => return Err(e),
                    Err(_) => return Err(io::Error::other("the packer ended too soon")),
                }
            };
            if let How::After(t, j) = how
                && !plain
            {
                let b = self.common.bases.lock().unwrap();
                let b = b.get(&(t, j)).ok_or_else(|| io::Error::other("an earlier piece is gone"))?;
                let w = &mut d[HEAD..HEAD + 12];
                w[0] = t;
                w[1..6].copy_from_slice(&b.at.to_le_bytes()[..5]);
                w[6..9].copy_from_slice(&(b.d.len() as u32).to_le_bytes()[..3]);
                w[9..12].copy_from_slice(&(b.whole as u32).to_le_bytes()[..3]);
            }
            if let How::After(t, j) = how {
                self.free((t, j));
            }
            if let Some(b) = self.common.bases.lock().unwrap().get_mut(&(self.target as u8, k as u32)) {
                b.at = self.at;
            }
            self.laid.push((self.at, d.len() as u32, whole as u32, plain));
            d.resize(d.len().next_multiple_of(16), 0);
            self.at += d.len() as u64;
            self.end()?;
            (self.now, self.read) = (d, 0);
            return Ok(true);
        }
    }

    /// Behind the last piece with bytes of its own, before they are given out (whoever reads may not ask for more than the file's size): all of the dump's file has been looked over, and there is a table.
    fn end(&mut self) -> io::Result<()> {
        let way = self.table.0[self.target].how.clone();
        while let Some(How::Same(j)) = way.get(self.laid.len()) {
            self.laid.push(self.laid[*j as usize]);
        }
        if self.laid.len() < way.len() || self.over {
            return Ok(());
        }
        let size = self.table.0[self.target].size;
        if size != 0 && self.at != size {
            return Err(io::Error::new(io::ErrorKind::InvalidData, format!("{}: {} bytes, not {size}", TARGETS[self.target].0, self.at)));
        }
        loop {
            match self.done.recv() {
                Ok((_, Err(e))) => return Err(e),
                Ok(_) => continue,
                Err(_) => break,
            }
        }
        let t = self.list();
        self.common.tables.lock().unwrap().insert(self.target, t);
        self.over = true;
        Ok(())
    }

    /// One piece less needs that earlier one; the last of them takes it away.
    fn free(&self, b: (u8, u32)) {
        let mut all = self.common.bases.lock().unwrap();
        if let Some(x) = all.get_mut(&b) {
            x.left -= 1;
            if x.left == 0 {
                all.remove(&b);
            }
        }
    }

    fn list(&self) -> Vec<u8> {
        let (_, _, part) = TARGETS[self.target];
        let (t, n) = (&self.toc, self.toc.chunks.len());
        // the chunks stay in the order of the game's own list
        let mut first = HashMap::new();
        let mut at = 0u64;
        for i in t.of(part) {
            first.insert(i, at);
            at += (t.chunks[i].1 as usize).div_ceil(part.piece()) as u64 * part.piece() as u64;
        }
        let of: Vec<usize> = (0..n).filter(|i| first.contains_key(i)).collect();
        let mut o = t.bytes[..144].to_vec();
        for (at, v) in [(24, of.len()), (28, self.laid.len()), (44, part.piece()), (48, 0)] {
            o[at..at + 4].copy_from_slice(&(v as u32).to_le_bytes());
        }
        if part == Part::Bulk {
            o[56..64].fill(0xFF);
        }
        o[80] = 1;
        for &i in &of {
            o.extend_from_slice(&t.bytes[144 + 12 * i..144 + 12 * i + 12]);
        }
        for &i in &of {
            o.extend(&first[&i].to_be_bytes()[3..]);
            o.extend(&t.chunks[i].1.to_be_bytes()[3..]);
        }
        for l in &self.laid {
            o.extend(&l.0.to_le_bytes()[..5]);
            o.extend(&l.1.to_le_bytes()[..3]);
            o.extend(&l.2.to_le_bytes()[..3]);
            o.push(!l.3 as u8);
        }
        let mut name = b"Zlib".to_vec();
        name.resize(32, 0);
        o.extend(name);
        for &i in &of {
            o.extend_from_slice(&t.bytes[t.meta + 33 * i..t.meta + 33 * i + 33]);
        }
        o
    }
}

/// For whoever makes the table (examples/tight_table.rs): every piece of an archive there will be, plain, in any order, by all hands.
/// `bare`: which of its chunks have shaders, and those whose code is left out.
pub fn every(toc: &Toc, part: Part, old: Box<dyn Read + Send>, key: &[u8; 32], bare: (&[u32], &stubs::Table), threads: usize, each: &(dyn Fn(usize, Vec<u8>) + Sync)) -> io::Result<()> {
    let n = sizes(toc, part).count();
    let way = Way { size: 0, how: vec![How::Sorted(0); n], bare: bare.0.to_vec() };
    let (jobs, todo) = sync_channel::<Job>(2 * threads);
    let (todo, stop) = (Mutex::new(todo), AtomicBool::new(false));
    std::thread::scope(|s| {
        for _ in 0..threads {
            s.spawn(|| {
                let lock = Lock::new(key);
                loop {
                    let Ok(j) = todo.lock().unwrap().recv() else { break };
                    each(j.k, j.plain.or_else(|| plain(j.d, j.size, &lock, toc.locked)).expect("a piece of the game's"));
                }
            });
        }
        let r = read_all(toc, &way, part, old, &Lock::new(key), bare.1, &jobs, &stop);
        drop(jobs);
        r
    })
}

impl Read for Data {
    fn read(&mut self, b: &mut [u8]) -> io::Result<usize> {
        while self.read == self.now.len() {
            if !self.next()? {
                return Ok(0);
            }
        }
        let n = b.len().min(self.now.len() - self.read);
        b[..n].copy_from_slice(&self.now[self.read..self.read + n]);
        self.read += n;
        Ok(n)
    }
}

impl Drop for Data {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Relaxed);
        self.common.more.notify_all();
    }
}

/// The dump's file from its beginning to its end; each piece goes out as soon as its blocks are there.
#[allow(clippy::too_many_arguments)]
fn read_all(toc: &Toc, way: &Way, part: Part, mut old: Box<dyn Read + Send>, lock: &Lock, stubs: &stubs::Table, jobs: &SyncSender<Job>, stop: &AtomicBool) -> io::Result<()> {
    let mut at = 0u64;
    let all = toc.of(part);
    let bare: std::collections::HashSet<usize> = way.bare.iter().filter_map(|&n| all.get(n as usize).copied()).collect();
    let mut blocks = |r: std::ops::Range<usize>| -> io::Result<Vec<(Vec<u8>, u32, bool)>> {
        let mut d = Vec::with_capacity(r.len());
        for b in &toc.blocks[r] {
            let gap = b.0.checked_sub(at).ok_or(io::ErrorKind::InvalidData)?;
            if io::copy(&mut (&mut old).take(gap), &mut io::sink())? != gap {
                return Err(io::ErrorKind::UnexpectedEof.into());
            }
            let mut x = vec![0; (b.1 as usize).next_multiple_of(16)];
            old.read_exact(&mut x)?;
            at = b.0 + x.len() as u64;
            d.push((x, b.1, b.3));
        }
        Ok(d)
    };
    let mut held = (usize::MAX, Vec::new());
    for (k, (i, from, size)) in sizes(toc, part).enumerate() {
        if stop.load(Ordering::Relaxed) {
            return Ok(());
        }
        if bare.contains(&i) {
            if held.0 != i {
                let mut b = plain(blocks(toc.blocks_of(i))?, toc.chunks[i].1 as usize, lock, toc.locked).ok_or(io::ErrorKind::InvalidData)?;
                stubs.bare(&mut b);
                held = (i, b);
            }
            if !matches!(way.how[k], How::Same(_)) && jobs.send(Job { k, d: Vec::new(), size, plain: Some(held.1[from..from + size].to_vec()) }).is_err() {
                return Ok(());
            }
            continue;
        }
        if matches!(way.how[k], How::Same(_)) {
            continue;
        }
        let first = toc.blocks_of(i).start + from / BLOCK as usize;
        let d = blocks(first..first + size.div_ceil(BLOCK as usize))?;
        if jobs.send(Job { k, d, size, plain: None }).is_err() {
            return Ok(());
        }
    }
    io::copy(&mut old, &mut io::sink())?;
    Ok(())
}

/// A piece of the plain data out of the game's blocks.
fn plain(blocks: Vec<(Vec<u8>, u32, bool)>, size: usize, lock: &Lock, locked: bool) -> Option<Vec<u8>> {
    let mut raw = Vec::with_capacity(size);
    for (mut d, n, packed) in blocks {
        if locked {
            lock.open(&mut d);
        }
        let most = (size - raw.len()).min(BLOCK as usize);
        if packed {
            raw.extend_from_slice(z::unpack(&d[..n as usize], BLOCK as usize)?.get(..most)?);
        } else {
            raw.extend_from_slice(d.get(..most)?);
        }
    }
    (raw.len() == size).then_some(raw)
}

#[allow(clippy::too_many_arguments)]
fn one(p: &mut Packer, j: Job, how: How, part: Part, common: &Common, needed: &HashMap<(u8, u32), u32>, me: (u8, u32), lock: &Lock, locked: bool, stop: &AtomicBool) -> io::Result<(Vec<u8>, usize, bool)> {
    let bad = || io::Error::from(io::ErrorKind::InvalidData);
    let size = j.size;
    let raw = j.plain.or_else(|| plain(j.d, size, lock, locked)).ok_or_else(bad)?;
    let made = match how {
        How::Sorted(k) => p.pack(&raw, k, None, part.level()),
        How::After(t, b) => {
            let (d, whole, plain) = {
                let mut all = common.bases.lock().unwrap();
                loop {
                    if let Some(x) = all.get(&(t, b)) {
                        break (x.d.clone(), x.whole, x.plain);
                    }
                    if stop.load(Ordering::Relaxed) {
                        return Err(io::ErrorKind::Interrupted.into());
                    }
                    all = common.more.wait(all).unwrap();
                }
            };
            let before = if plain { d.to_vec() } else { p.unpack(&d, whole, None).ok_or_else(bad)? };
            p.pack(&raw, 0, Some(&before), part.level())
        }
        How::Same(_) => unreachable!(),
    };
    let (d, plain) = match made {
        Some(mut d) => {
            d[2..HEAD].copy_from_slice(&number(me.0, me.1).to_le_bytes());
            (d, false)
        }
        None => (raw, true),
    };
    if let Some(&left) = needed.get(&me) {
        common.bases.lock().unwrap().insert(me, Base { d: Arc::new(d.clone()), whole: size, at: 0, plain, left });
        common.more.notify_all();
    }
    Ok((d, size, plain))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn noise(n: usize, mut x: u32) -> Vec<u8> {
        (0..n)
            .map(|i| {
                x = x.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
                ((i / 7) as u8).wrapping_add((x >> 30) as u8)
            })
            .collect()
    }

    #[test]
    fn every_way_of_sorting_goes_back() {
        for n in [0, 1, 15, 16, 4099, TILE - 1, TILE, TILE + 13, 2 * TILE + 5] {
            let d = noise(n, n as u32);
            for how in 0..SORTS.len() as u8 {
                assert_eq!(unsorted(&sorted(&d, how), how), d, "way {how}, {n} bytes");
            }
        }
    }

    #[test]
    fn a_piece_goes_in_and_out() {
        let mut p = Packer::new();
        let (d, mut e) = (noise(300_000, 1), noise(300_000, 1));
        e[5000] ^= 77;
        for how in 0..SORTS.len() as u8 {
            let x = p.pack(&d, how, None, 3).unwrap();
            assert_eq!((x[0], x[1]), (MARK, how));
            assert_eq!(p.unpack(&x, d.len(), None).unwrap(), d);
            // not of another size, and nothing of it missing
            assert!(p.unpack(&x, d.len() - 1, None).is_none() && p.unpack(&x[..x.len() - 9], d.len(), None).is_none());
        }
        let (alone, after) = (p.pack(&e, 0, None, 9).unwrap(), p.pack(&e, 0, Some(&d), 9).unwrap());
        assert!(after.len() * 20 < alone.len());
        assert_eq!(p.unpack(&after, e.len(), Some(&d)).unwrap(), e);
        assert!(p.unpack(&after, e.len(), None).is_none());
        assert!(p.pack(&[7; 12], 0, None, 9).is_none());
    }

    #[test]
    fn the_table_comes_back() {
        let mut all: Vec<Way> = TARGETS.iter().map(|_| Way::default()).collect();
        all[1] = Way { size: 5 << 32, how: vec![How::Sorted(3), How::Same(0), How::After(1, 0), How::Sorted(10)], bare: Vec::new() };
        all[2] = Way { size: 9, how: vec![How::After(1, 3), How::Same(0)], bare: vec![0, 7] };
        let t = Table(all);
        assert_eq!(Table::read(&t.bytes()).as_ref(), Some(&t));
        // a piece never hangs on a later one
        let mut bad = t.clone();
        bad.0[1].how[2] = How::After(2, 0);
        assert!(Table::read(&bad.bytes()).is_none());
        assert!(Table::read(b"something else").is_none());
    }
}
