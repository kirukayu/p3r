//! The archives a mod becomes: .utoc and .ucas for the engine's packages, .pak for everything that goes in as it is. What is large goes to a file at
//! once, in whatever order it comes and from several hands; the lists are written when all of it is there.

use std::collections::{BTreeMap, HashMap};
use std::fs::File;
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::PathBuf;
use std::sync::Mutex;

use sha1::{Digest, Sha1};

use super::Wrong;
use crate::{u32_at, u64_at, z};

/// What a file on its way to the card is made of.
#[derive(Clone, Debug, PartialEq)]
pub enum Body {
    Bytes(Vec<u8>),
    /// It lies on the disk, so large.
    File(PathBuf, u64),
}

impl Body {
    pub fn size(&self) -> u64 {
        match self {
            Body::Bytes(b) => b.len() as u64,
            Body::File(_, n) => *n,
        }
    }

    /// All of it.
    pub fn bytes(&self) -> std::io::Result<Vec<u8>> {
        match self {
            Body::Bytes(b) => Ok(b.clone()),
            Body::File(p, _) => std::fs::read(p),
        }
    }
}

impl From<Vec<u8>> for Body {
    fn from(b: Vec<u8>) -> Self {
        Body::Bytes(b)
    }
}

pub const MAGIC: &[u8; 16] = b"-==--==--==--==-";
pub const BLOCK: usize = 0x10000;
/// No card made for a console takes a larger file.
const LARGEST: u64 = u32::MAX as u64;
/// So much is kept in memory before it becomes a file.
const SMALL: usize = 32 << 20;

/// Bytes laid down one behind the other: in memory as long as they are few.
pub struct Heap {
    path: PathBuf,
    mem: Vec<u8>,
    file: Option<File>,
    at: u64,
}

impl Heap {
    pub fn new(path: PathBuf) -> Self {
        Self { path, mem: Vec::new(), file: None, at: 0 }
    }

    /// Where the next byte would lie.
    pub fn end(&self) -> u64 {
        self.at + self.mem.len() as u64
    }

    pub fn add(&mut self, d: &[u8]) -> Result<(), Wrong> {
        if self.end() + d.len() as u64 > LARGEST {
            return Err(Wrong::TooLarge);
        }
        self.mem.extend_from_slice(d);
        if self.mem.len() >= SMALL { self.flush() } else { Ok(()) }
    }

    /// Zeros up to a multiple of `n`.
    pub fn even(&mut self, n: u64) -> Result<(), Wrong> {
        let more = self.end().next_multiple_of(n) - self.end();
        self.add(&vec![0; more as usize])
    }

    fn flush(&mut self) -> Result<(), Wrong> {
        let mut go = || -> std::io::Result<()> {
            if self.file.is_none() {
                if let Some(d) = self.path.parent() {
                    std::fs::create_dir_all(d)?;
                }
                self.file = Some(File::options().read(true).write(true).create(true).truncate(true).open(&self.path)?);
            }
            self.file.as_mut().unwrap().write_all(&self.mem)
        };
        go().map_err(|_| Wrong::Full)?;
        self.at += self.mem.len() as u64;
        self.mem.clear();
        Ok(())
    }

    /// A piece of what has been laid down.
    pub fn read(&mut self, at: u64, n: u64) -> Result<Vec<u8>, Wrong> {
        if at >= self.at {
            let at = (at - self.at) as usize;
            return self.mem.get(at..at + n as usize).map(<[u8]>::to_vec).ok_or(Wrong::Full);
        }
        self.flush()?;
        let mut b = vec![0; n as usize];
        let f = self.file.as_mut().ok_or(Wrong::Full)?;
        f.seek(SeekFrom::Start(at)).and_then(|_| f.read_exact(&mut b)).and_then(|_| f.seek(SeekFrom::End(0))).map_err(|_| Wrong::Full)?;
        Ok(b)
    }

    pub fn body(mut self) -> Result<Body, Wrong> {
        if self.file.is_none() {
            return Ok(Body::Bytes(self.mem));
        }
        self.flush()?;
        let n = self.at;
        let f = self.file.take().unwrap();
        // (whoever reads it next opens it anew)
        (&f).seek(SeekFrom::Start(0)).and_then(|_| f.metadata()).ok().filter(|m| m.len() == n).ok_or(Wrong::Full)?;
        Ok(Body::File(self.path, n))
    }
}

/// The engine keeps the first word it hears about what a package needs, and that is the game's own: it would take a mod's model and never load the pictures
/// the mod has made for it. The port has it take an archive's word again where this number stands, in a field nobody reads (game.ini: "a mod's own list").
pub const MARK: u32 = 0x732;

/// The mark on every package of an archive that was made elsewhere: where it lies in the bytes of the archive's list.
pub fn marked(list: &mut [u8]) -> Option<()> {
    let count = u32_at(list.get(..12)?, 8) as usize;
    let mut o = 12;
    // names, their numbers, the packages' numbers: each with its length before it
    for size in [1, 1, 8] {
        o += 4 + size * u32_at(list.get(o..o + 4)?, 0) as usize;
    }
    let entries = list.get_mut(o + 4..o + 4 + 32 * count)?;
    entries.chunks_mut(32).for_each(|e| e[20..24].copy_from_slice(&MARK.to_le_bytes()));
    alone(list, o);
    Some(())
}

/// Takes out of an archive's list what is said to stand in for itself (`head` tells why). `o`: where the entries begin, their length first. A list that ends
/// before that has nothing of the kind.
fn alone(list: &mut [u8], mut o: usize) -> Option<()> {
    let word = |l: &[u8], o: usize| Some(u32_at(l.get(o..o + 4)?, 0) as usize);
    o += 4 + word(list, o)?;
    let languages = word(list, o)?;
    o += 4;
    for _ in 0..languages {
        // its name, of two-byte letters where the length is below nothing, and then pairs
        let n = word(list, o)? as u32 as i32;
        o += 4 + if n < 0 { 2 * n.unsigned_abs() as usize } else { n as usize };
        o += 4 + 16 * word(list, o)?;
    }
    let count = word(list, o)?;
    let pairs = list.get_mut(o + 4..o + 4 + 16 * count)?;
    let mut kept = 0;
    for k in 0..count {
        if pairs[16 * k..16 * k + 8] != pairs[16 * k + 8..16 * k + 16] {
            pairs.copy_within(16 * k..16 * k + 16, 16 * kept);
            kept += 1;
        }
    }
    list[o..o + 4].copy_from_slice(&(kept as u32).to_le_bytes());
    Some(())
}

/// What the engine wants to know of a package before it is read: its size, exports, bundles, whom it needs.
#[derive(Clone, Default)]
pub struct Head {
    size: u64,
    exports: u32,
    bundles: u32,
    pub needs: Vec<u64>,
}

impl Head {
    pub fn read(b: &[u8]) -> Result<Self, Wrong> {
        // one with the old head, or with its rest in a .uexp, has not been through the engine's last step
        if b.len() < 64 || u32_at(b, 0) == 0x9E2A_83C1 {
            return Err(Wrong::OtherEngine);
        }
        let v = |k: usize| u32_at(b, 24 + 4 * k) as usize;
        let (exports_at, bundles_at, graph_at, graph) = (v(5), v(6), v(7), v(8));
        if !(exports_at <= bundles_at && bundles_at <= graph_at && graph <= b.len() && graph_at <= b.len() - graph) || (bundles_at - exports_at) % 72 != 0 {
            return Err(Wrong::OtherEngine);
        }
        let exports = (bundles_at - exports_at) / 72;
        let bundles = ((graph_at - bundles_at) / 8).checked_sub(2 * exports).filter(|&n| n > 0 && n < 1 << 16).ok_or(Wrong::OtherEngine)?;
        let (mut needs, mut o) = (Vec::new(), graph_at + 4);
        for _ in 0..if graph >= 4 { u32_at(b, graph_at) } else { 0 } {
            if o + 12 > graph_at + graph {
                return Err(Wrong::Damaged);
            }
            needs.push(u64_at(b, o));
            o += 12 + 8 * u32_at(b, o + 8) as usize;
        }
        Ok(Self { size: b.len() as u64, exports: exports as u32, bundles: bundles as u32, needs })
    }
}

/// One thing in the archive, and where its blocks lie.
struct Laid {
    id: [u8; 12],
    path: String,
    size: u64,
    sum: [u8; 20],
    blocks: Vec<[u8; 12]>,
}

struct Store {
    heap: Heap,
    /// The same bytes once, however many names they have.
    seen: HashMap<[u8; 20], [u8; 12]>,
}

/// Loose packages on their way into one archive.
pub struct Spool {
    store: Mutex<Store>,
    laid: Mutex<Vec<Laid>>,
    packages: Mutex<BTreeMap<[u8; 8], Head>>,
}

/// A block's line in the table: where, how long packed, how long in full, the way it is packed.
fn line(at: u64, packed: usize, whole: usize, way: u8) -> [u8; 12] {
    let mut e = [0; 12];
    e[..5].copy_from_slice(&at.to_le_bytes()[..5]);
    e[5..8].copy_from_slice(&(packed as u32).to_le_bytes()[..3]);
    e[8..11].copy_from_slice(&(whole as u32).to_le_bytes()[..3]);
    e[11] = way;
    e
}

fn lock<T>(m: &Mutex<T>) -> std::sync::MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

impl Spool {
    pub fn new(path: PathBuf) -> Self {
        Self { store: Mutex::new(Store { heap: Heap::new(path), seen: HashMap::new() }), laid: Mutex::default(), packages: Mutex::default() }
    }

    pub fn package(&self, stem: &str, ext: &str, b: &[u8]) -> Result<(), Wrong> {
        let mut head = Head::read(b)?;
        if !stem.to_ascii_lowercase().starts_with("l10n/") {
            super::package::one_language(b, &mut head.needs);
        }
        let id = number_of(stem);
        // (twice the same package: the first one stays)
        if lock(&self.packages).contains_key(&id) {
            return Ok(());
        }
        self.put(chunk(id, 2), format!("{stem}.{ext}"), b, true)?;
        lock(&self.packages).insert(id, head);
        Ok(())
    }

    /// The bytes that go along with a package: 3 what is loaded when it is wanted, 4 what may be missing.
    pub fn bulk(&self, stem: &str, ext: &str, kind: u8, b: &[u8]) -> Result<(), Wrong> {
        self.put(chunk(number_of(stem), kind), format!("{stem}.{ext}"), b, true)
    }

    fn put(&self, id: [u8; 12], path: String, b: &[u8], pack: bool) -> Result<(), Wrong> {
        let mut blocks = Vec::with_capacity(b.len().div_ceil(BLOCK));
        for d in b.chunks(BLOCK) {
            let sum: [u8; 20] = Sha1::digest(d).into();
            let known = lock(&self.store).seen.get(&sum).copied();
            if let Some(e) = known.filter(|e| pack || e[11] == 0) {
                blocks.push(e);
                continue;
            }
            let p = if pack { packed(d.to_vec()) } else { Packed { whole: d.len(), way: 0, d: d.to_vec() } };
            let mut s = lock(&self.store);
            let e = line(s.heap.end(), p.d.len(), p.whole, p.way);
            s.heap.add(&p.d)?;
            s.heap.even(16)?;
            s.seen.insert(sum, e);
            drop(s);
            blocks.push(e);
        }
        lock(&self.laid).push(Laid { id, path, size: b.len() as u64, sum: Sha1::digest(b).into(), blocks });
        Ok(())
    }

    pub fn has(&self, id: &[u8; 8]) -> bool {
        lock(&self.packages).contains_key(id)
    }

    /// Whom all that is in it needs.
    pub fn needs(&self) -> Vec<u64> {
        lock(&self.packages).values().flat_map(|h| h.needs.clone()).collect()
    }

    /// The two files; none if there is nothing in it.
    pub fn files(self) -> Result<Option<(Vec<u8>, Body)>, Wrong> {
        {
            let mut laid = lock(&self.laid);
            let packages = lock(&self.packages);
            // bytes whose package does not come along belong to nothing
            laid.retain(|c| c.id[11] == 2 || packages.contains_key(&c.id[..8]));
            laid.sort_by(|a, b| (a.id, a.sum).cmp(&(b.id, b.sum)));
            laid.dedup_by_key(|c| c.id);
            if laid.is_empty() {
                return Ok(None);
            }
        }
        // two archives of one number would be one to the engine: two mods that change the same things must not have it
        let own = city64(&lock(&self.laid).iter().flat_map(|c| c.sum).collect::<Vec<u8>>()) | 1;
        let head = head(&lock(&self.packages), own);
        // (the port itself looks into this one, so it lies there as it is)
        self.put(chunk(own.to_le_bytes(), 10), String::new(), &head, false)?;
        let laid = self.laid.into_inner().unwrap_or_else(|e| e.into_inner());
        let names = directory(&laid);
        let ids: Vec<u8> = laid.iter().flat_map(|c| c.id).collect();
        let (mut table, mut places, mut metas, mut at) = (Vec::new(), Vec::<u8>::new(), Vec::<u8>::new(), 0u64);
        for c in &laid {
            // both numbers the other way round
            places.extend(&at.to_be_bytes()[3..]);
            places.extend(&c.size.to_be_bytes()[3..]);
            c.blocks.iter().for_each(|b| table.extend(b));
            at += c.size.next_multiple_of(BLOCK as u64);
            metas.extend(c.sum);
            metas.extend([0; 13]);
        }
        let mut toc = MAGIC.to_vec();
        toc.extend([3, 0, 0, 0]);
        for v in [144, laid.len(), table.len() / 12, 12, 1, 32, BLOCK, names.len(), 1] {
            toc.extend((v as u32).to_le_bytes());
        }
        toc.extend(own.to_le_bytes());
        toc.extend([0; 16]);
        toc.extend([9, 0, 0, 0, 0, 0, 0, 0]); // it has a list of names, and some of it is packed
        toc.extend(u64::MAX.to_le_bytes()); // one part, however large
        toc.resize(144, 0);
        for part in [ids, places, table, ZLIB.to_vec(), names, metas] {
            toc.extend(part);
        }
        let store = self.store.into_inner().unwrap_or_else(|e| e.into_inner());
        Ok(Some((toc, store.heap.body()?)))
    }
}

/// The engine's list of what is in the archive.
fn head(packages: &BTreeMap<[u8; 8], Head>, own: u64) -> Vec<u8> {
    let n = packages.len();
    let (mut entries, mut needs) = (Vec::new(), Vec::<u64>::new());
    for (k, h) in packages.values().enumerate() {
        entries.extend(h.size.to_le_bytes());
        entries.extend([h.exports, h.bundles, 0, MARK, h.needs.len() as u32].iter().flat_map(|v| v.to_le_bytes()));
        // from this very number to the first of them
        let far = if h.needs.is_empty() { 0 } else { 32 * n + 8 * needs.len() - (32 * k + 24) };
        entries.extend((far as u32).to_le_bytes());
        needs.extend(&h.needs);
    }
    entries.extend(needs.iter().flat_map(|v| v.to_le_bytes()));
    let mut h = own.to_le_bytes().to_vec();
    h.extend([n as u32, 0, 8].iter().flat_map(|v| v.to_le_bytes()));
    h.extend(0xC164_0000u64.to_le_bytes()); // how names would be numbered, if there were any
    h.extend((n as u32).to_le_bytes());
    h.extend(packages.keys().flatten());
    h.extend((entries.len() as u32).to_le_bytes());
    h.extend(entries);
    // nothing in another language, and nothing that stands in for something: one that stands in for itself, as many tools write it, is a stranger under
    // a borrowed name to the engine once somebody has asked for it by its name, and nobody who needs it afterwards gets it
    h.extend([0; 8]);
    h.resize(h.len().next_multiple_of(16), 0);
    h
}

/// Folders and files as the engine lists them: each names the next beside it and the first inside it.
fn directory(all: &[Laid]) -> Vec<u8> {
    const NONE: u32 = u32::MAX;
    let mut words: Vec<String> = Vec::new();
    let mut known: HashMap<String, u32> = HashMap::new();
    let mut word = |s: &str| *known.entry(s.to_string()).or_insert_with(|| (words.push(s.to_string()), words.len() as u32 - 1).1);
    // name, first folder inside, next beside, first file inside
    let mut dirs = vec![[NONE; 4]];
    let mut files: Vec<[u32; 3]> = Vec::new();
    let mut places: HashMap<String, usize> = HashMap::from([(String::new(), 0)]);
    for (i, c) in all.iter().enumerate().filter(|c| !c.1.path.is_empty()) {
        let path = format!("xrd777/Content/{}", c.path);
        let (folder, name) = path.rsplit_once('/').unwrap_or(("", &path));
        let (mut at, mut so_far) = (0, String::new());
        for part in folder.split('/') {
            so_far = format!("{so_far}{part}/");
            at = *places.entry(so_far.to_lowercase()).or_insert_with(|| {
                let first = dirs[at][1];
                dirs.push([word(part), NONE, first, NONE]);
                dirs[at][1] = dirs.len() as u32 - 1;
                dirs.len() - 1
            });
        }
        files.push([word(name), dirs[at][3], i as u32]);
        dirs[at][3] = files.len() as u32 - 1;
    }
    let mut d = Vec::new();
    let string = |d: &mut Vec<u8>, s: &str| {
        if s.is_ascii() {
            d.extend((s.len() as u32 + 1).to_le_bytes());
            d.extend(s.as_bytes());
            d.push(0);
        } else {
            let w: Vec<u16> = s.encode_utf16().chain([0]).collect();
            d.extend((-(w.len() as i32)).to_le_bytes());
            d.extend(w.iter().flat_map(|c| c.to_le_bytes()));
        }
    };
    string(&mut d, "../../../");
    d.extend((dirs.len() as u32).to_le_bytes());
    d.extend(dirs.iter().flatten().flat_map(|v| v.to_le_bytes()));
    d.extend((files.len() as u32).to_le_bytes());
    d.extend(files.iter().flatten().flat_map(|v| v.to_le_bytes()));
    d.extend((words.len() as u32).to_le_bytes());
    for w in &words {
        string(&mut d, w);
    }
    d
}

/// A .pak on its way: files as they are, each once.
pub struct Pak {
    heap: Heap,
    /// Name, place, size.
    files: Vec<(String, u64, u64)>,
    seen: HashMap<[u8; 20], u64>,
}

impl Pak {
    pub fn new(path: PathBuf) -> Self {
        Self { heap: Heap::new(path), files: Vec::new(), seen: HashMap::new() }
    }

    pub fn is_empty(&self) -> bool {
        self.files.is_empty()
    }

    pub fn add(&mut self, names: Vec<String>, b: &[u8]) -> Result<(), Wrong> {
        let sum: [u8; 20] = Sha1::digest(b).into();
        let at = match self.seen.get(&sum) {
            Some(at) => *at,
            None => {
                let at = self.heap.end();
                self.heap.add(&crate::config::before(b.len() as u64, &sum))?;
                self.heap.add(b)?;
                self.seen.insert(sum, at);
                at
            }
        };
        self.files.extend(names.into_iter().map(|n| (n, at, b.len() as u64)));
        Ok(())
    }

    pub fn body(mut self) -> Result<Body, Wrong> {
        // (whatever order they came in, the same mod gives the same list)
        self.files.sort();
        self.files.dedup_by(|a, b| a.0.eq_ignore_ascii_case(&b.0));
        let end = crate::config::behind(&self.files, self.heap.end());
        self.heap.add(&end)?;
        self.heap.body()
    }
}

/// An archive made elsewhere: blocks packed with Oodle are laid down anew, others stay as they are, and its list gets the mark. One that is locked goes as it
/// is, where the engine can undo it: with a mod for everybody that is the game's own lock.
pub fn repack(toc: Vec<u8>, cas: Vec<u8>) -> Result<(Vec<u8>, Vec<u8>), Wrong> {
    if toc.len() < 144 || &toc[..16] != MAGIC || !matches!(toc[16], 2 | 3) {
        return Err(Wrong::OtherEngine);
    }
    let n = |k: usize| u32_at(&toc, 20 + 4 * k) as usize;
    let (head, entries, blocks, methods, long, size) = (n(0), n(1), n(2), n(4), n(5), n(6));
    let (at, names) = (head + 22 * entries, head + 22 * entries + 12 * blocks);
    if names + methods * long > toc.len() || size == 0 {
        return Err(Wrong::Damaged);
    }
    let ways: Vec<String> = (0..methods).map(|i| String::from_utf8_lossy(&toc[names + long * i..names + long * (i + 1)]).trim_end_matches('\0').to_lowercase()).collect();
    let usual = ways.iter().all(|w| w == "zlib" || w == "none" || w.is_empty());
    if toc[80] & 2 != 0 {
        return if usual && toc[64..80].iter().all(|b| *b == 0) { Ok((toc, cas)) } else { Err(Wrong::Locked) };
    }
    let plain = |i: usize| -> Result<Vec<u8>, Wrong> {
        let b = &toc[at + 12 * i..at + 12 * i + 12];
        let from = u64::from_le_bytes([b[0], b[1], b[2], b[3], b[4], 0, 0, 0]) as usize;
        let (packed, whole) = (u32::from_le_bytes([b[5], b[6], b[7], 0]) as usize, u32::from_le_bytes([b[8], b[9], b[10], 0]) as usize);
        let d = cas.get(from..from + packed).ok_or(Wrong::Damaged)?;
        match if b[11] == 0 { "none" } else { ways.get(b[11] as usize - 1).ok_or(Wrong::Damaged)? } {
            "none" | "" => Ok(d[..whole.min(packed)].to_vec()),
            "zlib" => z::unpack(d, whole).ok_or(Wrong::Damaged),
            "oodle" => {
                let mut o = vec![0; whole];
                let n = oozextract::Extractor::new().read_from_slice(d, &mut o).map_err(|_| Wrong::Damaged)?;
                if n != whole {
                    return Err(Wrong::Damaged);
                }
                Ok(o)
            }
            _ => Err(Wrong::OtherEngine),
        }
    };
    // the list, with the mark: it has blocks of its own
    let five = |at: usize| u64::from_be_bytes([0, 0, 0, toc[at], toc[at + 1], toc[at + 2], toc[at + 3], toc[at + 4]]) as usize;
    let mut list = (0, Vec::new());
    if let Some(k) = (0..entries).find(|&k| toc[head + 12 * k + 11] == 10) {
        let (from, length) = (five(head + 12 * entries + 10 * k), five(head + 12 * entries + 10 * k + 5));
        if from % size != 0 || (from + length).div_ceil(size) > blocks {
            return Err(Wrong::Damaged);
        }
        let mut d = Vec::with_capacity(length);
        for i in from / size..(from + length).div_ceil(size) {
            d.extend(plain(i)?);
        }
        marked(&mut d).ok_or(Wrong::Damaged)?;
        list = (from / size, d);
    }
    let new_list = |i: usize| i.checked_sub(list.0).and_then(|k| list.1.chunks(size).nth(k));
    if usual {
        let (mut toc, mut cas) = (toc.clone(), cas.clone());
        cas.resize(cas.len().next_multiple_of(16), 0);
        for i in (0..blocks).filter(|&i| new_list(i).is_some()) {
            let mut entry = Vec::new();
            block(&mut entry, &mut cas, new_list(i).unwrap());
            toc[at + 12 * i..at + 12 * i + 12].copy_from_slice(&entry);
        }
        return Ok((toc, cas));
    }
    // unpacked and packed again by all hands, and laid down in their order
    let made: Vec<Mutex<Option<Packed>>> = (0..blocks).map(|_| Mutex::new(None)).collect();
    super::tree::hands(64, blocks, &|i| {
        *lock(&made[i]) = Some(match new_list(i) {
            Some(d) => Packed { whole: d.len(), way: 0, d: d.to_vec() },
            None => packed(plain(i)?),
        });
        Ok(())
    })?;
    let (mut table, mut out) = (Vec::new(), Vec::new());
    for m in made {
        let p = m.into_inner().ok().flatten().ok_or(Wrong::Damaged)?;
        table.extend(line(out.len() as u64, p.d.len(), p.whole, p.way));
        out.extend(p.d);
        out.resize(out.len().next_multiple_of(16), 0);
    }
    // the same table, with the one way of packing the engine has here
    let mut new = toc[..at].to_vec();
    new[36..44].copy_from_slice(&[1, 0, 0, 0, 32, 0, 0, 0]);
    new[80] |= 1;
    new.extend(table);
    new.extend(ZLIB);
    new.extend(&toc[names + methods * long..]);
    Ok((new, out))
}

/// What the way of packing is called in the table of an archive.
const ZLIB: [u8; 32] = {
    let mut n = [0; 32];
    (n[0], n[1], n[2], n[3]) = (b'Z', b'l', b'i', b'b');
    n
};

/// A block as it lies in an archive: packed only where it is worth the work of undoing it.
struct Packed {
    whole: usize,
    way: u8,
    d: Vec<u8>,
}

fn packed(d: Vec<u8>) -> Packed {
    let small = z::pack_fast(&d);
    if small.len() + d.len() / 8 < d.len() { Packed { whole: d.len(), way: 1, d: small } } else { Packed { whole: d.len(), way: 0, d } }
}

/// One block behind the others, as it is.
pub fn block(table: &mut Vec<u8>, out: &mut Vec<u8>, d: &[u8]) {
    table.extend(line(out.len() as u64, d.len(), d.len(), 0));
    out.extend(d);
    out.resize(out.len().next_multiple_of(16), 0);
}

/// A .pak the console's engine mounts: version 8 to 11, its index neither locked nor packed otherwise than the game can undo (runtime/src/runtime/mods.c asks the same).
pub fn sound(b: &[u8]) -> Result<(), Wrong> {
    const END: usize = 16 + 1 + 4 + 4 + 8 + 8 + 20;
    let at = [END + 160, END + 161].into_iter().filter_map(|n| b.len().checked_sub(n)).find(|&at| u32_at(b, at + 17) == 0x5A6F_12E1).ok_or(Wrong::OtherEngine)?;
    if !(8..=11).contains(&u32_at(b, at + 21)) {
        return Err(Wrong::OtherEngine);
    }
    if b[at + 16] != 0 {
        return Err(Wrong::Locked);
    }
    let ways = &b[b.len() - 160..];
    if ways.chunks(32).any(|w| w[0] != 0 && !w.starts_with(b"Zlib") && !w.starts_with(b"None")) {
        return Err(Wrong::OtherEngine);
    }
    Ok(())
}

pub fn chunk(id: [u8; 8], kind: u8) -> [u8; 12] {
    let mut c = [0; 12];
    c[..8].copy_from_slice(&id);
    c[11] = kind;
    c
}

/// The number the engine gives a package: out of its path, in small letters.
pub fn number_of(stem: &str) -> [u8; 8] {
    city64(&wide(&format!("/game/{}", stem.to_lowercase()))).to_le_bytes()
}

pub fn wide(s: &str) -> Vec<u8> {
    s.encode_utf16().flat_map(u16::to_le_bytes).collect()
}

/// The number other packages know a thing by, out of its whole path.
pub fn known(path: &str) -> u64 {
    city64(&wide(&path.to_lowercase())) & !(3 << 62) | 2 << 62
}

/// The number a class of the engine goes by: "/Script/Engine/Material".
pub fn class(path: &str) -> u64 {
    city64(&wide(&path.to_lowercase())) & !(3 << 62) | 1 << 62
}

/// CityHash64 (Geoff Pike and Jyrki Alakuijala, Google, MIT).
pub fn city64(s: &[u8]) -> u64 {
    const K0: u64 = 0xC3A5_C85C_97CB_3127;
    const K1: u64 = 0xB492_B66F_BE98_F273;
    const K2: u64 = 0x9AE1_6A3B_2F90_404F;
    let f = |i: usize| u64_at(s, i);
    let f32_ = |i: usize| u32_at(s, i) as u64;
    let shift = |v: u64| v ^ (v >> 47);
    let h16 = |u: u64, v: u64, mul: u64| {
        let a = shift((u ^ v).wrapping_mul(mul));
        shift((v ^ a).wrapping_mul(mul)).wrapping_mul(mul)
    };
    const M: u64 = 0x9DDF_EA08_EB38_2D69;
    let n = s.len();
    let mul = K2.wrapping_add(2 * n as u64);
    match n {
        0 => K2,
        1..=3 => {
            let y = s[0] as u32 + ((s[n >> 1] as u32) << 8);
            let z = n as u32 + ((s[n - 1] as u32) << 2);
            shift((y as u64).wrapping_mul(K2) ^ (z as u64).wrapping_mul(K0)).wrapping_mul(K2)
        }
        4..=7 => h16((n as u64).wrapping_add(f32_(0) << 3), f32_(n - 4), mul),
        8..=16 => {
            let (a, b) = (f(0).wrapping_add(K2), f(n - 8));
            let c = b.rotate_right(37).wrapping_mul(mul).wrapping_add(a);
            let d = a.rotate_right(25).wrapping_add(b).wrapping_mul(mul);
            h16(c, d, mul)
        }
        17..=32 => {
            let (a, b, c, d) = (f(0).wrapping_mul(K1), f(8), f(n - 8).wrapping_mul(mul), f(n - 16).wrapping_mul(K2));
            h16(a.wrapping_add(b).rotate_right(43).wrapping_add(c.rotate_right(30)).wrapping_add(d), a.wrapping_add(b.wrapping_add(K2).rotate_right(18)).wrapping_add(c), mul)
        }
        33..=64 => {
            let (a, b, c, d) = (f(0).wrapping_mul(K2), f(8), f(n - 24), f(n - 32));
            let (e, g9, g, h) = (f(16).wrapping_mul(K2), f(24).wrapping_mul(9), f(n - 8), f(n - 16).wrapping_mul(mul));
            let u = a.wrapping_add(g).rotate_right(43).wrapping_add(b.rotate_right(30).wrapping_add(c).wrapping_mul(9));
            let v = (a.wrapping_add(g) ^ d).wrapping_add(g9).wrapping_add(1);
            let w = u.wrapping_add(v).wrapping_mul(mul).swap_bytes().wrapping_add(h);
            let x = e.wrapping_add(g9).rotate_right(42).wrapping_add(c);
            let y = v.wrapping_add(w).wrapping_mul(mul).swap_bytes().wrapping_add(g).wrapping_mul(mul);
            let z = e.wrapping_add(g9).wrapping_add(c);
            let a = x.wrapping_add(z).wrapping_mul(mul).wrapping_add(y).swap_bytes().wrapping_add(b);
            shift(z.wrapping_add(a).wrapping_mul(mul).wrapping_add(d).wrapping_add(h)).wrapping_mul(mul).wrapping_add(x)
        }
        _ => {
            let weak = |i: usize, a: u64, b: u64| {
                let (w, x, y, z) = (f(i), f(i + 8), f(i + 16), f(i + 24));
                let a = a.wrapping_add(w);
                let b = b.wrapping_add(a).wrapping_add(z).rotate_right(21);
                let c = a;
                let a = a.wrapping_add(x).wrapping_add(y);
                (a.wrapping_add(z), b.wrapping_add(a.rotate_right(44)).wrapping_add(c))
            };
            let mut x = f(n - 40);
            let mut y = f(n - 16).wrapping_add(f(n - 56));
            let mut z = h16(f(n - 48).wrapping_add(n as u64), f(n - 24), M);
            let mut v = weak(n - 64, n as u64, z);
            let mut w = weak(n - 32, y.wrapping_add(K1), x);
            x = x.wrapping_mul(K1).wrapping_add(f(0));
            for i in (0..(n - 1) & !63).step_by(64) {
                x = x.wrapping_add(y).wrapping_add(v.0).wrapping_add(f(i + 8)).rotate_right(37).wrapping_mul(K1);
                y = y.wrapping_add(v.1).wrapping_add(f(i + 48)).rotate_right(42).wrapping_mul(K1);
                x ^= w.1;
                y = y.wrapping_add(v.0).wrapping_add(f(i + 40));
                z = z.wrapping_add(w.0).rotate_right(33).wrapping_mul(K1);
                v = weak(i, v.1.wrapping_mul(K1), x.wrapping_add(w.0));
                w = weak(i + 32, z.wrapping_add(w.1), y.wrapping_add(f(i + 16)));
                std::mem::swap(&mut z, &mut x);
            }
            h16(h16(v.0, w.0, M).wrapping_add(shift(y).wrapping_mul(K1)).wrapping_add(z), h16(v.1, w.1, M).wrapping_add(x), M)
        }
    }
}
