//! The Switch 2's shader code stays out of the console's memory, and out of a game that is packed anew.
//!
//! Every material of the game carries the machine code of its shaders in its own package: a list of hashes, then a list of records, each packed (LZ4): a head, the code, the control section, a tail. There are 429,000 of them, 1.9 GB
//! as they lie there. None of that code can run on the older console; the port draws with its own translations and takes no more out of a record than the shader's name.
//!
//! `table` writes every different record once more without its code (52,000, of 644 bytes) into the port's file `shaders.stub`, where the runtime (src/runtime/stubs.c) finds it by its hash. The shader's name stands where a number of the
//! compiler's was, and the control section has a version of its own. `Table::bare` puts noughts in the place of each of these records of a package, so that nothing else in it moves; the runtime exchanges them as it does the real ones.
//! The few records with constants behind the code stay as they are.

use std::collections::BTreeMap;
use std::sync::Mutex;
use std::sync::atomic::{AtomicUsize, Ordering};

use sha2::{Digest, Sha256};

use crate::dump::Random;
use crate::paks::{Paks, Wanted};
use crate::shaders::{self, Index};
use crate::tight::Packer;
use crate::{Fail, Kind, Res};

const MARK: [u8; 8] = [0x34, 0x12, 0x76, 0x98, 0xC9, 0, 0, 0];
/// The version of a control section whose shader has no code (o2n/stubs.h).
const BARE: u32 = 0x53C9;
/// So many bytes stand where the code was.
const LEFT: usize = 16;
/// Records in one block of the table.
const PER: usize = 16;
/// No record is larger in full. What only looks like one may claim anything, and nobody's memory is asked for that.
const MOST: usize = 16 << 20;
pub const FILE: &str = "shaders.stub";

fn u32_at(b: &[u8], a: usize) -> usize {
    b.get(a..a + 4).map_or(0, |v| u32::from_le_bytes(v.try_into().unwrap()) as usize)
}

/// One record of a package's list.
pub struct Entry {
    pub hash: [u8; 20],
    /// Where its bytes begin in the package, and how many there are. The size they unpack to and the kind of shader (5 bytes) come behind them.
    pub at: usize,
    pub size: usize,
}

/// Every list of shaders in a package: how many, so many hashes of 20 bytes, how many again, so many records. What looks like one and is none does not hold together.
pub fn lists(b: &[u8]) -> Vec<Vec<Entry>> {
    let (mut out, mut a) = (Vec::new(), 24);
    while a + 64 < b.len() {
        let n = u32_at(b, a);
        if n == 0 || n > 65_536 || a < 4 + 20 * n || u32_at(b, a - 20 * n - 4) != n {
            a += 1;
            continue;
        }
        let (mut at, mut list) = (a + 4, Vec::with_capacity(n));
        for i in 0..n {
            let size = u32_at(b, at);
            if size < 16 || at + 4 + size + 5 > b.len() || !(size.min(64)..=MOST).contains(&u32_at(b, at + 4 + size)) || b[at + 4 + size + 4] > 11 {
                break;
            }
            list.push(Entry { hash: b[a - 20 * (n - i)..a - 20 * (n - i) + 20].try_into().unwrap(), at: at + 4, size });
            at += 4 + size + 5;
        }
        if list.len() == n && whole(b, &list[0]).is_some() {
            a = at;
            out.push(list);
        } else {
            a += 1;
        }
    }
    out
}

/// A record as it is in full.
fn whole(b: &[u8], e: &Entry) -> Option<Vec<u8>> {
    let (raw, size) = (b.get(e.at..e.at + e.size)?, u32_at(b, e.at + e.size));
    let w = if size == e.size { raw.to_vec() } else { lz4_flex::block::decompress(raw, size).ok()? };
    (w.len() == size && w.starts_with(b"LSLG")).then_some(w)
}

/// A record without its code. Nothing: it has constants of its own behind the code, or is not written as they all are (one of the engine's own).
fn stub(w: &[u8]) -> Option<Vec<u8>> {
    let k = w.windows(8).position(|x| x == MARK).filter(|&k| k > 8 && k + 0x48 <= w.len())?;
    let (constants, code) = (u32_at(w, k + 0x40), u32_at(w, k + 0x44));
    let c = (k - 4).checked_sub(code).filter(|&c| c >= 4 && u32_at(w, c - 4) == code && constants >= code && code > LEFT)?;
    let name = Sha256::new().chain_update(&w[k..k + 0x30]).chain_update([0; 4]).chain_update(&w[k + 0x34..k + 0x48]).chain_update(&w[c..c + code]).finalize();
    let name = u64::from_be_bytes(name[..8].try_into().unwrap());
    let mut s = w[..c - 4].to_vec();
    s.extend((LEFT as u32).to_le_bytes());
    s.extend([0; LEFT]);
    let n = s.len() + 4;
    s.extend(&w[k - 4..]);
    s[n + 4..n + 8].copy_from_slice(&BARE.to_le_bytes());
    s[n + 0x10..n + 0x18].fill(0);
    s[n + 0x28..n + 0x30].copy_from_slice(&name.to_le_bytes());
    for at in [0x40, 0x44] {
        s[n + at..n + at + 4].copy_from_slice(&(LEFT as u32).to_le_bytes());
    }
    Some(s)
}

/// What `gather` will read of the archives, beside what the index of the shaders takes.
pub fn want(paks: &Paks, index: &Index, more: &str, w: &mut Wanted) {
    index.want(paks, w);
    more.lines().filter(|l| !l.starts_with('#')).for_each(|p| paks.want(w, p));
}

/// Every record there is: the packages the index of the shaders names have nearly all of them, those of port/stubs.idx the rest; the engine's own lie in the older archive.
pub fn gather(old: &Random, paks: &Paks, index: &Index, more: &str, threads: usize, going: &(dyn Fn() -> bool + Sync)) -> Res<Table> {
    let all: Vec<&str> = index.paths().chain(more.lines().filter(|l| !l.starts_with('#'))).collect();
    let (next, out) = (AtomicUsize::new(0), Mutex::new(Ok(Table::default())));
    std::thread::scope(|s| {
        for _ in 0..threads {
            s.spawn(|| {
                let mut t = Table::default();
                let mut r = Ok(());
                while let Some(p) = all.get(next.fetch_add(1, Ordering::Relaxed)).filter(|_| going() && r.is_ok()) {
                    r = paks.asset(p).and_then(|b| t.add(&b.0));
                }
                let mut o = out.lock().unwrap();
                match (&mut *o, r) {
                    (Ok(all), Ok(())) => all.merge(t),
                    (_, Err(e)) => *o = Err(e),
                    _ => {}
                }
            });
        }
    });
    let mut t = out.into_inner().unwrap()?;
    if !going() {
        return Err(Fail::new(Kind::Stopped, "while the shaders' records were read"));
    }
    t.add(&shaders::global(old)?)?;
    Ok(t)
}

/// For whoever makes the port (examples/stub_table.rs, tight_table.rs): every package of the game that has shaders: its archive, its place in that one's table, its path.
pub fn everywhere(paks: &Paks, threads: usize) -> Vec<(usize, usize, String)> {
    /// What has more than this is a place of the game, and has none.
    const MOST: u64 = 64 << 20;
    let all: Vec<(usize, usize, &String)> = paks.names.iter().map(|(p, &(k, i))| (k, i, p)).filter(|&(k, i, _)| paks.tocs[k].0.chunks[i].id[11] == 2 && paks.tocs[k].0.chunks[i].size < MOST).collect();
    let (next, out) = (AtomicUsize::new(0), Mutex::new(Vec::new()));
    std::thread::scope(|s| {
        for _ in 0..threads {
            s.spawn(|| {
                while let Some(&(k, i, p)) = all.get(next.fetch_add(1, Ordering::Relaxed)) {
                    if paks.chunk(k, i).is_ok_and(|b| !lists(&b).is_empty()) {
                        out.lock().unwrap().push((k, i, p.clone()));
                    }
                }
            });
        }
    });
    let mut v = out.into_inner().unwrap();
    v.sort();
    v
}

/// The records of the game without their code, by the first eight bytes of their hashes: the record, and the low half of its packed size.
#[derive(Default)]
pub struct Table(BTreeMap<u64, (Vec<u8>, u16)>);

impl Table {
    /// All records of a package that are not there yet.
    pub fn add(&mut self, b: &[u8]) -> Res<()> {
        for e in lists(b).iter().flatten() {
            let name = u64::from_le_bytes(e.hash[..8].try_into().unwrap());
            if e.size == LEFT || self.0.contains_key(&name) {
                continue;
            }
            let w = whole(b, e).ok_or_else(|| Fail::damaged("a shader of the game does not unpack"))?;
            if let Some(s) = stub(&w) {
                self.0.insert(name, (s, e.size as u16));
            }
        }
        Ok(())
    }

    /// Noughts for every record of a package that the table has; how many bytes.
    pub fn bare(&self, b: &mut [u8]) -> usize {
        let all = lists(b);
        let mut n = 0;
        for e in all.iter().flatten() {
            let name = u64::from_le_bytes(e.hash[..8].try_into().unwrap());
            if self.0.get(&name).is_some_and(|r| r.1 == e.size as u16) {
                b[e.at..e.at + e.size].fill(0);
                n += e.size;
            }
        }
        n
    }

    pub fn merge(&mut self, other: Table) {
        self.0.extend(other.0);
    }

    pub fn len(&self) -> usize {
        self.0.len()
    }

    pub fn is_empty(&self) -> bool {
        self.0.is_empty()
    }

    /// The records in the order they lie in: those that are alike beside each other. Each one's name; and for every name where its record comes.
    fn order(&self) -> (Vec<u64>, BTreeMap<u64, u32>) {
        let name = |s: &[u8]| s.windows(8).position(|x| x[..4] == MARK[..4] && x[4..] == BARE.to_le_bytes()).map_or(0, |k| k + 0x28);
        let mut all: Vec<(Vec<u8>, u64)> = self
            .0
            .iter()
            .map(|(k, (s, _))| {
                let (mut s, n) = (s.clone(), name(s));
                s[n..n + 8].fill(0);
                (s, *k)
            })
            .collect();
        all.sort();
        let way = all.iter().enumerate().map(|(i, (_, k))| (*k, i as u32)).collect();
        (all.into_iter().map(|x| x.1).collect(), way)
    }

    /// The file for the runtime: a head; the names in their order, where the record of each comes, the low halves of the packed sizes; then, in the records' own order, their sizes; where the blocks begin, the blocks.
    pub fn file(&self) -> Vec<u8> {
        let (order, way) = self.order();
        let mut p = Packer::new();
        let (mut at, mut blocks) = (vec![0u32], Vec::new());
        for run in order.chunks(PER) {
            let d: Vec<u8> = run.iter().flat_map(|k| self.0[k].0.iter().copied()).collect();
            blocks.extend(p.pack(&d, 0, None, 19).expect("records without code are alike"));
            at.push(blocks.len() as u32);
        }
        let mut out = b"O2NSTUB1".to_vec();
        for v in [order.len(), PER, at.len() - 1, blocks.len()] {
            out.extend((v as u32).to_le_bytes());
        }
        self.0.keys().for_each(|k| out.extend(k.to_le_bytes()));
        way.values().for_each(|i| out.extend(i.to_le_bytes()));
        at.iter().for_each(|a| out.extend(a.to_le_bytes()));
        self.0.values().for_each(|r| out.extend(r.1.to_le_bytes()));
        order.iter().for_each(|k| out.extend((self.0[k].0.len() as u16).to_le_bytes()));
        out.extend(blocks);
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A record as the game's are, with so much code.
    fn record(code: usize, constants: usize, kind: u8) -> Vec<u8> {
        let mut w = b"LSLG".to_vec();
        w.extend([kind; 40]);
        w.extend((code as u32).to_le_bytes());
        w.extend((0..code).map(|i| (i / 3) as u8 ^ kind));
        let mut c = vec![0u8; 216];
        c[..8].copy_from_slice(&MARK);
        c[0x10..0x18].fill(kind);
        c[0x28..0x30].fill(kind ^ 9);
        c[0x40..0x44].copy_from_slice(&((code - constants) as u32).to_le_bytes());
        c[0x44..0x48].copy_from_slice(&(code as u32).to_le_bytes());
        w.extend((c.len() as u32).to_le_bytes());
        w.extend(c);
        w.extend([3; 44]);
        w
    }

    fn package(records: &[Vec<u8>]) -> Vec<u8> {
        let n = (records.len() as u32).to_le_bytes();
        let mut b = vec![1u8; 333];
        b.extend(n);
        for i in 0..records.len() {
            b.extend([i as u8 + 1; 20]);
        }
        b.extend(n);
        for r in records {
            let z = lz4_flex::block::compress(r);
            b.extend((z.len() as u32).to_le_bytes());
            b.extend(&z);
            b.extend((r.len() as u32).to_le_bytes());
            b.push(3);
        }
        b.extend([2; 99]);
        b
    }

    /// What only looks like a list may name any size: nobody's memory is asked for it.
    #[test]
    fn no_size_is_taken_on_trust() {
        let p = package(&[record(2048, 0, 1)]);
        let e = &lists(&p)[0][0];
        let at = e.at + e.size;
        for n in [0xFD00_0000u32, 0x6400_0000, MOST as u32 + 1, 3] {
            let mut q = p.clone();
            q[at..at + 4].copy_from_slice(&n.to_le_bytes());
            assert!(lists(&q).is_empty());
        }
    }

    #[test]
    fn the_code_goes_and_nothing_moves() {
        let (a, b, c) = (record(7168, 0, 1), record(2048, 0, 2), record(4096, 256, 3));
        let p = package(&[a.clone(), b, c]);
        let l = lists(&p);
        assert_eq!((l.len(), l[0].len()), (1, 3));
        assert_eq!(l[0][1].hash, [2; 20]);
        let mut t = Table::default();
        t.add(&p).unwrap();
        // the one with constants stays as it is
        assert_eq!(t.len(), 2);
        let mut q = p.clone();
        assert_eq!(t.bare(&mut q), l[0][0].size + l[0][1].size);
        assert!(q.len() == p.len() && q[l[0][0].at..][..l[0][0].size].iter().all(|x| *x == 0));
        let e = &l[0][2];
        assert_eq!(q[e.at..e.at + e.size], p[e.at..e.at + e.size]);
        // all else is as it was
        assert_eq!(q[..l[0][0].at], p[..l[0][0].at]);
        // a record without its code: the parts round it, the shader's name, a version of its own
        let (s, _) = &t.0[&u64::from_le_bytes([1; 8])];
        assert_eq!(s.len(), a.len() - 7168 + LEFT);
        let k = s.len() - 44 - 216;
        assert_eq!((u32_at(s, k + 4), u32_at(s, k + 0x40), u32_at(s, k + 0x44)), (BARE as usize, LEFT, LEFT));
        assert_eq!(s[..44], a[..44]);
        assert_eq!(s[k + 0x48..], a[a.len() - 44 - 216 + 0x48..]);
        assert!(s[k + 0x28..k + 0x30] != [0; 8]);
    }

    #[test]
    fn the_runtimes_file() {
        let records: Vec<Vec<u8>> = (1..41).map(|k| record(600 + 16 * k as usize, 0, k)).collect();
        let mut t = Table::default();
        t.add(&package(&records)).unwrap();
        let f = t.file();
        let (n, per, blocks, bytes) = (u32_at(&f, 8), u32_at(&f, 12), u32_at(&f, 16), u32_at(&f, 20));
        assert_eq!((n, per, blocks, f.len()), (40, PER, 3, 24 + 16 * 40 + 4 * 4 + bytes));
        let (way, at) = (24 + 8 * n, 24 + 12 * n);
        let (was, size) = (at + 4 * (blocks + 1), at + 4 * (blocks + 1) + 2 * n);
        let data = size + 2 * n;
        let two = |a: usize| u16::from_le_bytes([f[a], f[a + 1]]) as usize;
        let mut p = Packer::new();
        for (i, (name, (s, packed))) in t.0.iter().enumerate() {
            assert_eq!(f[24 + 8 * i..32 + 8 * i], name.to_le_bytes());
            let k = u32_at(&f, way + 4 * i);
            assert_eq!((two(was + 2 * i), two(size + 2 * k)), (*packed as usize, s.len()));
            let b = k / per;
            let whole: usize = (b * per..n.min((b + 1) * per)).map(|j| two(size + 2 * j)).sum();
            let from: usize = (b * per..k).map(|j| two(size + 2 * j)).sum();
            let d = p.unpack(&f[data + u32_at(&f, at + 4 * b)..data + u32_at(&f, at + 4 * b + 4)], whole, None).unwrap();
            assert_eq!(d[from..from + s.len()], s[..]);
        }
    }
}
