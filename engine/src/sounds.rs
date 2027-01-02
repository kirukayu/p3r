//! The game's sounds, smaller and to the last byte the same once they are unpacked. Every voice and every song is a CRI HCA wave in an archive of its own kind (.awb); the numbers in its frames are
//! written in fixed short codes, and hcz.c writes the same numbers in as many bits as they are worth (its head says how). The port unpacks a piece when the game asks for it: that file is the
//! runtime's own (runtime/src/common/hcz.c). A piece that got smaller the old way stays as it lay.
//! Which it is for each piece, and how long it gets, is known beforehand (port/sounds.tab, made by examples/sound_table.rs): the title's tables stand in front of its files.

use std::collections::HashMap;
use std::io::{self, Read};
use std::sync::{Arc, OnceLock};

use sha2::{Digest, Sha256};

use crate::archive::Entry;
use crate::{Fail, Res, nso, z};

pub const TABLE: &str = "sounds.tab";
/// So much of a file is packed at a time, and has to be unpacked at once.
pub const PIECE: usize = 1 << 16;
/// Pieces that are worked on together.
const BATCH: usize = 48;
/// Bit of a size in the table: the piece stays as it lay.
pub const OLD: u32 = 1 << 31;

/// What has to be known of a wave to read its frames (hcz.h).
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Wave {
    key: u64,
    frame: u16,
    channels: u8,
    cipher: u8,
}

/// Whole frames of a wave one behind the other, or bytes that stay as they are (-1).
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Part {
    wave: i32,
    bytes: u32,
}

unsafe extern "C" {
    fn hcz_ready() -> bool;
    fn hcz_head(b: *const u8, n: u32, key: u64, sub: u16, w: *mut Wave, head: *mut u32, frames: *mut u32) -> bool;
    fn hcz_pack_room() -> u32;
    fn hcz_pack(room: *mut u64, b: *const u8, n: u32, part: *const Part, parts: u32, wave: *const Wave, waves: u32, out: *mut u8, size: u32) -> u32;
    fn hcz_unpack(room: *mut u64, out: *mut u8, n: u32, b: *const u8, m: u32) -> bool;
}

/// Its tables are made once, before anybody packs.
fn ready() {
    static READY: OnceLock<bool> = OnceLock::new();
    // SAFETY: once, and nobody goes on before it has come back
    assert!(*READY.get_or_init(|| unsafe { hcz_ready() }));
}

pub struct Packer(Vec<u64>);

impl Default for Packer {
    fn default() -> Self {
        ready();
        // SAFETY: says a number
        Packer(vec![0; unsafe { hcz_pack_room() } as usize / 8 + 1])
    }
}

impl Packer {
    /// The piece packed; what comes out was unpacked again and compared (hcz.c). Nothing: it would not get smaller.
    pub fn pack(&mut self, d: &[u8], parts: &[Part], waves: &[Wave]) -> Option<Vec<u8>> {
        let mut o = vec![0; PIECE + 4096];
        // SAFETY: each place comes with its size, and the room is as large as it is wanted
        let n = unsafe { hcz_pack(self.0.as_mut_ptr(), d.as_ptr(), d.len() as u32, parts.as_ptr(), parts.len() as u32, waves.as_ptr(), waves.len() as u32, o.as_mut_ptr(), o.len() as u32) } as usize;
        o.truncate(n);
        (n > 0 && n <= PIECE).then_some(o)
    }

    pub fn unpack(&mut self, d: &[u8], size: usize) -> Option<Vec<u8>> {
        let mut o = vec![0; size];
        // SAFETY: as above
        unsafe { hcz_unpack(self.0.as_mut_ptr(), o.as_mut_ptr(), size as u32, d.as_ptr(), d.len() as u32) }.then_some(o)
    }
}

/// The number the game opens its sounds with: two instructions of its program put it together.
pub fn key(main: &nso::Module) -> Res<u64> {
    const AT: [usize; 2] = [0x57_DEFC, 0x57_DF08];
    crate::paks::key(main)?; // (the build these places belong to)
    let [low, high] = AT.map(|a| u32::from_le_bytes(main.image[a..a + 4].try_into().unwrap()));
    // movz w8, #low; movk w8, #high, lsl #16
    if low & 0xFFE0_001F != 0x5280_0008 || high & 0xFFE0_001F != 0x72A0_0008 {
        return Err(Fail::damaged("the program does not open its sounds where it should"));
    }
    Ok((low >> 5 & 0xFFFF | (high >> 5 & 0xFFFF) << 16) as u64)
}

/// Goes through an .awb from its beginning, piece after piece, and says what lies in each.
pub struct Walk {
    key: u64,
    at: u64,
    /// The archive's own head until it is there in full.
    head: Vec<u8>,
    /// Where each wave begins and ends.
    waves: Option<Vec<(u64, u64)>>,
    sub: u16,
    next: usize,
    /// The wave it is in: where its first frame begins, where its last one ends.
    open: Option<(Wave, u64, u64)>,
    /// The end of the piece before: a wave's head may begin there.
    tail: Vec<u8>,
}

const HEAD: usize = 4096;

impl Walk {
    pub fn new(key: u64) -> Self {
        Walk { key, at: 0, head: Vec::new(), waves: None, sub: 0, next: 0, open: None, tail: Vec::new() }
    }

    fn list(&mut self) {
        let b = &self.head;
        let u16_at = |a: usize| u16::from_le_bytes(b[a..a + 2].try_into().unwrap());
        if b.len() >= 16 && &b[..4] != b"AFS2" {
            (self.waves, self.head) = (Some(Vec::new()), Vec::new());
            return;
        }
        if b.len() < 16 {
            return;
        }
        let (wide, id, count, align) = (b[5] as usize, u16_at(6) as usize, u32::from_le_bytes(b[8..12].try_into().unwrap()) as usize, u16_at(12).max(1) as u64);
        if !matches!(wide, 2 | 4) || count > 1 << 20 {
            (self.waves, self.head) = (Some(Vec::new()), Vec::new());
            return;
        }
        let from = 16 + id * count;
        let Some(t) = b.get(from..from + wide * (count + 1)) else { return };
        let o: Vec<u64> = t.chunks_exact(wide).map(|c| if wide == 2 { u16::from_le_bytes([c[0], c[1]]) as u64 } else { u32::from_le_bytes(c.try_into().unwrap()) as u64 }).collect();
        self.sub = u16_at(14);
        self.waves = Some(o.windows(2).map(|w| (w[0].next_multiple_of(align), w[1])).collect());
        self.head = Vec::new();
    }

    pub fn piece(&mut self, d: &[u8]) -> (Vec<Part>, Vec<Wave>) {
        let (from, to) = (self.at, self.at + d.len() as u64);
        self.at = to;
        if self.waves.is_none() {
            self.head.extend(d);
            self.list();
        }
        let (mut parts, mut waves, mut at) = (Vec::new(), Vec::new(), from);
        let list = self.waves.take().unwrap_or_default();
        while let Some(&(a, e)) = list.get(self.next) {
            if a >= to || waves.len() == 250 {
                break;
            }
            if self.open.is_none() {
                // its head: here, or begun in the piece before
                let have: Vec<u8> = if a >= from {
                    d[(a - from) as usize..d.len().min((a - from) as usize + HEAD)].to_vec()
                } else {
                    let back = (from - a) as usize;
                    if back > self.tail.len() { Vec::new() } else { [&self.tail[self.tail.len() - back..], &d[..d.len().min(HEAD)]].concat() }
                };
                let whole = have.len() >= 8 && u16::from_be_bytes([have[6], have[7]]) as usize <= have.len();
                let (mut w, mut head, mut frames) = (Wave { key: 0, frame: 0, channels: 0, cipher: 0 }, 0, 0);
                // SAFETY: the bytes come with their number; the other three are written to
                if whole && e > a && unsafe { hcz_head(have.as_ptr(), have.len() as u32, self.key, self.sub, &mut w, &mut head, &mut frames) } {
                    let first = a + head as u64;
                    let n = (frames as u64).min(e.saturating_sub(first) / w.frame as u64);
                    self.open = Some((w, first, first + n * w.frame as u64));
                } else if whole || e <= to {
                    self.next += 1;
                    continue;
                } else {
                    break;
                }
            }
            let (w, first, end) = self.open.unwrap();
            let f = w.frame as u64;
            let low = first.max(first + from.saturating_sub(first).div_ceil(f) * f);
            let high = if end <= to { end } else { first + to.saturating_sub(first) / f * f };
            if low < high {
                if low > at {
                    parts.push(Part { wave: -1, bytes: (low - at) as u32 });
                }
                parts.push(Part { wave: waves.len() as i32, bytes: (high - low) as u32 });
                waves.push(w);
                at = high;
            }
            if end > to {
                break;
            }
            self.open = None;
            self.next += 1;
        }
        if at < to {
            parts.push(Part { wave: -1, bytes: (to - at) as u32 });
        }
        self.waves = (!list.is_empty() || self.head.is_empty()).then_some(list);
        self.tail.extend(d);
        self.tail.drain(..self.tail.len().saturating_sub(HEAD));
        (parts, waves)
    }
}

/// The table: for each file of sounds (by the sum of its path in small letters) how long each piece gets.
#[derive(Clone, Default)]
pub struct Table(pub HashMap<u64, Arc<Vec<u32>>>);

const MARK: &[u8] = b"sounds 1\n";

pub fn name(path: &str) -> u64 {
    u64::from_be_bytes(Sha256::digest(path.to_lowercase())[..8].try_into().unwrap())
}

impl Table {
    pub fn of(&self, path: &str) -> Option<Arc<Vec<u32>>> {
        self.0.get(&name(path)).cloned()
    }

    pub fn write(&self) -> Vec<u8> {
        let mut all: Vec<_> = self.0.iter().collect();
        all.sort();
        let mut b = (all.len() as u32).to_le_bytes().to_vec();
        for (n, v) in &all {
            b.extend(n.to_le_bytes());
            b.extend((v.len() as u32).to_le_bytes());
        }
        all.iter().flat_map(|a| a.1.iter()).for_each(|s| b.extend((((s & !OLD) - 1) as u16).to_le_bytes()));
        all.iter().flat_map(|a| a.1.iter()).for_each(|s| b.push((s & OLD != 0) as u8));
        [MARK, &(b.len() as u32).to_le_bytes(), &z::pack(&b)].concat()
    }

    pub fn read(b: &[u8]) -> Option<Self> {
        let b = b.strip_prefix(MARK)?;
        let b = z::unpack(b.get(4..)?, u32::from_le_bytes(b[..4].try_into().unwrap()) as usize)?;
        let n = u32::from_le_bytes(b.get(..4)?.try_into().unwrap()) as usize;
        let heads: Vec<(u64, usize)> = b.get(4..4 + 12 * n)?.chunks_exact(12).map(|c| (u64::from_le_bytes(c[..8].try_into().unwrap()), u32::from_le_bytes(c[8..].try_into().unwrap()) as usize)).collect();
        let all: usize = heads.iter().map(|h| h.1).sum();
        let (sizes, old) = b.get(4 + 12 * n..)?.split_at_checked(2 * all)?;
        let mut at = 0;
        let t = heads.into_iter().map(|(h, k)| {
            let v = (at..at + k).map(|i| (u16::from_le_bytes([sizes[2 * i], sizes[2 * i + 1]]) as u32 + 1) | if old.get(i) == Some(&1) { OLD } else { 0 }).collect();
            at += k;
            (h, Arc::new(v))
        });
        Some(Table(t.collect())).filter(|_| old.len() == all)
    }
}

/// A file of sounds on its way from the old archive into the new one, batch after batch.
pub struct Work {
    entry: Entry,
    /// What the table says of it; nothing while the table is made.
    sizes: Option<Arc<Vec<u32>>>,
    walk: Walk,
    /// Where each piece lies in the old archive, from the file's beginning there; nothing if the file is not packed there.
    blocks: Option<Vec<(u64, u64)>>,
    threads: usize,
    k: usize,
    /// Of the file's bytes there, so many have gone by.
    gone: u64,
}

fn bad() -> io::Error {
    io::ErrorKind::InvalidData.into()
}

impl Work {
    pub fn new(entry: Entry, sizes: Option<Arc<Vec<u32>>>, key: u64, threads: usize) -> Self {
        Work { entry, sizes, walk: Walk::new(key), blocks: None, threads: threads.max(1), k: 0, gone: 0 }
    }

    pub fn pieces(e: &Entry) -> usize {
        e.full.div_ceil(PIECE as u64) as usize
    }

    /// Whether this can be done with the file at all.
    pub fn fits(e: &Entry) -> bool {
        !e.locked && e.full > 0 && Self::pieces(e) < 0xFFFF && (e.way == 0 || e.way == 1 && (e.step as usize == PIECE || Self::pieces(e) == 1))
    }

    fn take(&mut self, old: &mut dyn Read, n: u64) -> io::Result<Vec<u8>> {
        let mut b = vec![0; usize::try_from(n).ok().filter(|n| *n < 1 << 28).ok_or_else(bad)?];
        old.read_exact(&mut b)?;
        self.gone += n;
        Ok(b)
    }

    /// The next pieces, one behind the other, and how long each is (with OLD); nothing when the file is through. `old`: the old archive, standing where this left it.
    pub fn next(&mut self, old: &mut dyn Read) -> io::Result<Option<(Vec<u8>, Vec<u32>)>> {
        let all = Self::pieces(&self.entry);
        if self.k == all {
            return Ok(None);
        }
        if self.k == 0 {
            // what stands in front of the file: its sizes, and of a packed one where its pieces lie
            let front = self.take(old, if self.entry.way == 0 { 53 } else { 57 + 16 * all as u64 })?;
            if self.entry.way != 0 {
                if u32::from_le_bytes(front[48..52].try_into().unwrap()) as usize != all {
                    return Err(bad());
                }
                let two = |c: &[u8]| (u64::from_le_bytes(c[..8].try_into().unwrap()), u64::from_le_bytes(c[8..].try_into().unwrap()));
                self.blocks = Some(front[52..52 + 16 * all].chunks_exact(16).map(two).collect());
            }
        }
        let last = (self.k + BATCH).min(all);
        let full = |k: usize| (self.entry.full - (k * PIECE) as u64).min(PIECE as u64) as usize;
        let sizes: Vec<usize> = (self.k..last).map(full).collect();
        let mut raw = Vec::with_capacity(last - self.k);
        for k in self.k..last {
            let n = match &self.blocks {
                None => sizes[k - self.k] as u64,
                Some(b) => {
                    let (a, e) = b[k];
                    let gap = a.checked_sub(self.gone).ok_or_else(bad)?;
                    self.take(old, gap)?;
                    e.checked_sub(a).filter(|n| *n <= 2 * PIECE as u64).ok_or_else(bad)?
                }
            };
            raw.push(self.take(old, n)?);
        }
        let plain: Vec<Option<Vec<u8>>> = match self.blocks {
            None => Vec::new(),
            Some(_) => many(self.threads, raw.len(), || (), |_, i| z::unpack(&raw[i], sizes[i]).filter(|d| d.len() == sizes[i])),
        };
        if plain.iter().any(|p| p.is_none()) {
            return Err(bad());
        }
        let here = |i: usize| plain.get(i).map_or(&raw[i], |p| p.as_ref().unwrap());
        let what: Vec<_> = (0..raw.len()).map(|i| self.walk.piece(here(i))).collect();
        let (from, known, packed) = (self.k, &self.sizes, self.blocks.is_some());
        let made = many(self.threads, raw.len(), Packer::default, |p, i| {
            let want = known.as_ref().map(|s| s[from + i]);
            if want.is_some_and(|w| w & OLD != 0) {
                return packed.then(|| (raw[i].clone(), OLD));
            }
            match p.pack(here(i), &what[i].0, &what[i].1) {
                Some(d) if want.is_none() && packed && raw[i].len() <= d.len() => Some((raw[i].clone(), OLD)),
                None if want.is_none() && packed => Some((raw[i].clone(), OLD)),
                d => d.map(|d| (d, 0)),
            }
        });
        let (mut out, mut said) = (Vec::new(), Vec::new());
        for (i, m) in made.into_iter().enumerate() {
            let (d, old) = m.ok_or_else(bad)?;
            let n = d.len() as u32 | old;
            if known.as_ref().is_some_and(|s| s[from + i] != n) {
                return Err(bad());
            }
            out.extend(d);
            said.push(n);
        }
        self.k = last;
        Ok(Some((out, said)))
    }

    /// How many bytes of the old archive it has taken.
    pub fn gone(&self) -> u64 {
        self.gone
    }
}

/// Each of so many done by some hand, the answers in their order.
fn many<T: Send, W>(threads: usize, n: usize, hand: impl Fn() -> W + Sync, each: impl Fn(&mut W, usize) -> T + Sync) -> Vec<T> {
    let next = std::sync::atomic::AtomicUsize::new(0);
    let mut all: Vec<(usize, T)> = std::thread::scope(|s| {
        let h: Vec<_> = (0..threads.min(n))
            .map(|_| {
                s.spawn(|| {
                    let (mut w, mut v) = (hand(), Vec::new());
                    loop {
                        let i = next.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
                        if i >= n {
                            return v;
                        }
                        v.push((i, each(&mut w, i)));
                    }
                })
            })
            .collect();
        h.into_iter().flat_map(|h| h.join().unwrap()).collect()
    });
    all.sort_by_key(|a| a.0);
    all.into_iter().map(|a| a.1).collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn crc(b: &[u8]) -> [u8; 2] {
        b.iter().fold(0u16, |c, x| (0..8).fold(c ^ (*x as u16) << 8, |c, _| if c & 0x8000 != 0 { c << 1 ^ 0x8005 } else { c << 1 })).to_be_bytes()
    }

    /// A wave as the game's are, without a cipher: frames that say nothing at all, some of them the same as the one before, some written in a way no encoder writes.
    fn wave(frames: u32, seed: u32) -> Vec<u8> {
        let mut h = b"HCA\0\x03\x00\x00\x60fmt\0\x01\x00\xBB\x80".to_vec();
        h.extend(frames.to_be_bytes());
        h.extend([0; 4]);
        h.extend(b"comp\x01\x55\x00\x0F\x01\x01\x80\x80\0\0\0\0ciph\0\0pad\0");
        h.resize(94, 0);
        h.extend(crc(&h));
        let mut x = seed;
        for i in 0..frames {
            let mut f = vec![0xFF, 0xFF];
            f.extend((i / 3 * 0x85).to_le_bytes());
            f.resize(339, 0);
            f[4] &= 0x1F; // (no loudness: nothing more in it)
            f[5] = 0;
            if i % 7 == 5 {
                f[2..].iter_mut().for_each(|b| {
                    x = x.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
                    *b = (x >> 24) as u8;
                });
            }
            h.extend(&f);
            h.extend(crc(&f));
        }
        h
    }

    fn archive(waves: &[Vec<u8>]) -> Vec<u8> {
        let mut b = b"AFS2\x02\x04\x02\0".to_vec();
        b.extend((waves.len() as u32).to_le_bytes());
        b.extend([32, 0, 0, 0]);
        (0..waves.len()).for_each(|i| b.extend((i as u16).to_le_bytes()));
        let mut at = b.len() + 4 * (waves.len() + 1);
        b.extend((at as u32).to_le_bytes());
        for w in waves {
            at = at.next_multiple_of(32) + w.len();
            b.extend((at as u32).to_le_bytes());
        }
        for w in waves {
            b.resize(b.len().next_multiple_of(32), 0);
            b.extend(w);
        }
        b
    }

    #[test]
    fn every_byte_comes_back() {
        let a = archive(&[wave(500, 1), b"no wave at all, but it lies among them".repeat(99), wave(3, 2), wave(700, 3)]);
        let (mut w, mut p, mut coded, mut small) = (Walk::new(0), Packer::default(), 0, 0);
        for d in a.chunks(PIECE) {
            let (parts, waves) = w.piece(d);
            assert_eq!(parts.iter().map(|p| p.bytes as usize).sum::<usize>(), d.len());
            coded += parts.iter().filter(|p| p.wave >= 0).map(|p| p.bytes as usize).sum::<usize>();
            let z = p.pack(d, &parts, &waves).unwrap();
            small += z.len();
            assert_eq!(p.unpack(&z, d.len()).unwrap(), d);
            // damaged, it gives an answer and nothing worse
            for k in (0..z.len()).step_by(997) {
                let mut q = z.clone();
                q[k] ^= 0x41;
                p.unpack(&q, d.len());
                p.unpack(&z[..k], d.len());
            }
        }
        // all frames but those a piece ends in, and the wrong ones a seventh of them as they are
        assert!(coded > 1203 * 341 - 2 * 341 * a.len().div_ceil(PIECE) && small < a.len() / 4, "{coded} {small} {}", a.len());
    }

    #[test]
    fn a_file_that_is_no_archive_stays_bytes() {
        let d = b"something else".repeat(9000);
        let mut w = Walk::new(0);
        for d in d.chunks(PIECE) {
            assert_eq!(w.piece(d).0, [Part { wave: -1, bytes: d.len() as u32 }]);
        }
    }

    #[test]
    fn the_table_goes_there_and_back() {
        let t = Table([("A/b.awb", vec![1, 65536, 17 | OLD]), ("c.awb", vec![300])].into_iter().map(|(n, v)| (name(n), Arc::new(v))).collect());
        let b = t.write();
        let r = Table::read(&b).unwrap();
        assert!(r.0 == t.0 && r.of("a/B.AWB").unwrap()[2] == 17 | OLD);
        assert!(Table::read(&b[..b.len() - 9]).is_none());
    }
}
