//! The game's archives (Unreal Engine 4.27 IoStore): a table of chunks (.utoc) and their bytes (.ucas), cut into blocks that are packed and locked one by one.
//! The key lies in the game's own program. Here is only where; it is read from the player's dump and never shown or written.

use std::collections::{BTreeMap, HashMap};

use aes::Aes256;
use aes::cipher::{Array, BlockCipherDecrypt, KeyInit};

use crate::dump::{BUILD, Dump, Random};
use crate::{Fail, Res, nso, u32_at};

/// The two halves of the key in the program's memory (build BUILD).
const KEY_AT: (usize, usize) = (0x610_0390, 0x60F_8E20);
const MAGIC: &[u8; 16] = b"-==--==--==--==-";

pub fn key(main: &nso::Module) -> Res<[u8; 32]> {
    if main.build[..16] != BUILD {
        return Err(Fail::damaged("another build of the game's program"));
    }
    let mut k = [0u8; 32];
    k[..16].copy_from_slice(&main.image[KEY_AT.0..KEY_AT.0 + 16]);
    k[16..].copy_from_slice(&main.image[KEY_AT.1..KEY_AT.1 + 16]);
    Ok(k)
}

pub struct Lock(Aes256);

impl Lock {
    pub fn new(key: &[u8; 32]) -> Self {
        Self(Aes256::new(&Array(*key)))
    }

    pub fn open(&self, b: &mut [u8]) {
        for c in b.chunks_exact_mut(16 * 64) {
            let blocks: &mut [Array<u8, _>] = Array::slice_as_chunks_mut(c).0;
            self.0.decrypt_blocks(blocks);
        }
        let n = b.len() / 1024 * 1024;
        for c in b[n..].chunks_exact_mut(16) {
            self.0.decrypt_block(c.try_into().unwrap());
        }
    }
}

#[derive(Clone, Copy)]
struct Block {
    at: u64,
    stored: u32,
    size: u32,
    method: u8,
}

pub struct Chunk {
    pub id: [u8; 12],
    pub at: u64,
    pub size: u64,
}

pub struct Toc {
    pub chunks: Vec<Chunk>,
    pub index: HashMap<[u8; 12], usize>,
    /// Path to chunk.
    pub names: HashMap<String, usize>,
    blocks: Vec<Block>,
    block_size: u64,
    methods: Vec<String>,
    locked: bool,
}

struct Cursor<'a>(&'a [u8], usize);

impl Cursor<'_> {
    fn u32(&mut self) -> Res<u32> {
        let v = self.0.get(self.1..self.1 + 4).ok_or_else(|| Fail::damaged("an archive's index is cut short"))?;
        self.1 += 4;
        Ok(u32::from_le_bytes(v.try_into().unwrap()))
    }

    fn string(&mut self) -> Res<String> {
        let n = self.u32()? as i32;
        let bytes = if n < 0 { -(n as i64) as usize * 2 } else { n as usize };
        let b = self.0.get(self.1..self.1 + bytes).ok_or_else(|| Fail::damaged("an archive's index is cut short"))?;
        self.1 += bytes;
        Ok(if n < 0 {
            String::from_utf16_lossy(&b.chunks_exact(2).map(|c| u16::from_le_bytes([c[0], c[1]])).collect::<Vec<_>>())
        } else {
            String::from_utf8_lossy(b).into_owned()
        }
        .trim_end_matches('\0')
        .to_string())
    }
}

impl Toc {
    pub fn read(b: &[u8], lock: &Lock) -> Res<Self> {
        let short = || Fail::damaged("an archive's table is cut short");
        if b.len() < 144 || &b[..16] != MAGIC {
            return Err(Fail::damaged("an archive's table does not begin as one"));
        }
        let v: Vec<usize> = (0..9).map(|i| u32_at(b, 20 + 4 * i) as usize).collect();
        let (head, n, blocks, methods, method_len, block_size, dir_size, parts) = (v[0], v[1], v[2], v[4], v[5], v[6], v[7], v[8]);
        let flags = b[80];
        if v[3] != 12 || parts > 1 || block_size == 0 || method_len == 0 && methods > 0 {
            return Err(Fail::damaged("an archive of an unknown make"));
        }
        let end = head + 22 * n + 12 * blocks + method_len * methods + dir_size;
        if end > b.len() || flags & 4 != 0 {
            return Err(short());
        }
        let five = |at: usize| u64::from_be_bytes([0, 0, 0, b[at], b[at + 1], b[at + 2], b[at + 3], b[at + 4]]);
        let o = head + 12 * n;
        let chunks: Vec<Chunk> = (0..n).map(|i| Chunk { id: b[head + 12 * i..head + 12 * i + 12].try_into().unwrap(), at: five(o + 10 * i), size: five(o + 10 * i + 5) }).collect();
        let o = o + 10 * n;
        let three = |at: usize| u32::from_le_bytes([b[at], b[at + 1], b[at + 2], 0]);
        let blocks: Vec<Block> = (0..blocks)
            .map(|i| {
                let e = o + 12 * i;
                Block { at: u32_at(b, e) as u64 | (b[e + 4] as u64) << 32, stored: three(e + 5), size: three(e + 8), method: b[e + 11] }
            })
            .collect();
        let o = o + 12 * blocks.len();
        let methods: Vec<String> = (0..methods).map(|i| String::from_utf8_lossy(&b[o + method_len * i..o + method_len * (i + 1)]).trim_end_matches('\0').to_string()).collect();
        let o = o + method_len * methods.len();
        let locked = flags & 2 != 0;
        let mut names = HashMap::new();
        if flags & 8 != 0 && dir_size > 0 {
            let mut d = b[o..o + dir_size].to_vec();
            if locked {
                d.resize(dir_size.next_multiple_of(16), 0);
                lock.open(&mut d);
            }
            names = directory(&d)?;
            if names.values().any(|&i| i >= chunks.len()) {
                return Err(Fail::damaged("an archive's index does not hold together"));
            }
        }
        let index = chunks.iter().enumerate().map(|(i, c)| (c.id, i)).collect();
        Ok(Self { chunks, index, names, blocks, block_size: block_size as u64, methods, locked })
    }

    /// Where the blocks of a chunk lie in the archive: the place, the length.
    fn places(&self, i: usize) -> impl Iterator<Item = (u64, usize)> {
        let c = &self.chunks[i];
        let run = if c.size == 0 { None } else { self.blocks.get((c.at / self.block_size) as usize..=((c.at + c.size - 1) / self.block_size) as usize) };
        run.unwrap_or_default().iter().map(|b| (b.at, if self.locked { b.stored.next_multiple_of(16) } else { b.stored } as usize))
    }

    /// One chunk's bytes.
    pub fn chunk(&self, i: usize, file: &Random, lock: &Lock) -> Res<Vec<u8>> {
        let c = &self.chunks[i];
        if c.size == 0 {
            return Ok(Vec::new());
        }
        let (first, last) = (c.at / self.block_size, (c.at + c.size - 1) / self.block_size);
        let run = self.blocks.get(first as usize..=last as usize).ok_or_else(|| Fail::damaged("a chunk past the end of its archive"))?;
        let mut out = Vec::with_capacity(run.iter().map(|b| b.size as usize).sum());
        for b in run {
            let n = if self.locked { b.stored.next_multiple_of(16) } else { b.stored } as usize;
            let mut d = file.read_at(b.at, n)?;
            if self.locked {
                lock.open(&mut d);
            }
            d.truncate(b.stored as usize);
            if b.method == 0 {
                out.extend_from_slice(&d[..(b.size as usize).min(d.len())]);
            } else if self.methods.get(b.method as usize - 1).is_some_and(|m| m == "Zlib") {
                let u = crate::z::unpack(&d, b.size as usize).ok_or_else(|| Fail::damaged("a block of an archive does not unpack"))?;
                out.extend_from_slice(&u);
            } else {
                return Err(Fail::damaged("an archive packed in an unknown way"));
            }
        }
        let skip = (c.at - first * self.block_size) as usize;
        out.get(skip..skip + c.size as usize).map(|b| b.to_vec()).ok_or_else(|| Fail::damaged("a chunk came out too short"))
    }
}

/// Folders and files of an archive: each a name, its first child, the next beside it.
fn directory(d: &[u8]) -> Res<HashMap<String, usize>> {
    let mut c = Cursor(d, 0);
    let mount = c.string()?;
    let mut table = |w: usize| -> Res<Vec<[u32; 4]>> {
        let n = c.u32()? as usize;
        if n * 4 * w > d.len() {
            return Err(Fail::damaged("an archive's index is cut short"));
        }
        (0..n)
            .map(|_| {
                let mut e = [0; 4];
                for x in e.iter_mut().take(w) {
                    *x = c.u32()?;
                }
                Ok(e)
            })
            .collect()
    };
    let (dirs, files) = (table(4)?, table(3)?);
    let n = c.u32()? as usize;
    let strings = (0..n.min(d.len())).map(|_| c.string()).collect::<Res<Vec<_>>>()?;
    let bad = || Fail::damaged("an archive's index does not hold together");
    let none = u32::MAX;
    let root = mount.trim_start_matches("../").to_string();
    let (mut out, mut todo) = (HashMap::with_capacity(files.len()), Vec::new());
    if !dirs.is_empty() {
        todo.push((0u32, root));
    }
    // each folder and each file once: an index that leads back into itself has no end
    let (mut dirs_left, mut files_left) = (dirs.len(), files.len());
    while let Some((i, at)) = todo.pop() {
        dirs_left = dirs_left.checked_sub(1).ok_or_else(bad)?;
        let [name, child, beside, mut file] = *dirs.get(i as usize).ok_or_else(bad)?;
        let here = if name == none { at.clone() } else { format!("{at}{}/", strings.get(name as usize).ok_or_else(bad)?) };
        if beside != none {
            todo.push((beside, at));
        }
        if child != none {
            todo.push((child, here.clone()));
        }
        while file != none {
            files_left = files_left.checked_sub(1).ok_or_else(bad)?;
            let [n, next, chunk, _] = *files.get(file as usize).ok_or_else(bad)?;
            out.insert(format!("{here}{}", strings.get(n as usize).ok_or_else(bad)?), chunk as usize);
            file = next;
        }
    }
    Ok(out)
}

pub struct Stored {
    pub size: usize,
    pub locked: Vec<u8>,
}

/// Places of the archives that will be read: by archive, the place and the length.
pub type Wanted = [BTreeMap<u64, usize>; 6];

/// All six archives, open. A later one's file stands for an earlier one's of the same path.
pub struct Paks {
    pub lock: Lock,
    pub tocs: Vec<(Toc, Random)>,
    pub names: HashMap<String, (usize, usize)>,
}

impl Paks {
    pub fn open(d: &Dump, main: &nso::Module) -> Res<Self> {
        let lock = Lock::new(&key(main)?);
        let (mut tocs, mut names) = (Vec::new(), HashMap::new());
        for k in 0..6 {
            let p = format!("romfs/xrd777/Content/Paks/pakchunk{k}-Sage.");
            let toc = Toc::read(&d.whole(&format!("{p}utoc"))?, &lock)?;
            for (n, &i) in &toc.names {
                names.insert(n.clone(), (k, i));
            }
            tocs.push((toc, d.random(&format!("{p}ucas"))?));
        }
        if !names.keys().any(|n| n.starts_with("xrd777/Content/")) {
            return Err(Fail::damaged("the archives do not open with the key of this program"));
        }
        Ok(Self { lock, tocs, names })
    }

    pub fn want(&self, w: &mut Wanted, path: &str) {
        if let Some(&(k, i)) = self.names.get(path) {
            w[k].extend(self.tocs[k].0.places(i));
        }
    }

    pub fn want_block(&self, w: &mut Wanted, k: usize, i: usize) {
        if let Some(b) = self.tocs.get(k).and_then(|t| t.0.blocks.get(i)) {
            w[k].insert(b.at, (b.stored as usize).next_multiple_of(16));
        }
    }

    /// How long the walks of `gather` are.
    pub fn walk(&self, w: &Wanted) -> u64 {
        self.tocs.iter().zip(w).map(|(t, w)| t.1.walk(w)).sum()
    }

    /// Archives that lie packed in the container cannot be read here and there: what is wanted of them is taken out beforehand, in one walk through
    /// each. `tell` hears how far it is; false ends it.
    pub fn gather(&mut self, w: &Wanted, tell: &mut dyn FnMut(u64) -> bool) -> Res<()> {
        let mut before = 0;
        for ((_, file), w) in self.tocs.iter_mut().zip(w) {
            let long = file.walk(w);
            file.gather(w, &mut |at| tell(before + at))?;
            before += long;
        }
        Ok(())
    }

    pub fn chunk(&self, k: usize, i: usize) -> Res<Vec<u8>> {
        let (toc, file) = &self.tocs[k];
        toc.chunk(i, file, &self.lock)
    }

    /// One block of an archive: its place, its bytes as they are stored, and unpacked.
    pub fn block(&self, k: usize, i: usize) -> Res<(u64, Stored, Vec<u8>)> {
        let (toc, file) = &self.tocs[k];
        let bad = || Fail::damaged("a block of an archive is not where it should be");
        let b = toc.blocks.get(i).ok_or_else(bad)?;
        let locked = file.read_at(b.at, (b.stored as usize).next_multiple_of(16))?;
        let mut d = locked.clone();
        self.lock.open(&mut d);
        let plain = crate::z::unpack(&d[..b.stored as usize], b.size as usize).ok_or_else(bad)?;
        Ok((b.at, Stored { size: b.stored as usize, locked }, plain))
    }

    pub fn asset(&self, path: &str) -> Res<(Vec<u8>, usize, usize)> {
        let &(k, i) = self.names.get(path).ok_or_else(|| Fail::damaged(&format!("{path} is not in the archives")))?;
        Ok((self.chunk(k, i)?, k, i))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Folders (name, child, beside, file) and files (name, beside, chunk) of an index.
    fn index(dirs: &[[u32; 4]], files: &[[u32; 3]]) -> Vec<u8> {
        let mut d = Vec::new();
        let string = |d: &mut Vec<u8>, s: &str| {
            d.extend((s.len() as u32 + 1).to_le_bytes());
            d.extend(s.as_bytes());
            d.push(0);
        };
        string(&mut d, "../../../");
        for (n, words) in [(dirs.len(), dirs.concat()), (files.len(), files.concat())] {
            d.extend((n as u32).to_le_bytes());
            d.extend(words.iter().flat_map(|w| w.to_le_bytes()));
        }
        d.extend(2u32.to_le_bytes());
        string(&mut d, "a");
        string(&mut d, "b");
        d
    }

    #[test]
    fn an_index_that_leads_back_into_itself() {
        const NONE: u32 = u32::MAX;
        let good = directory(&index(&[[NONE, 1, NONE, NONE], [0, NONE, NONE, 0]], &[[0, 1, 5], [1, NONE, 6]])).unwrap();
        assert_eq!((good.len(), good["a/a"], good["a/b"]), (2, 5, 6));
        for (dirs, files) in [([[NONE, 1, NONE, NONE], [0, 0, NONE, 0]], [[0, NONE, 5]]), ([[NONE, 1, NONE, NONE], [0, NONE, 1, 0]], [[0, NONE, 5]]), ([[NONE, 1, NONE, NONE], [0, NONE, NONE, 0]], [[0, 0, 5]])] {
            assert!(directory(&index(&dirs, &files)).is_err());
        }
    }
}
