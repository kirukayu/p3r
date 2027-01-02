//! For whoever makes the port: which way each piece of the newer archives goes (src/tight.rs). `tight_table <dump> <port folder> <folder> [threads]` looks at all of them, lays the
//! archives down in the folder and the table beside them (tight.tab); with `check` for threads it unpacks every piece of those archives the way the console does and holds it against the dump, and the sums of the console's own unpacker
//! (sums.bin), if they lie there, against its own.

use std::collections::{HashMap, HashSet};
use std::io::{Read, Seek, SeekFrom, Write};
use std::sync::Mutex;
use std::sync::atomic::{AtomicUsize, Ordering::Relaxed};

use engine::tight::{self, How, Packer, SORTS, TARGETS, Table, Tight, Toc, Way, every};
use sha2::{Digest, Sha256};

struct Seen {
    sum: [u8; 16],
    size: u32,
    sort: u8,
    /// Packed in a hurry: as it is, and sorted.
    plain: u32,
    best: u32,
    cuts: Vec<(u64, u32)>,
}

const GEAR: [u64; 256] = {
    let (mut g, mut i, mut x) = ([0u64; 256], 0, 0x9E37_79B9_7F4A_7C15u64);
    while i < 256 {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        g[i] = x;
        i += 1;
    }
    g
};

/// Cut where the bytes themselves say so, four thousand or so to a cut: the same bytes are cut the same wherever they lie.
fn cuts(d: &[u8]) -> Vec<(u64, u32)> {
    let (mut v, mut from, mut h) = (Vec::new(), 0, 0u64);
    for x in 1..=d.len() {
        h = (h << 1).wrapping_add(GEAR[d[x - 1] as usize]);
        if (x - from >= 1024 && h >> 52 == 0) || x - from >= 32768 || x == d.len() {
            v.push((u64::from_le_bytes(Sha256::digest(&d[from..x])[..8].try_into().unwrap()), (x - from) as u32));
            (from, h) = (x, 0);
        }
    }
    v
}

fn look(p: &mut Packer, d: &[u8]) -> Seen {
    let size = |p: &mut Packer, how: u8, level: i32| p.pack(d, how, None, level).map_or(d.len(), |x| x.len()) as u32;
    let plain = size(p, 0, 9);
    let sort = if d.len() < 2048 { 0 } else { (0..SORTS.len() as u8).min_by_key(|&k| (size(p, k, 3), k)).unwrap() };
    let best = if sort == 0 { plain } else { size(p, sort, 9) };
    let (sort, best) = if best as u64 * 1000 < plain as u64 * 997 { (sort, best) } else { (0, plain) };
    Seen { sum: Sha256::digest(d)[..16].try_into().unwrap(), size: d.len() as u32, sort, plain, best, cuts: cuts(d) }
}

fn main() {
    let a: Vec<String> = std::env::args().collect();
    let d = engine::dump::Dump::open(std::path::Path::new(&a[1])).unwrap();
    let key = engine::paks::key(&engine::nso::read(&d.whole("exefs/main").unwrap()).unwrap()).unwrap();
    let out = std::path::PathBuf::from(&a[3]);
    let port = |n: &str| std::fs::read_to_string(std::path::Path::new(&a[2]).join(n)).unwrap();
    let paks = engine::paks::Paks::open(&d, &engine::nso::read(&d.whole("exefs/main").unwrap()).unwrap()).unwrap();
    let index = engine::shaders::Index::read(&port("shaders.idx")).unwrap();
    let stubs = std::sync::Arc::new(engine::stubs::gather(&d.random(engine::config::ARCHIVE).unwrap(), &paks, &index, &port("stubs.idx"), 6, &|| true).unwrap());
    std::fs::create_dir_all(&out).unwrap();
    let threads = a.get(4).and_then(|t| t.parse().ok()).unwrap_or(10);
    let t0 = std::time::Instant::now();
    let toc = |from: &str| Toc::read(d.whole(&format!("{}{from}.utoc", tight::DIR)).unwrap()).unwrap();
    // which chunks of each archive have shaders
    let bare: Vec<Vec<u32>> = {
        let with: HashSet<(usize, usize)> = engine::stubs::everywhere(&paks, threads).into_iter().map(|x| (x.0, x.1)).collect();
        TARGETS
            .iter()
            .map(|(_, from, part)| {
                let k = from.as_bytes()[8] as usize - b'0' as usize;
                toc(from).of(*part).iter().enumerate().filter(|(_, i)| with.contains(&(k, **i))).map(|(n, _)| n as u32).collect()
            })
            .collect()
    };
    drop(paks);
    // what the port changes lies in these: each has to be there for itself, packed
    let changed: HashSet<u32> = port("scripts.patch")
        .lines()
        .filter_map(|l| l.strip_prefix("= "))
        .map(|l| {
            let w: Vec<usize> = l.split(' ').take(2).map(|x| x.parse().unwrap()).collect();
            tight::place(&toc(&format!("pakchunk{}-Sage", w[0])), w[0], w[1]).unwrap().0
        })
        .collect();
    println!("{} pieces the port changes", changed.len());
    println!("{} shaders without code; chunks with shaders: {:?}", stubs.len(), bare.iter().map(|b| b.len()).collect::<Vec<_>>());
    if a.get(4).is_some_and(|x| x == "check") {
        return check(&d, &key, &out, &toc, &bare, &stubs);
    }
    // every piece looked at
    let mut all: Vec<Vec<Seen>> = Vec::new();
    for (t, (name, from, part)) in TARGETS.into_iter().enumerate() {
        let seen: Mutex<HashMap<usize, Seen>> = Mutex::default();
        let packers: Mutex<Vec<Packer>> = Mutex::new((0..threads).map(|_| Packer::new()).collect());
        // SAFETY of sharing: a packer is taken by one hand at a time
        struct Hands(Mutex<Vec<Packer>>);
        unsafe impl Sync for Hands {}
        let hands = Hands(packers);
        let h = &hands;
        every(&toc(from), part, d.stream(&format!("{}{from}.ucas", tight::DIR)).unwrap(), &key, (&bare[t], &stubs), threads, &|k, b| {
            let mut p = h.0.lock().unwrap().pop().unwrap();
            let s = look(&mut p, &b);
            h.0.lock().unwrap().push(p);
            seen.lock().unwrap().insert(k, s);
        })
        .unwrap();
        let mut m = seen.into_inner().unwrap();
        all.push((0..m.len()).map(|k| m.remove(&k).unwrap()).collect());
        println!("{name}: {} pieces looked at, {:.0} s", all.last().unwrap().len(), t0.elapsed().as_secs_f64());
    }
    // in their order: the same as an earlier one of this archive; or most of it in one earlier piece; or by itself
    let (mut first, mut owner): (HashMap<[u8; 16], (u8, u32)>, HashMap<u64, (u8, u32)>) = Default::default();
    let mut table = Table::default();
    let mut n = [0usize; 3];
    for (t, v) in all.iter().enumerate() {
        let mut how = Vec::with_capacity(v.len());
        for (k, s) in v.iter().enumerate() {
            let me = (t as u8, k as u32);
            let own = changed.contains(&((t as u32) << 24 | k as u32));
            assert!(!own || s.best < s.size, "a piece the port changes does not get smaller");
            if let Some(&(w, j)) = first.get(&s.sum)
                && w as usize == t
                && !own
            {
                how.push(How::Same(j));
                n[0] += 1;
                continue;
            }
            if !own {
                first.entry(s.sum).or_insert(me);
            }
            let (mut have, mut once): (HashMap<(u8, u32), u32>, HashSet<u64>) = Default::default();
            for (h, l) in &s.cuts {
                if once.insert(*h)
                    && let Some(b) = owner.get(h)
                {
                    *have.entry(*b).or_default() += l;
                }
            }
            let best = have.iter().max_by_key(|x| (x.1, std::cmp::Reverse(x.0))).map(|x| (*x.0, *x.1)).unwrap_or(((0, 0), 0));
            let left = s.plain as f64 * (1.0 - best.1 as f64 / s.size as f64);
            if best.1 >= 8192 && left + 300.0 < s.best as f64 * 0.93 {
                how.push(How::After(best.0.0, best.0.1));
                n[1] += 1;
            } else {
                for (h, _) in &s.cuts {
                    owner.entry(*h).or_insert(me);
                }
                how.push(How::Sorted(s.sort));
                n[2] += (s.sort != 0) as usize;
            }
        }
        table.0.push(Way { size: 0, how, bare: bare[t].clone() });
    }
    println!("{} the same as an earlier one, {} after an earlier one, {} sorted; {:.0} s", n[0], n[1], n[2], t0.elapsed().as_secs_f64());
    drop((first, owner, all));
    // laid down by the builder's own hands
    let whole = |n: &str| d.whole(n);
    let t = Tight::new(&whole, key, table.clone(), stubs.clone(), threads).unwrap();
    let (mut was, mut now) = (0, 0);
    for (name, _) in t.files() {
        let mut r = t.open(&name, d.stream(&Tight::source(&name).unwrap()).unwrap()).unwrap();
        let file = name.rsplit('/').next().unwrap();
        let n = std::io::copy(&mut r, &mut std::io::BufWriter::with_capacity(1 << 20, std::fs::File::create(out.join(file)).unwrap())).unwrap();
        if let Some(k) = TARGETS.iter().position(|x| file == format!("{}.ucas", x.0)) {
            table.0[k].size = n;
        }
        now += n;
        println!("{file}: {n} bytes, {:.0} s", t0.elapsed().as_secs_f64());
    }
    for (_, from, part) in TARGETS {
        was += if part == tight::Part::Bulk { 0 } else { d.files[&format!("{}{from}.ucas", tight::DIR)].size + d.files[&format!("{}{from}.utoc", tight::DIR)].size };
    }
    let b = table.bytes();
    assert_eq!(Table::read(&b).as_ref(), Some(&table));
    std::fs::File::create(out.join("tight.tab")).unwrap().write_all(&b).unwrap();
    println!("{was} bytes before, {now} now ({:+.1} %); the table: {} bytes; {:.0} s", 100.0 * (now as f64 / was as f64 - 1.0), b.len(), t0.elapsed().as_secs_f64());
}

/// As the console does it: by the new tables alone.
fn check(d: &engine::dump::Dump, key: &[u8; 32], out: &std::path::Path, toc: &dyn Fn(&str) -> Toc, bare: &[Vec<u32>], stubs: &engine::stubs::Table) {
    let sums = std::fs::read(out.join("sums.bin")).unwrap_or_default();
    let (mut at_sum, other, same) = (0, AtomicUsize::new(0), AtomicUsize::new(0));
    let sum = |p: &[u8]| {
        let mut h = 0xcbf2_9ce4_8422_2325u64 ^ p.len() as u64;
        let mut c = p.chunks_exact(8);
        for v in &mut c {
            h = (h ^ u64::from_le_bytes(v.try_into().unwrap())).wrapping_mul(0x9E37_79B9_7F4A_7C15);
            h ^= h >> 29;
        }
        for v in c.remainder() {
            h = (h ^ *v as u64).wrapping_mul(0x9E37_79B9_7F4A_7C15);
            h ^= h >> 29;
        }
        h
    };
    let (wrong, right, after) = (AtomicUsize::new(0), AtomicUsize::new(0), AtomicUsize::new(0));
    for (t, (name, from, part)) in TARGETS.iter().enumerate() {
        let b = std::fs::read(out.join(format!("{name}.utoc"))).unwrap();
        let u = |o: usize| u32::from_le_bytes(b[o..o + 4].try_into().unwrap()) as usize;
        let (n, blocks) = (u(24), u(28));
        assert_eq!((u(44), b[80], b.len()), (part.piece(), 1, 144 + 55 * n + 12 * blocks + 32));
        let line = |k: usize| {
            let e = 144 + 22 * n + 12 * k;
            let three = |o: usize| b[o] as usize | (b[o + 1] as usize) << 8 | (b[o + 2] as usize) << 16;
            (u(e) as u64 | (b[e + 4] as u64) << 32, three(e + 5), three(e + 8), b[e + 11])
        };
        let get = |t: usize, at: u64, n: usize| {
            let mut f = std::fs::File::open(out.join(format!("{}.ucas", TARGETS[t].0))).unwrap();
            f.seek(SeekFrom::Start(at)).unwrap();
            let mut v = vec![0; n];
            f.read_exact(&mut v).unwrap();
            v
        };
        every(&toc(from), *part, d.stream(&format!("{}{from}.ucas", tight::DIR)).unwrap(), key, (&bare[t], stubs), 10, &|k, want| {
            if let Some(v) = sums.get(at_sum + 4 + 8 * k..at_sum + 12 + 8 * k) {
                if u64::from_le_bytes(v.try_into().unwrap()) == sum(&want) { &same } else { &other }.fetch_add(1, Relaxed);
            }
            let (at, packed, whole, way) = line(k);
            let p = get(t, at, packed);
            let mut z = Packer::new();
            let got = if way == 0 {
                Some(p)
            } else if p[1] & 0x10 != 0 {
                after.fetch_add(1, Relaxed);
                let w = &p[6..18];
                let five = u64::from_le_bytes([w[1], w[2], w[3], w[4], w[5], 0, 0, 0]);
                let (q, w) = (get(w[0] as usize, five, w[6] as usize | (w[7] as usize) << 8 | (w[8] as usize) << 16), w[9] as usize | (w[10] as usize) << 8 | (w[11] as usize) << 16);
                let n = q.len();
                let base = if n == w { q } else { z.unpack(&q, w, None).unwrap() };
                z.unpack(&p, whole, Some(&base))
            } else {
                z.unpack(&p, whole, None)
            };
            if got.as_deref() == Some(&want[..]) { &right } else { &wrong }.fetch_add(1, Relaxed);
        })
        .unwrap();
        at_sum += 4 + 8 * blocks;
        println!("{name}: {} pieces right so far, {} wrong, {} of them after another; the console's own unpacker: {} the same, {} not", right.load(Relaxed), wrong.load(Relaxed), after.load(Relaxed), same.load(Relaxed), other.load(Relaxed));
    }
}
