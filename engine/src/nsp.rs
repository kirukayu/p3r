//! The title as the console installs it: contents (NCA), each locked and named by its checksum, in one file (NSP).
//! The game's own files go straight from the dump into their place in it: 23 GB are read once, written once and read back once.
//! The layout is what hacBrewPack (The-4n, GPL-2.0) writes and switchbrew.org describes.

use std::collections::HashMap;
use std::fs::File;
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::Path;
use std::sync::Mutex;

use aes::Aes128;
use aes::cipher::{Array, BlockCipherEncrypt, KeyInit};
use sha2::{Digest, Sha256};

use crate::keys::Keys;
use crate::{Fail, Kind, Res, rsa, u32_at};

const BLOCK: usize = 0x4000;
/// The first keys of the first consoles: every console has them.
const SDK: u32 = 0x000C_1100;

/// The game's own content stands this far behind the title.
pub const DATA: u64 = 0x1001;

/// Where the bytes of a file come from.
pub enum Source<'a> {
    Bytes(Vec<u8>),
    /// Opened when its turn comes.
    Stream(u64, Box<dyn Fn() -> Res<Box<dyn Read + Send>> + 'a>),
}

impl Source<'_> {
    pub fn size(&self) -> u64 {
        match self {
            Source::Bytes(b) => b.len() as u64,
            Source::Stream(n, _) => *n,
        }
    }

    fn open(&self) -> Res<Box<dyn Read + Send + '_>> {
        Ok(match self {
            Source::Bytes(b) => Box::new(&b[..]),
            Source::Stream(_, f) => f()?,
        })
    }
}

pub type Tree<'a> = Vec<(String, Source<'a>)>;

/// What the work tells about itself, and how it is stopped: bytes done so far; false ends it.
pub type Tell<'a> = &'a mut dyn FnMut(u64) -> bool;

struct Ctr {
    key: Aes128,
    /// The section's own half of the counter.
    high: [u8; 8],
}

impl Ctr {
    /// Locks (or opens) bytes that lie at `at` in their content; `at` is a multiple of 16.
    fn run(&self, at: u64, b: &mut [u8]) {
        let mut n = at >> 4;
        for part in b.chunks_mut(16 * 256) {
            let mut pad = [Array([0u8; 16]); 256];
            let k = part.len().div_ceil(16);
            for p in &mut pad[..k] {
                p[..8].copy_from_slice(&self.high);
                p[8..].copy_from_slice(&n.to_be_bytes());
                n += 1;
            }
            self.key.encrypt_blocks(&mut pad[..k]);
            for (c, p) in part.chunks_mut(16).zip(&pad) {
                for (x, y) in c.iter_mut().zip(p.iter()) {
                    *x ^= y;
                }
            }
        }
    }
}

/// What locks the headers of the contents. The same dump gives the same contents everywhere, so their locked headers are the same everywhere, too:
/// they come with the port (seals.txt), and nobody needs keys. Only something of the player's own, an icon, takes the player's keys.
pub struct Locks {
    /// By the checksum of the header as it is before it is signed and locked.
    ready: HashMap<[u8; 32], Vec<u8>>,
    pub keys: Option<Keys>,
    /// Those that were locked here, with the keys: of which title, and as above.
    made: Mutex<Vec<(u64, [u8; 32], Vec<u8>)>>,
}

impl Locks {
    /// `<title> <checksum> <the locked header>` to a line.
    pub fn new(seals: &str, keys: Option<Keys>) -> Self {
        let bytes = |s: &str| (0..s.len() / 2).map(|i| u8::from_str_radix(s.get(2 * i..2 * i + 2)?, 16).ok()).collect::<Option<Vec<u8>>>();
        let line = |l: &str| {
            let mut w = l.split_whitespace().skip(1);
            Some((bytes(w.next()?)?.try_into().ok()?, bytes(w.next()?).filter(|h| h.len() == 0xC00)?))
        };
        Self { ready: seals.lines().filter_map(line).collect(), keys, made: Mutex::default() }
    }

    /// Whether the keys are the ones the ready headers were locked with: the key area and the last 0x200 bytes are the same in all of them.
    pub fn fit(&self) -> bool {
        let (Some(k), Some(ready)) = (&self.keys, self.ready.values().next()) else { return true };
        let mut b = vec![0u8; 0xC00];
        b[0x300..0x340].copy_from_slice(&key_area(k));
        lock_header(k, &mut b);
        b[0x300..0x340] == ready[0x300..0x340] && b[0xA00..] == ready[0xA00..]
    }

    /// Whether a content of this title was locked here, with the keys.
    pub fn anew(&self, title: u64) -> bool {
        self.made.lock().unwrap().iter().any(|m| m.0 == title)
    }

    /// The lines `new` reads. Those of titles that were not made this time stay as they are in `old`.
    pub fn text(&self, old: &str) -> String {
        let mut l: Vec<String> = self.made.lock().unwrap().iter().map(|(t, id, h)| format!("{t:016x} {} {}\n", hex(id), hex(h))).collect();
        let new: Vec<String> = l.iter().map(|l| l[..16].to_string()).collect();
        // (the game's own content does not change with the port, and each choice of a smaller game has one of its own)
        let game = format!("{:016x}", crate::build::TITLE + DATA);
        l.extend(old.lines().filter(|o| o.len() > 0x1800 && o.get(..16).is_some_and(|t| t == game || !new.iter().any(|n| n == t))).map(|o| format!("{o}\n")));
        l.sort();
        l.dedup();
        l.concat()
    }
}

fn key_area(keys: &Keys) -> [u8; 0x40] {
    let area = Aes128::new(&Array(keys.area));
    let mut x = Array(BODY);
    area.encrypt_block(&mut x);
    std::array::from_fn(|i| x[i % 16])
}

/// The header is locked with AES-XTS over 0x200 bytes at a time, the number of each written the other way round than usual.
fn lock_header(keys: &Keys, b: &mut [u8]) {
    let half = |k: &[u8]| Aes128::new(&Array(<[u8; 16]>::try_from(k).unwrap()));
    let (data, tweak) = (half(&keys.header[..16]), half(&keys.header[16..]));
    for (n, sector) in b.chunks_exact_mut(0x200).enumerate() {
        let mut t = Array((n as u128).to_be_bytes());
        tweak.encrypt_block(&mut t);
        for c in sector.chunks_exact_mut(16) {
            let mut x = Array(<[u8; 16]>::try_from(&c[..]).unwrap());
            x.iter_mut().zip(t.iter()).for_each(|(a, b)| *a ^= b);
            data.encrypt_block(&mut x);
            x.iter_mut().zip(t.iter()).for_each(|(a, b)| *a ^= b);
            c.copy_from_slice(&x);
            let v = u128::from_le_bytes(t.0);
            t.0 = (v << 1 ^ if v >> 127 == 1 { 0x87 } else { 0 }).to_le_bytes();
        }
    }
}

// --- the file system of a content ---

struct Layout {
    /// The tables in front of the files and behind them.
    head: Vec<u8>,
    tables: Vec<u8>,
    /// Where each file's bytes begin.
    places: Vec<u64>,
    tables_at: u64,
    size: u64,
}

fn buckets(n: usize) -> usize {
    if n < 3 {
        return 3;
    }
    if n < 19 {
        return n | 1;
    }
    (n..).find(|c| [2, 3, 5, 7, 11, 13, 17].iter().all(|p| c % p != 0)).unwrap()
}

fn name_hash(parent: u32, name: &str) -> u32 {
    name.bytes().fold(parent ^ 123_456_789, |h, b| h.rotate_right(5) ^ b as u32)
}

/// A RomFS: folders and files as two tables with hash chains, the bytes 16-aligned from 0x200 on.
fn layout(files: &[(String, u64)]) -> Layout {
    const NONE: u32 = u32::MAX;
    #[derive(Default)]
    struct Dir {
        name: String,
        parent: usize,
        dirs: Vec<usize>,
        files: Vec<usize>,
    }
    let mut dirs = vec![Dir::default()];
    let mut parents = vec![0; files.len()];
    for (i, (path, _)) in files.iter().enumerate() {
        let (mut at, mut rest) = (0, path.as_str());
        while let Some((d, r)) = rest.split_once('/') {
            at = match dirs[at].dirs.iter().copied().find(|&k| dirs[k].name == d) {
                Some(k) => k,
                None => {
                    dirs.push(Dir { name: d.into(), parent: at, ..Default::default() });
                    let k = dirs.len() - 1;
                    dirs[at].dirs.push(k);
                    k
                }
            };
            rest = r;
        }
        dirs[at].files.push(i);
        parents[i] = at;
    }
    let leaf = |i: usize| files[i].0.rsplit('/').next().unwrap();
    let mut order: Vec<Vec<usize>> = dirs.iter().map(|d| d.dirs.clone()).collect();
    for o in &mut order {
        o.sort_by(|a, b| dirs[*a].name.cmp(&dirs[*b].name));
    }
    let mut lists: Vec<Vec<usize>> = dirs.iter().map(|d| d.files.clone()).collect();
    for l in &mut lists {
        l.sort_by(|a, b| leaf(*a).cmp(leaf(*b)));
    }
    // places of the entries in their tables
    let (mut dir_at, mut file_at, mut n) = (vec![0u32; dirs.len()], vec![0u32; files.len()], 0u32);
    for (i, d) in dirs.iter().enumerate() {
        dir_at[i] = n;
        n += 0x18 + d.name.len().next_multiple_of(4) as u32;
    }
    let dir_size = n;
    n = 0;
    for i in 0..files.len() {
        file_at[i] = n;
        n += 0x20 + leaf(i).len().next_multiple_of(4) as u32;
    }
    let file_size = n;
    let mut places = Vec::with_capacity(files.len());
    let mut at = 0u64;
    for f in files {
        at = at.next_multiple_of(16);
        places.push(at);
        at += f.1;
    }
    let beside = |list: &[usize], i: usize, table: &[u32]| list.iter().position(|&k| k == i).and_then(|p| list.get(p + 1)).map_or(NONE, |&k| table[k]);
    let (dir_n, file_n) = (buckets(dirs.len()), buckets(files.len()));
    let (mut dir_hash, mut file_hash) = (vec![NONE; dir_n], vec![NONE; file_n]);
    let (mut dir_table, mut file_table) = (Vec::with_capacity(dir_size as usize), Vec::with_capacity(file_size as usize));
    let name = |t: &mut Vec<u8>, s: &str| {
        t.extend((s.len() as u32).to_le_bytes());
        t.extend(s.as_bytes());
        t.resize(t.len().next_multiple_of(4), 0);
    };
    for (i, d) in dirs.iter().enumerate() {
        let h = name_hash(dir_at[d.parent], &d.name) as usize % dir_n;
        let next = std::mem::replace(&mut dir_hash[h], dir_at[i]);
        let sib = if i == 0 { NONE } else { beside(&order[d.parent], i, &dir_at) };
        for v in [dir_at[d.parent], sib, order[i].first().map_or(NONE, |&k| dir_at[k]), lists[i].first().map_or(NONE, |&k| file_at[k]), next] {
            dir_table.extend(v.to_le_bytes());
        }
        name(&mut dir_table, &d.name);
    }
    for i in 0..files.len() {
        let p = parents[i];
        let h = name_hash(dir_at[p], leaf(i)) as usize % file_n;
        let next = std::mem::replace(&mut file_hash[h], file_at[i]);
        file_table.extend(dir_at[p].to_le_bytes());
        file_table.extend(beside(&lists[p], i, &file_at).to_le_bytes());
        file_table.extend(places[i].to_le_bytes());
        file_table.extend(files[i].1.to_le_bytes());
        file_table.extend(next.to_le_bytes());
        name(&mut file_table, leaf(i));
    }
    let tables_at = (0x200 + at).next_multiple_of(4);
    let (mut tables, mut head) = (Vec::new(), 0x50u64.to_le_bytes().to_vec());
    let words = |v: &[u32]| v.iter().flat_map(|x| x.to_le_bytes()).collect::<Vec<u8>>();
    for t in [words(&dir_hash), dir_table, words(&file_hash), file_table] {
        head.extend((tables_at + tables.len() as u64).to_le_bytes());
        head.extend((t.len() as u64).to_le_bytes());
        tables.extend(t);
    }
    head.extend(0x200u64.to_le_bytes());
    head.resize(0x200, 0);
    let size = tables_at + tables.len() as u64;
    Layout { head, tables, places, tables_at, size }
}

/// A flat list of files (PFS0).
fn list(files: &[(String, Vec<u8>)]) -> Vec<u8> {
    let mut names = Vec::new();
    let mut b = b"PFS0".to_vec();
    let size: usize = files.iter().map(|f| f.0.len() + 1).sum();
    let room = (0x10 + 0x18 * files.len() + size).next_multiple_of(0x20) - 0x10 - 0x18 * files.len();
    b.extend((files.len() as u32).to_le_bytes());
    b.extend((room as u64).to_le_bytes());
    let mut at = 0u64;
    for (n, d) in files {
        b.extend(at.to_le_bytes());
        b.extend((d.len() as u64).to_le_bytes());
        b.extend((names.len() as u64).to_le_bytes());
        names.extend(n.as_bytes());
        names.push(0);
        at += d.len() as u64;
    }
    names.resize(room, 0);
    b.extend(names);
    for (_, d) in files {
        b.extend(d);
    }
    b
}

fn sums(b: &[u8], block: usize) -> Vec<u8> {
    b.chunks(block).flat_map(|c| Sha256::digest(c).to_vec()).collect()
}

/// Checksums of whole blocks, a short last one filled up with zeros.
fn level(b: &[u8]) -> Vec<u8> {
    let mut out: Vec<u8> = Vec::with_capacity(b.len() / BLOCK * 32 + 64);
    for c in b.chunks(BLOCK) {
        let mut h = Sha256::new_with_prefix(c);
        if c.len() < BLOCK {
            h.update(vec![0; BLOCK - c.len()]);
        }
        out.extend(h.finalize());
    }
    out.resize(out.len().next_multiple_of(BLOCK), 0);
    out
}

#[derive(Clone, Copy, PartialEq, Debug)]
enum Content {
    Program = 0,
    Meta = 1,
    Control = 2,
    PublicData = 5,
}

struct Section {
    start: u64,
    end: u64,
    header: [u8; 0x200],
}

fn ctr(section: usize) -> Ctr {
    // the key of the contents is no secret: it stands in every header, locked with a key every console has
    Ctr { key: Aes128::new(&Array(BODY)), high: (section as u64 + 1).to_be_bytes() }
}

const BODY: [u8; 16] = [4; 16];

fn section(kind: [u8; 3], n: usize) -> [u8; 0x200] {
    let mut h = [0u8; 0x200];
    h[0] = 2;
    h[2..5].copy_from_slice(&kind);
    let mut high = ctr(n).high;
    high.reverse();
    h[0x140..0x148].copy_from_slice(&high);
    h
}

/// The finished 0xC00 bytes in front of a content.
fn header(locks: &Locks, kind: Content, title: u64, size: u64, sections: &[Section]) -> Res<Vec<u8>> {
    let mut b = vec![0u8; 0xC00];
    let mut put = |at: usize, v: &[u8]| b[at..at + v.len()].copy_from_slice(v);
    put(0x200, b"NCA3");
    put(0x205, &[kind as u8]);
    put(0x208, &size.to_le_bytes());
    put(0x210, &title.to_le_bytes());
    put(0x21C, &SDK.to_le_bytes());
    for (k, s) in sections.iter().enumerate() {
        put(0x240 + 0x10 * k, &((s.start / 0x200) as u32).to_le_bytes());
        put(0x244 + 0x10 * k, &((s.end / 0x200) as u32).to_le_bytes());
        put(0x248 + 0x10 * k, &[1]);
        put(0x280 + 0x20 * k, &Sha256::digest(s.header));
        put(0x400 + 0x200 * k, &s.header);
    }
    let id: [u8; 32] = Sha256::digest(&b).into();
    if let Some(ready) = locks.ready.get(&id) {
        return Ok(ready.clone());
    }
    let Some(keys) = &locks.keys else { return Err(Fail::new(Kind::Unlike, format!("{kind:?} {title:016x} of {size} bytes, header {}", hex(&id[..8])))) };
    let mut put = |at: usize, v: &[u8]| b[at..at + v.len()].copy_from_slice(v);
    put(0x300, &key_area(keys));
    if kind == Content::Program {
        let s = rsa::sign(&b[0x200..0x400]);
        b[0x100..0x200].copy_from_slice(&s);
    }
    lock_header(keys, &mut b);
    locks.made.lock().unwrap().push((title, id, b.clone()));
    Ok(b)
}

/// A content that fits in memory.
fn small(locks: &Locks, kind: Content, title: u64, lists: Option<&[(String, Vec<u8>)]>, tree: Option<&[(String, Vec<u8>)]>) -> Res<Vec<u8>> {
    let mut body = Vec::new();
    let mut sections = Vec::new();
    let add = |raw: Vec<u8>, h: [u8; 0x200], body: &mut Vec<u8>, sections: &mut Vec<Section>| {
        let start = 0xC00 + body.len() as u64;
        let mut raw = raw;
        raw.resize(raw.len().next_multiple_of(0x200), 0);
        ctr(sections.len()).run(start, &mut raw);
        body.extend(raw);
        sections.push(Section { start, end: 0xC00 + body.len() as u64, header: h });
    };
    if let Some(l) = lists {
        let data = list(l);
        let block = if kind == Content::Program { 0x10000 } else { 0x1000 };
        let table = sums(&data, block);
        let at = table.len().next_multiple_of(0x200);
        let mut h = section([1, 2, 3], sections.len());
        h[8..0x28].copy_from_slice(&Sha256::digest(&table));
        h[0x28..0x2C].copy_from_slice(&(block as u32).to_le_bytes());
        h[0x2C] = 2;
        for (o, v) in [(0x38, table.len()), (0x40, at), (0x48, data.len())] {
            h[o..o + 8].copy_from_slice(&(v as u64).to_le_bytes());
        }
        let mut raw = table;
        raw.resize(at, 0);
        raw.extend(data);
        add(raw, h, &mut body, &mut sections);
    }
    if let Some(t) = tree {
        let l = layout(&t.iter().map(|f| (f.0.clone(), f.1.len() as u64)).collect::<Vec<_>>());
        let mut data = l.head;
        for ((_, b), &at) in t.iter().zip(&l.places) {
            data.resize(0x200 + at as usize, 0);
            data.extend(b);
        }
        data.resize(l.tables_at as usize, 0);
        data.extend(l.tables);
        let mut levels = vec![level(&data)];
        while levels.len() < 5 {
            levels.push(level(levels.last().unwrap()));
        }
        levels.reverse();
        let h = tree_header(&levels, data.len() as u64, sections.len());
        let mut raw = levels.concat();
        raw.extend(data);
        add(raw, h, &mut body, &mut sections);
    }
    let mut out = header(locks, kind, title, 0xC00 + body.len() as u64, &sections)?;
    out.extend(body);
    Ok(out)
}

fn tree_header(levels: &[Vec<u8>], data: u64, n: usize) -> [u8; 0x200] {
    let mut h = section([0, 3, 3], n);
    let mut put = |at: usize, v: &[u8]| h[8 + at..8 + at + v.len()].copy_from_slice(v);
    put(0, b"IVFC");
    put(4, &0x20000u32.to_le_bytes());
    put(8, &0x20u32.to_le_bytes());
    put(0xC, &7u32.to_le_bytes());
    let mut at = 0u64;
    for (k, size) in levels.iter().map(|l| l.len() as u64).chain([data]).enumerate() {
        put(0x10 + 0x18 * k, &at.to_le_bytes());
        put(0x18 + 0x18 * k, &size.to_le_bytes());
        put(0x20 + 0x18 * k, &14u32.to_le_bytes());
        at += size;
    }
    put(0xC0, &Sha256::digest(&levels[0]));
    h
}

/// The table of contents of a title.
#[allow(clippy::too_many_arguments)]
fn meta(locks: &Locks, kind: u8, name: &str, title: u64, version: u32, extra: &[u8], contents: &[(u8, [u8; 32], u64)]) -> Res<Vec<u8>> {
    let mut b = vec![0u8; 0x20];
    b[..8].copy_from_slice(&title.to_le_bytes());
    b[8..12].copy_from_slice(&version.to_le_bytes());
    b[12] = kind;
    b[14..16].copy_from_slice(&(extra.len() as u16).to_le_bytes());
    b[16..18].copy_from_slice(&(contents.len() as u16).to_le_bytes());
    b.extend(extra);
    for (t, sha, size) in contents {
        b.extend(sha);
        b.extend(&sha[..16]);
        b.extend(&size.to_le_bytes()[..6]);
        b.extend([*t, 0]);
    }
    b.extend([0; 0x20]);
    small(locks, Content::Meta, title, Some(&[(format!("{name}_{title:016x}.cnmt"), b)]), None)
}

/// What the HOME menu says about the title.
pub struct About {
    pub name: String,
    pub maker: String,
    pub version: String,
    /// The icon, 256 pixels square, JPEG.
    pub icon: Vec<u8>,
}

const LANGUAGES: [&str; 16] = [
    "AmericanEnglish", "BritishEnglish", "Japanese", "French", "German", "LatinAmericanSpanish", "Spanish", "Italian", "Dutch", "CanadianFrench", "Portuguese", "Russian", "Korean", "TraditionalChinese",
    "SimplifiedChinese", "BrazilianPortuguese",
];

fn control(a: &About, title: u64) -> Vec<u8> {
    let mut b = vec![0u8; 0x4000];
    let mut put = |at: usize, v: &[u8]| b[at..at + v.len()].copy_from_slice(v);
    for k in 0..16 {
        put(0x300 * k, &a.name.as_bytes()[..a.name.len().min(0x1FF)]);
        put(0x300 * k + 0x200, &a.maker.as_bytes()[..a.maker.len().min(0xFF)]);
    }
    // a user is asked for at the start; every language; pictures and video may be taken
    put(0x3025, &[1]);
    put(0x302C, &0xFFFFu32.to_le_bytes());
    put(0x3035, &[1, 1]);
    put(0x3038, &title.to_le_bytes());
    put(0x3040, &[0xFF; 0x20]);
    put(0x3060, &a.version.as_bytes()[..a.version.len().min(15)]);
    put(0x3070, &(title + 0x1000).to_le_bytes());
    put(0x3078, &title.to_le_bytes());
    // room for the saves of one user, and for writing them safely
    put(0x3080, &0x400_0000u64.to_le_bytes());
    put(0x3088, &0x200_0000u64.to_le_bytes());
    put(0x30B0, &title.to_le_bytes());
    put(0x30F0, &[2, 1]);
    b
}

/// Everything a title is made of.
pub struct Title<'a> {
    pub id: u64,
    pub version: u32,
    pub about: About,
    /// The runtime and its description (main, main.npdm).
    pub program: Vec<(String, Vec<u8>)>,
    /// The port's own files beside it.
    pub port: Vec<(String, Vec<u8>)>,
    /// The game's files: a content of their own, which stays on the console when a newer port comes.
    pub game: Option<Tree<'a>>,
}

/// The key the title names has to be ours, or the loader does not take the signature; and the title's number stands in it three times.
fn name_key(npdm: &mut [u8], id: u64) -> Res<()> {
    let bad = || Fail::damaged("the title's description is not one");
    if npdm.len() < 0x80 || &npdm[..4] != b"META" {
        return Err(bad());
    }
    let at = u32_at(npdm, 0x78) as usize;
    npdm.get_mut(at + 0x100..at + 0x200).ok_or_else(bad)?.copy_from_slice(rsa::N);
    let own = u32_at(npdm, 0x70) as usize;
    for a in [own + 0x10, at + 0x210, at + 0x218] {
        npdm.get_mut(a..a + 8).ok_or_else(bad)?.copy_from_slice(&id.to_le_bytes());
    }
    Ok(())
}

pub struct Made {
    pub size: u64,
    /// Checksums of the contents, by name.
    pub contents: Vec<(&'static str, [u8; 32])>,
}

/// Bytes that writing takes in all: for the progress.
pub fn work(t: &Title) -> u64 {
    2 * t.game.as_ref().map_or(0, |g| g.iter().map(|f| f.1.size()).sum::<u64>())
}

fn sha(b: &[u8]) -> [u8; 32] {
    Sha256::digest(b).into()
}

/// The contents that are the port: the program with its files, what the HOME menu shows, and the list of the two.
pub fn port(locks: &Locks, t: &mut Title) -> Res<[Vec<u8>; 3]> {
    for (n, b) in &mut t.program {
        if n == "main.npdm" {
            name_key(b, t.id)?;
        }
    }
    let mut control_files = vec![("control.nacp".to_string(), control(&t.about, t.id))];
    control_files.extend(LANGUAGES.iter().map(|l| (format!("icon_{l}.dat"), t.about.icon.clone())));
    let program = small(locks, Content::Program, t.id, Some(&t.program), Some(&t.port))?;
    let control = small(locks, Content::Control, t.id, None, Some(&control_files))?;
    let mut extra = (t.id + 0x800).to_le_bytes().to_vec();
    extra.extend([0; 8]);
    let app = meta(locks, 0x80, "Application", t.id, t.version, &extra, &[(1, sha(&program), program.len() as u64), (3, sha(&control), control.len() as u64)])?;
    Ok([program, control, app])
}

/// The file may be there already and longer: room that was set aside. It is cut to its size at the end.
pub fn write(path: &Path, locks: &Locks, t: &mut Title, tell: Tell) -> Res<Made> {
    let [program, control, app] = port(locks, t)?;
    // names are as long as each other: the list's size is known before the names are
    let data_id = t.id + DATA;
    let count = if t.game.is_some() { 5 } else { 3 };
    let head = list(&vec![("0".repeat(32) + ".cnmt.nca", Vec::new()); count]).len() as u64;
    let head = head.next_multiple_of(0x20);
    let mut how = File::options();
    how.read(true).write(true).create(true).truncate(false);
    // others may look (1), and that is all: a second window of the program with the same folder would cut this very file short
    #[cfg(windows)]
    std::os::windows::fs::OpenOptionsExt::share_mode(&mut how, 1);
    let mut f = how.open(path)?;
    let mut parts: Vec<(String, u64, u64)> = Vec::new();
    let mut contents = vec![("program", sha(&program)), ("control", sha(&control)), ("title", sha(&app))];
    let mut at = head;
    if let Some(g) = &t.game {
        let (size, sum) = game(&mut f, at, locks, data_id, g, tell)?;
        let mut extra = t.id.to_le_bytes().to_vec();
        extra.extend([0; 8]);
        let m = meta(locks, 0x82, "AddOnContent", data_id, 0, &extra, &[(2, sum, size)])?;
        parts.push((hex(&sum[..16]) + ".nca", at, size));
        at += size;
        f.seek(SeekFrom::Start(at))?;
        f.write_all(&m)?;
        parts.push((hex(&sha(&m)[..16]) + ".cnmt.nca", at, m.len() as u64));
        at += m.len() as u64;
        contents.push(("game", sum));
    }
    f.seek(SeekFrom::Start(at))?;
    for (b, end) in [(&program, ".nca"), (&control, ".nca"), (&app, ".cnmt.nca")] {
        f.write_all(b)?;
        parts.push((hex(&sha(b)[..16]) + end, at, b.len() as u64));
        at += b.len() as u64;
    }
    // the list in front
    let mut h = b"PFS0".to_vec();
    h.extend((parts.len() as u32).to_le_bytes());
    h.extend((head - 0x10 - 0x18 * parts.len() as u64).to_le_bytes());
    let mut names = Vec::new();
    for (n, from, size) in &parts {
        h.extend((from - head).to_le_bytes());
        h.extend(size.to_le_bytes());
        h.extend((names.len() as u64).to_le_bytes());
        names.extend(n.as_bytes());
        names.push(0);
    }
    h.extend(names);
    h.resize(head as usize, 0);
    f.seek(SeekFrom::Start(0))?;
    f.write_all(&h)?;
    f.set_len(at)?;
    f.sync_all()?;
    Ok(Made { size: at, contents })
}

fn hex(b: &[u8]) -> String {
    b.iter().map(|v| format!("{v:02x}")).collect()
}

/// The game's files as they lie in their content, from its beginning: in runs of whole blocks, each with its place; the last one may be shorter.
fn runs(tree: &Tree, l: &Layout, each: &mut dyn FnMut(&mut [u8], u64) -> Res<()>) -> Res<()> {
    const RUN: usize = 512 * BLOCK;
    let (mut run, mut at) = (Vec::with_capacity(RUN), 0u64);
    let mut push = |mut b: &[u8]| -> Res<()> {
        while !b.is_empty() {
            let n = b.len().min(RUN - run.len());
            run.extend_from_slice(&b[..n]);
            b = &b[n..];
            if run.len() == RUN || b.is_empty() && at + run.len() as u64 == l.size {
                each(&mut run, at)?;
                at += run.len() as u64;
                run.clear();
            }
        }
        Ok(())
    };
    push(&l.head)?;
    let (mut pos, mut buf) = (0u64, vec![0u8; 1 << 20]);
    for ((name, src), &place) in tree.iter().zip(&l.places) {
        push(&vec![0; (place - pos) as usize])?;
        let (mut r, mut n) = (src.open()?, 0u64);
        loop {
            let k = r.read(&mut buf)?;
            if k == 0 {
                break;
            }
            n += k as u64;
            push(&buf[..k])?;
        }
        if n != src.size() {
            return Err(Fail::new(Kind::Damaged(name.clone()), format!("{n} bytes instead of {}", src.size())));
        }
        pos = place + n;
    }
    push(&vec![0; (l.tables_at - 0x200 - pos) as usize])?;
    push(&l.tables)
}

/// For whoever releases the port: the locked headers of the game's own content and of its list go to those that were made, and nothing is written. What they say is what `write` makes.
pub fn seal(locks: &Locks, id: u64, tree: &Tree, tell: &dyn Fn(u64) -> bool) -> Res<()> {
    let (title, threads) = (id + DATA, std::thread::available_parallelism().map_or(4, |n| n.get().clamp(2, 8)));
    let l = layout(&tree.iter().map(|x| (x.0.clone(), x.1.size())).collect::<Vec<_>>());
    let up = |n: u64| (n.div_ceil(BLOCK as u64) * 32).next_multiple_of(BLOCK as u64);
    let mut sizes = vec![up(l.size)];
    while sizes.len() < 5 {
        sizes.push(up(*sizes.last().unwrap()));
    }
    let start = 0xC00 + sizes.iter().sum::<u64>();
    let end = (start + l.size).next_multiple_of(0x200);
    let go = |n: u64| if tell(n) { Ok(()) } else { Err(Fail::new(Kind::Stopped, "while the seals were made")) };
    let mut last = Vec::with_capacity(sizes[0] as usize);
    runs(tree, &l, &mut |run, at| {
        // (a short last block is filled up with zeros)
        let mut run = run.to_vec();
        run.resize(run.len().next_multiple_of(BLOCK), 0);
        let each = run.len().div_ceil(BLOCK).div_ceil(threads).max(1) * BLOCK;
        let all: Vec<Vec<u8>> = std::thread::scope(|s| run.chunks(each).map(|p| s.spawn(move || sums(p, BLOCK))).collect::<Vec<_>>().into_iter().map(|t| t.join().unwrap()).collect());
        last.extend(all.concat());
        go(at)
    })?;
    last.resize(sizes[0] as usize, 0);
    let mut levels = vec![last];
    while levels.len() < 5 {
        levels.push(level(levels.last().unwrap()));
    }
    levels.reverse();
    let c = ctr(0);
    let mut front = levels.concat();
    c.run(0xC00, &mut front);
    let mut sum = Sha256::new();
    sum.update(header(locks, Content::PublicData, title, end, &[Section { start: 0xC00, end, header: tree_header(&levels, l.size, 0) }])?);
    sum.update(&front);
    runs(tree, &l, &mut |run, at| {
        // the last one is filled up to the end of its section, which is locked like the rest
        let whole = if at + run.len() as u64 == l.size { (end - start - at) as usize } else { run.len() };
        let mut b = run.to_vec();
        b.resize(whole, 0);
        let each = b.len().div_ceil(16).div_ceil(threads).max(1) * 16;
        std::thread::scope(|s| b.chunks_mut(each).enumerate().for_each(|(k, p)| drop(s.spawn({ let c = &c; move || c.run(start + at + (k * each) as u64, p) }))));
        sum.update(&b);
        go(l.size + at)
    })?;
    let mut extra = id.to_le_bytes().to_vec();
    extra.extend([0; 8]);
    meta(locks, 0x82, "AddOnContent", title, 0, &extra, &[(2, sum.finalize().into(), end)])?;
    Ok(())
}

/// The game's files as a content of 23 GB: written in one pass, then read back for its checksum.
fn game(f: &mut File, base: u64, locks: &Locks, title: u64, tree: &Tree, tell: Tell) -> Res<(u64, [u8; 32])> {
    let l = layout(&tree.iter().map(|x| (x.0.clone(), x.1.size())).collect::<Vec<_>>());
    let up = |n: u64| (n.div_ceil(BLOCK as u64) * 32).next_multiple_of(BLOCK as u64);
    let mut sizes = vec![up(l.size)];
    while sizes.len() < 5 {
        sizes.push(up(*sizes.last().unwrap()));
    }
    let front: u64 = sizes.iter().sum();
    let start = 0xC00 + front;
    let end = (start + l.size).next_multiple_of(0x200);
    let c = ctr(0);
    if f.metadata()?.len() < base + end {
        f.set_len(base + end)?;
    }
    f.seek(SeekFrom::Start(base + start))?;

    // whole blocks of the content, one after the other: summed on several threads, locked, written
    let mut last = Vec::with_capacity(sizes[0] as usize);
    let mut at = 0u64;
    const RUN: usize = 512 * BLOCK;
    let mut run = vec![0u8; RUN];
    let mut have = 0usize;
    let threads = std::thread::available_parallelism().map_or(4, |n| n.get().clamp(2, 8));
    let mut flush = |run: &mut [u8], at: &mut u64, f: &mut File| -> Res<()> {
        let n = run.len().div_ceil(BLOCK);
        let each = n.div_ceil(threads).max(1) * BLOCK;
        let offset = *at;
        let c = &c;
        let sums: Vec<Vec<u8>> = std::thread::scope(|s| {
            let t: Vec<_> = run
                .chunks_mut(each)
                .enumerate()
                .map(|(k, part)| {
                    s.spawn(move || {
                        let mut out = Vec::with_capacity(part.len() / BLOCK * 32 + 32);
                        for b in part.chunks(BLOCK) {
                            let mut h = Sha256::new_with_prefix(b);
                            if b.len() < BLOCK {
                                h.update(vec![0; BLOCK - b.len()]);
                            }
                            out.extend(h.finalize());
                        }
                        c.run(start + offset + (k * each) as u64, part);
                        out
                    })
                })
                .collect();
            t.into_iter().map(|h| h.join().unwrap()).collect()
        });
        last.extend(sums.into_iter().flatten());
        f.write_all(run)?;
        *at += run.len() as u64;
        Ok(())
    };
    let mut push = |b: &[u8], run: &mut Vec<u8>, f: &mut File, at: &mut u64| -> Res<()> {
        let mut b = b;
        while !b.is_empty() {
            let n = b.len().min(RUN - have);
            run[have..have + n].copy_from_slice(&b[..n]);
            have += n;
            b = &b[n..];
            if have == RUN {
                flush(&mut run[..], at, f)?;
                have = 0;
            }
        }
        Ok(())
    };
    push(&l.head, &mut run, f, &mut at)?;
    let (mut done, mut pos) = (0u64, 0u64);
    let mut buf = vec![0u8; 1 << 20];
    for ((name, src), &place) in tree.iter().zip(&l.places) {
        push(&vec![0; (place - pos) as usize], &mut run, f, &mut at)?;
        let mut r = src.open()?;
        let mut n = 0u64;
        loop {
            let k = r.read(&mut buf)?;
            if k == 0 {
                break;
            }
            n += k as u64;
            push(&buf[..k], &mut run, f, &mut at)?;
            done += k as u64;
            if !tell(done) {
                return Err(Fail::new(Kind::Stopped, "while the game's files were written"));
            }
        }
        if n != src.size() {
            return Err(Fail::new(Kind::Damaged(name.clone()), format!("{n} bytes instead of {}", src.size())));
        }
        pos = place + n;
    }
    push(&vec![0; (l.tables_at - 0x200 - pos) as usize], &mut run, f, &mut at)?;
    push(&l.tables, &mut run, f, &mut at)?;
    // the rest, filled up to the end of its section
    let mut tail = run[..have].to_vec();
    let real = tail.len();
    if real > 0 {
        flush(&mut tail, &mut at, f)?;
    }
    drop((flush, run));
    if (end - start) > at {
        // whole sectors: the padding is locked like the rest
        let from = at / 16 * 16;
        let mut pad = vec![0u8; (end - start - from) as usize];
        c.run(start + from, &mut pad);
        f.write_all(&pad[(at - from) as usize..])?;
    }
    last.resize(sizes[0] as usize, 0);
    let mut levels = vec![last];
    while levels.len() < 5 {
        levels.push(level(levels.last().unwrap()));
    }
    levels.reverse();
    let h = tree_header(&levels, l.size, 0);
    let mut front = levels.concat();
    c.run(0xC00, &mut front);
    f.seek(SeekFrom::Start(base))?;
    f.write_all(&header(locks, Content::PublicData, title, end, &[Section { start: 0xC00, end, header: h }])?)?;
    f.write_all(&front)?;
    f.sync_all()?;

    // read back: its checksum is its name, and what the disk did not keep shows here
    f.seek(SeekFrom::Start(base))?;
    let (mut sum, mut left) = (Sha256::new(), end);
    let mut buf = vec![0u8; 4 << 20];
    while left > 0 {
        let n = (buf.len() as u64).min(left) as usize;
        f.read_exact(&mut buf[..n])?;
        sum.update(&buf[..n]);
        left -= n as u64;
        done += n as u64;
        if !tell(done) {
            return Err(Fail::new(Kind::Stopped, "while the file was read back"));
        }
    }
    Ok((end, sum.finalize().into()))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn seals_without_writing() {
        let keys = || Some(Keys { header: [3; 32], area: [4; 16] });
        let dir = std::env::temp_dir().join(format!("seal-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        for (k, sizes) in [&[0usize, 5, 16384, 70001][..], &[8 << 20, 1], &[(8 << 20) - 0x200, 3, 40]].into_iter().enumerate() {
            let tree = || -> Tree { sizes.iter().enumerate().map(|(i, n)| (format!("a/f{i}"), Source::Bytes((0..*n).map(|x| (x * 7 + i) as u8).collect()))).collect() };
            let (a, b) = (Locks::new("", keys()), Locks::new("", keys()));
            let about = About { name: "x".into(), maker: "y".into(), version: "1".into(), icon: vec![1] };
            let mut t = Title { id: 0x0100_0000_0000_2000, version: 0, about, program: vec![("main".into(), vec![1; 50])], port: vec![("p".into(), vec![2])], game: Some(tree()) };
            write(&dir.join(format!("{k}")), &a, &mut t, &mut |_| true).unwrap();
            seal(&b, t.id, &tree(), &|_| true).unwrap();
            let own = |l: &Locks| l.text("").lines().filter(|l| l.starts_with("0100000000003001")).map(String::from).collect::<Vec<_>>();
            assert!(own(&a).len() == 2 && own(&a) == own(&b), "{k}");
        }
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn keys_that_are_not_the_ones() {
        let keys = |h: u8, a: u8| Some(Keys { header: [h; 32], area: [a; 16] });
        let lists = [("main".to_string(), vec![7; 100])];
        let own = Locks::new("", keys(1, 2));
        for kind in [Content::Program, Content::Meta] {
            small(&own, kind, 5, Some(&lists), Some(&lists)).unwrap();
        }
        small(&own, Content::Control, 5, None, Some(&lists)).unwrap();
        for l in own.text("").lines() {
            assert!(Locks::new(l, keys(1, 2)).fit() && Locks::new(l, None).fit());
            assert!(!Locks::new(l, keys(3, 2)).fit() && !Locks::new(l, keys(1, 3)).fit());
        }
        // the ones that come with the port were all locked with the same keys
        let ready = Locks::new(include_str!("../../port/seals.txt"), None).ready;
        let first = ready.values().next().unwrap();
        assert!(ready.values().all(|r| r[0x300..0x340] == first[0x300..0x340] && r[0xA00..] == first[0xA00..]));
    }
}
