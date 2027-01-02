//! What lies in a folder, a .zip or a .7z: the names of its files, and the files themselves, each read once, by as many hands as the computer has, and
//! none of them longer in memory than somebody works on it.

use std::collections::{BTreeMap, HashMap};
use std::ffi::c_void;
use std::fs::File;
use std::io::{Read, Seek, SeekFrom};
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::path::{Path, PathBuf};
use std::sync::Mutex;
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};

use super::Wrong;
use crate::{u32_at, z};

/// Gets a file by its place in the list. Called by several hands at once.
pub type Take<'a> = &'a (dyn Fn(usize, Vec<u8>) -> Result<(), Wrong> + Sync);

pub struct Tree {
    /// The path with '/', and how to get it.
    pub files: Vec<(String, At)>,
    zip: Option<PathBuf>,
    seven: Option<Seven>,
}

#[derive(Clone)]
pub enum At {
    Disk(PathBuf, u64),
    /// Place of its own head in the .zip, packed size, size, how it is packed.
    Zip(u64, u64, u64, usize),
    /// Its number in the .7z, its size.
    Seven(u32, u64),
}

impl At {
    pub fn size(&self) -> u64 {
        match self {
            At::Disk(_, n) | At::Zip(_, _, n, _) | At::Seven(_, n) => *n,
        }
    }

    /// Read in this order, a disk or a file is gone through from the front to the end.
    fn place(&self) -> u64 {
        match self {
            At::Disk(..) => 0,
            At::Zip(at, ..) => *at,
            At::Seven(i, _) => *i as u64,
        }
    }
}

/// A path that leaves the folder is nobody's mod.
pub fn own_place(name: &str) -> bool {
    !name.ends_with('/') && !name.split('/').any(|s| s == "..")
}

/// So many hands, each taking the next piece of the work until none is left or something went wrong.
pub fn hands(most: usize, work: usize, f: &(dyn Fn(usize) -> Result<(), Wrong> + Sync)) -> Result<(), Wrong> {
    let n = std::thread::available_parallelism().map_or(4, |n| n.get()).min(most).min(work);
    let (next, wrong) = (AtomicUsize::new(0), Mutex::new(None));
    let one = || {
        loop {
            let k = next.fetch_add(1, Ordering::Relaxed);
            if k >= work {
                return;
            }
            if let Err(w) = f(k) {
                next.store(work, Ordering::Relaxed);
                wrong.lock().unwrap_or_else(|e| e.into_inner()).get_or_insert(w);
                return;
            }
        }
    };
    if n < 2 {
        one();
    } else {
        std::thread::scope(|s| (0..n).for_each(|_| drop(s.spawn(one))));
    }
    wrong.into_inner().unwrap_or_else(|e| e.into_inner()).map_or(Ok(()), Err)
}

impl Tree {
    pub fn open(p: &Path) -> Result<Self, Wrong> {
        if p.is_dir() {
            let mut files = Vec::new();
            walk(p, "", 0, &mut files);
            return Ok(Self { files, zip: None, seven: None });
        }
        let name = p.to_string_lossy().to_lowercase();
        if name.ends_with(".rar") {
            return Err(Wrong::Archive);
        }
        if name.ends_with(".zip") {
            return Ok(Self { files: zipped(p)?, zip: Some(p.into()), seven: None });
        }
        if name.ends_with(".7z") {
            let (s, mut files) = Seven::open(p).ok_or(Wrong::Damaged)?;
            files.sort_by(|a, b| a.0.cmp(&b.0));
            return Ok(Self { files, zip: None, seven: Some(s) });
        }
        // one of the three files of an archive: its brothers beside it
        if [".pak", ".utoc", ".ucas"].iter().any(|e| name.ends_with(e)) {
            let files = ["pak", "utoc", "ucas"]
                .iter()
                .filter_map(|e| {
                    let q = p.with_extension(e);
                    Some((q.file_name()?.to_string_lossy().into_owned(), At::Disk(q.clone(), q.metadata().ok()?.len())))
                })
                .collect();
            return Ok(Self { files, zip: None, seven: None });
        }
        Err(Wrong::Nothing)
    }

    /// The names alone.
    pub fn of_names(names: &[&str]) -> Self {
        Self { files: names.iter().map(|n| (n.replace('\\', "/"), At::Disk(PathBuf::new(), 0))).filter(|n| own_place(&n.0)).collect(), zip: None, seven: None }
    }

    /// The names in an archive that lies elsewhere, by its two ends; its files cannot be asked for.
    pub fn far(name: &str, first: &[u8], last: &[u8], all: u64) -> Option<Self> {
        let name = name.to_lowercase();
        let files = if name.ends_with(".7z") {
            let held = (first.len() == 32 && last.len() as u64 + 32 <= all).then(|| [first, last].concat())?;
            Seven::of(held, all)?.1
        } else if name.ends_with(".zip") {
            let (at, size) = directory(last)?;
            let from = at.checked_sub(all.checked_sub(last.len() as u64)?)? as usize;
            listed(last.get(from..from.checked_add(size as usize)?)?).ok()?
        } else {
            return None;
        };
        Some(Self { files, zip: None, seven: None })
    }

    /// One small file.
    #[cfg(test)]
    pub fn read(&self, i: usize) -> Result<Vec<u8>, Wrong> {
        let out = Mutex::new(Vec::new());
        self.each(&[i], &|_, b| {
            *out.lock().unwrap() = b;
            Ok(())
        })?;
        Ok(out.into_inner().unwrap())
    }

    /// Files are not packed one by one: to have one of them, others have to be unpacked as well.
    pub fn solid(&self) -> bool {
        self.seven.is_some()
    }

    /// Every one of these files, each once, in whatever order they come.
    pub fn each(&self, want: &[usize], take: Take) -> Result<(), Wrong> {
        let mut want = want.to_vec();
        want.sort_by_key(|&i| self.files[i].1.place());
        want.dedup();
        if let Some(s) = &self.seven {
            return s.each(&want, &self.files, take);
        }
        hands(64, want.len(), &|k| take(want[k], self.one(&self.files[want[k]].1)?))
    }

    fn one(&self, at: &At) -> Result<Vec<u8>, Wrong> {
        match at {
            At::Disk(p, _) => std::fs::read(p).map_err(|_| Wrong::Damaged),
            At::Seven(..) => Err(Wrong::Damaged),
            At::Zip(head, packed, size, way) => {
                let get = || -> Option<Vec<u8>> {
                    let mut f = File::open(self.zip.as_ref()?).ok()?;
                    let mut h = [0u8; 30];
                    f.seek(SeekFrom::Start(*head)).ok()?;
                    f.read_exact(&mut h).ok()?;
                    let skip = u16::from_le_bytes([h[26], h[27]]) as i64 + u16::from_le_bytes([h[28], h[29]]) as i64;
                    f.seek(SeekFrom::Current(skip)).ok()?;
                    let mut b = Vec::new();
                    (&mut f).take(*packed).read_to_end(&mut b).ok()?;
                    let whole = usize::try_from(*size).ok().filter(|n| *n as u64 <= super::MOST);
                    match *way {
                        0 => Some(b),
                        8 => z::inflate(&b, whole?),
                        _ => {
                            let mut out = vec![0; whole?];
                            // SAFETY: both are as long as is said.
                            (unsafe { seven_zipped(b.as_ptr(), b.len(), out.as_mut_ptr(), out.len()) } != 0).then_some(out)
                        }
                    }
                };
                get().filter(|b| b.len() as u64 == *size).ok_or(Wrong::Damaged)
            }
        }
    }
}

fn walk(p: &Path, name: &str, deep: usize, out: &mut Vec<(String, At)>) {
    for e in std::fs::read_dir(p).into_iter().flatten().flatten() {
        let n = format!("{name}{}", e.file_name().to_string_lossy());
        match e.metadata() {
            Ok(m) if m.is_dir() && deep < 24 => walk(&e.path(), &(n + "/"), deep + 1, out),
            Ok(m) if m.is_file() => out.push((n, At::Disk(e.path(), m.len()))),
            _ => {}
        }
    }
    if deep == 0 {
        out.sort_by(|a, b| a.0.cmp(&b.0));
    }
}

/// Where the list of a .zip lies, and how long it is, out of the file's end.
fn directory(b: &[u8]) -> Option<(u64, u64)> {
    let e = (0..b.len().checked_sub(21)?).rev().find(|&i| b[i..].starts_with(b"PK\x05\x06"))?;
    Some((u32_at(b, e + 16) as u64, u32_at(b, e + 12) as u64))
}

/// The list at the end of a .zip.
fn zipped(p: &Path) -> Result<Vec<(String, At)>, Wrong> {
    let list = || -> Option<Vec<u8>> {
        let mut f = File::open(p).ok()?;
        let len = f.metadata().ok()?.len();
        let tail = len.min(66_000);
        let mut b = vec![0; tail as usize];
        f.seek(SeekFrom::Start(len - tail)).ok()?;
        f.read_exact(&mut b).ok()?;
        let (at, size) = directory(&b)?;
        if at + size > len {
            return None; // (one of more than 4 GB, too)
        }
        let mut l = vec![0; size as usize];
        f.seek(SeekFrom::Start(at)).ok()?;
        f.read_exact(&mut l).ok()?;
        Some(l)
    };
    listed(&list().ok_or(Wrong::Damaged)?)
}

fn listed(l: &[u8]) -> Result<Vec<(String, At)>, Wrong> {
    let (mut o, mut out) = (0, Vec::new());
    while l.get(o..o + 46).is_some_and(|h| h.starts_with(b"PK\x01\x02")) {
        let two = |k: usize| u16::from_le_bytes([l[o + k], l[o + k + 1]]) as usize;
        let (way, packed, size, n) = (two(10), u32_at(l, o + 20) as u64, u32_at(l, o + 24) as u64, two(28));
        let name = String::from_utf8_lossy(l.get(o + 46..o + 46 + n).ok_or(Wrong::Damaged)?).replace('\\', "/");
        if own_place(&name) {
            if two(8) & 1 != 0 {
                return Err(Wrong::Locked);
            }
            if !matches!(way, 0 | 8 | 14) {
                return Err(Wrong::Archive);
            }
            out.push((name, At::Zip(u32_at(l, o + 42) as u64, packed, size, way)));
        }
        o += 46 + n + two(30) + two(32);
    }
    out.sort_by(|a, b| a.0.cmp(&b.0));
    Ok(out)
}

/// Files that were packed together, and how (lzma/seven.c).
#[repr(C)]
struct Solid {
    d: *const u8,
    n: u64,
    whole: u64,
    way: u32,
    nprops: u32,
    props: [u8; 8],
}
// SAFETY: it is only read, and so are the bytes it points at.
unsafe impl Sync for Solid {}
const LZMA2: u32 = 0x21;
/// Only undone all at once.
const OTHER: u32 = u32::MAX;

type Piece = unsafe extern "C" fn(*mut c_void, *const u8, usize) -> i32;

unsafe extern "C" {
    fn seven_ready();
    fn seven_open(d: *const u8, n: usize, all: u64) -> *mut c_void;
    fn seven_count(s: *const c_void) -> u32;
    fn seven_entry(s: *const c_void, i: u32, path: *mut u16, room: usize, size: *mut u64) -> usize;
    fn seven_file(s: *mut c_void, i: u32, n: *mut usize) -> *const u8;
    fn seven_close(s: *mut c_void);
    fn seven_solid(s: *const c_void, k: u32, o: *mut Solid) -> i32;
    fn seven_where(s: *const c_void, i: u32, solid: *mut u32, at: *mut u64, crc: *mut u32, has: *mut i32) -> i32;
    fn seven_crc(d: *const u8, n: usize) -> u32;
    fn seven_zipped(d: *const u8, n: usize, out: *mut u8, whole: usize) -> i32;
    fn seven_room(o: *const Solid) -> u64;
    fn seven_starts(o: *const Solid, packed: *mut u64, unpacked: *mut u64, room: usize) -> usize;
    fn seven_run(o: *const Solid, d: *const u8, n: usize, whole: u64, take: Piece, of: *mut c_void) -> i32;
}

/// A .7z file, held in memory as long as it is read.
struct Seven(Mutex<Handle>, #[allow(dead_code)] Vec<u8>);

struct Handle(*mut c_void);
// SAFETY: the library keeps nothing that belongs to a thread; one hand at a time has it.
unsafe impl Send for Handle {}

impl Drop for Handle {
    fn drop(&mut self) {
        // SAFETY: made by seven_open, given back once.
        unsafe { seven_close(self.0) }
    }
}

/// One of the wanted files in a block: where it begins there, its size, its number in the list and in the archive.
type Lies = (u64, u64, usize, u32);

impl Seven {
    fn open(p: &Path) -> Option<(Self, Vec<(String, At)>)> {
        let d = std::fs::read(p).ok()?;
        let all = d.len() as u64;
        Self::of(d, all)
    }

    /// `all`: how long it is, if these are only its first 32 bytes and its last ones: enough for the names.
    fn of(d: Vec<u8>, all: u64) -> Option<(Self, Vec<(String, At)>)> {
        static ONCE: std::sync::Once = std::sync::Once::new();
        ONCE.call_once(|| unsafe { seven_ready() });
        // SAFETY: the bytes live in the same struct, on the heap, where they stay when it is moved.
        let s = unsafe { seven_open(d.as_ptr(), d.len(), all) };
        if s.is_null() {
            return None;
        }
        let s = Self(Mutex::new(Handle(s)), d);
        let mut out = Vec::new();
        {
            let h = s.0.lock().unwrap();
            let mut path = vec![0u16; 1024];
            for i in 0..unsafe { seven_count(h.0) } {
                let mut size = 0;
                let n = unsafe { seven_entry(h.0, i, path.as_mut_ptr(), path.len(), &mut size) };
                let name = String::from_utf16_lossy(&path[..n]).replace('\\', "/");
                if n > 0 && own_place(&name) {
                    out.push((name, At::Seven(i, size)));
                }
            }
        }
        Some((s, out))
    }

    fn whole_is(&self, i: u32, b: &[u8]) -> bool {
        let (mut k, mut at, mut crc, mut has) = (0, 0, 0, 0);
        // SAFETY: plain questions to a list that does not change.
        unsafe {
            seven_where(self.0.lock().unwrap_or_else(|e| e.into_inner()).0, i, &mut k, &mut at, &mut crc, &mut has);
            has == 0 || seven_crc(b.as_ptr(), b.len()) == crc
        }
    }

    fn each(&self, want: &[usize], files: &[(String, At)], take: Take) -> Result<(), Wrong> {
        let mut by: BTreeMap<u32, Vec<Lies>> = BTreeMap::new();
        for &i in want {
            let At::Seven(n, size) = files[i].1 else { return Err(Wrong::Damaged) };
            let (mut k, mut at, mut crc, mut has) = (0, 0, 0, 0);
            // SAFETY: as above.
            let there = unsafe { seven_where(self.0.lock().unwrap_or_else(|e| e.into_inner()).0, n, &mut k, &mut at, &mut crc, &mut has) } != 0;
            if there && size > 0 {
                by.entry(k).or_default().push((at, size, i, n));
            } else {
                take(i, Vec::new())?;
            }
        }
        for (k, mut all) in by {
            all.sort_unstable();
            self.block(k, &all, take)?;
        }
        Ok(())
    }

    /// The wanted files of one block, in the order they lie in it.
    fn block(&self, k: u32, all: &[Lies], take: Take) -> Result<(), Wrong> {
        let mut o = Solid { d: std::ptr::null(), n: 0, whole: 0, way: OTHER, nprops: 0, props: [0; 8] };
        // SAFETY: what comes back points into our own bytes, and has been measured against their length.
        if unsafe { seven_solid(self.0.lock().unwrap_or_else(|e| e.into_inner()).0, k, &mut o) } == 0 {
            return Err(Wrong::Damaged);
        }
        if o.way == OTHER {
            for &(_, _, i, n) in all {
                let b = {
                    let h = self.0.lock().unwrap_or_else(|e| e.into_inner());
                    let mut len = 0;
                    // SAFETY: the pointer is good until the next call, and copied from at once, with the lock held.
                    unsafe {
                        let p = seven_file(h.0, n, &mut len);
                        (!p.is_null()).then(|| std::slice::from_raw_parts(p, len).to_vec())
                    }
                };
                take(i, b.ok_or(Wrong::Damaged)?)?;
            }
            return Ok(());
        }
        // where it can be begun: at its start, and wherever its maker began anew
        let mut starts = vec![(0u64, 0u64)];
        if o.way == LZMA2 {
            // SAFETY: at most so many are written as there is room for.
            unsafe {
                let n = seven_starts(&o, std::ptr::null_mut(), std::ptr::null_mut(), 0);
                if n == 0 {
                    return Err(Wrong::Damaged);
                }
                let (mut p, mut u) = (vec![0u64; n], vec![0u64; n]);
                seven_starts(&o, p.as_mut_ptr(), u.as_mut_ptr(), n);
                starts = p.into_iter().zip(u).collect();
            }
        }
        let ends = |r: usize| starts.get(r + 1).map_or(o.whole, |s| s.1);
        let runs: Vec<(usize, &[Lies])> = (0..starts.len())
            .filter_map(|r| {
                let (a, b) = (starts[r].1, ends(r));
                let from = all.partition_point(|f| f.0 + f.1 <= a);
                let to = all.partition_point(|f| f.0 < b);
                (from < to).then(|| (r, &all[from..to]))
            })
            .collect();
        // each hand keeps as much of what it has unpacked as the packer looked back
        let room = unsafe { seven_room(&o) }.max(1 << 20);
        let most = ((1u64 << 30) / room).clamp(1, 64) as usize;
        let halves: Mutex<HashMap<usize, (u64, Vec<(u64, Vec<u8>)>)>> = Mutex::new(HashMap::new());
        let done = |f: &Lies, b: Vec<u8>| -> Result<(), Wrong> { if self.whole_is(f.3, &b) { take(f.2, b) } else { Err(Wrong::Damaged) } };
        // a file that lies across the border of two runs: whoever brings its last piece puts it together
        let half = |f: &Lies, at: u64, b: Vec<u8>| -> Result<(), Wrong> {
            let whole = {
                let mut h = halves.lock().unwrap_or_else(|e| e.into_inner());
                let e = h.entry(f.2).or_default();
                e.0 += b.len() as u64;
                e.1.push((at, b));
                if e.0 < f.1 { None } else { h.remove(&f.2) }
            };
            let Some((_, mut all)) = whole else { return Ok(()) };
            all.sort_by_key(|p| p.0);
            done(f, all.into_iter().flat_map(|p| p.1).collect())
        };
        hands(most, runs.len(), &|r| {
            let (r, files) = runs[r];
            let (from, end) = (starts[r].1, ends(r));
            let packed = starts[r].0 as usize;
            let mut hand = Hand { at: from, files, buf: Vec::new(), first: from, done: &done, half: &half, wrong: None, enough: AtomicBool::new(false) };
            // SAFETY: the packed bytes are ours; `piece` gets this very hand back and nothing else.
            let ok = unsafe { seven_run(&o, o.d.add(packed), o.n as usize - packed, end - from, piece, (&raw mut hand).cast()) } != 0;
            match hand.wrong.take() {
                Some(w) => Err(w),
                None if !ok => Err(Wrong::Damaged),
                None => hand.rest(),
            }
        })
    }
}

/// One of several who unpack a block: what of the wanted files has come so far.
struct Hand<'a> {
    at: u64,
    files: &'a [Lies],
    buf: Vec<u8>,
    first: u64,
    done: &'a (dyn Fn(&Lies, Vec<u8>) -> Result<(), Wrong> + Sync),
    half: &'a (dyn Fn(&Lies, u64, Vec<u8>) -> Result<(), Wrong> + Sync),
    wrong: Option<Wrong>,
    enough: AtomicBool,
}

impl Hand<'_> {
    fn piece(&mut self, d: &[u8]) -> Result<(), Wrong> {
        let end = self.at + d.len() as u64;
        while let Some(f) = self.files.first().copied() {
            let (a, b) = (f.0.max(self.at), (f.0 + f.1).min(end));
            if a >= end {
                break;
            }
            if self.buf.is_empty() {
                self.buf.reserve_exact((f.0 + f.1 - a).min(super::MOST) as usize);
            }
            self.buf.extend_from_slice(&d[(a - self.at) as usize..(b - self.at) as usize]);
            if b < f.0 + f.1 {
                break;
            }
            let all = std::mem::take(&mut self.buf);
            self.files = &self.files[1..];
            if f.0 >= self.first { (self.done)(&f, all)? } else { (self.half)(&f, self.first, all)? }
        }
        self.at = end;
        self.enough.store(self.files.is_empty(), Ordering::Relaxed);
        Ok(())
    }

    /// What is left at the end of a run is the front of a file that goes on in the next.
    fn rest(&mut self) -> Result<(), Wrong> {
        match self.files.first().copied() {
            Some(f) if self.files.len() == 1 && !self.buf.is_empty() => (self.half)(&f, f.0.max(self.first), std::mem::take(&mut self.buf)),
            Some(_) => Err(Wrong::Damaged),
            None => Ok(()),
        }
    }
}

unsafe extern "C" fn piece(of: *mut c_void, d: *const u8, n: usize) -> i32 {
    // SAFETY: the hand that has called for this run, on its own thread; the bytes are good until this returns.
    let (h, d) = unsafe { (&mut *of.cast::<Hand>(), std::slice::from_raw_parts(d, n)) };
    let r = catch_unwind(AssertUnwindSafe(|| h.piece(d))).unwrap_or(Err(Wrong::Damaged));
    if let Err(w) = r {
        h.wrong = Some(w);
        return 0;
    }
    !h.enough.load(Ordering::Relaxed) as i32
}
