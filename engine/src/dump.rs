//! What the player gives: a .nup, or a folder with the game's files in it. Switch 2 titles cannot be unlocked off the console, so there is no third form.

use std::collections::{BTreeMap, HashMap};
use std::fs::File;
use std::io::{self, Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};

use sha2::{Digest, Sha256};

use crate::{Fail, Kind, Res, u32_at, u64_at, zstd};

/// The game: the last four digits tell its updates and add-ons.
pub const GAME: u64 = 0x0400_91C0_232E_E000;
/// The version the port is made for: 1.0.3.
pub const VERSION: u32 = 262_144;
/// "xrd777/Content/Paks/pakchunk0-Sage.pak" and the like: a dump without them is not whole.
const PAKS: usize = 6;
/// What is unpacked into memory when it is wanted here and there.
const SMALL: u64 = 64 << 20;

#[derive(Clone)]
enum Place {
    Loose(PathBuf),
    /// In this container.
    Inside { nup: Arc<PathBuf>, at: u64, stored: u64, packed: bool },
}

#[derive(Clone)]
pub struct Entry {
    pub size: u64,
    pub sha: Option<[u8; 32]>,
    place: Place,
}

pub struct Dump {
    pub version: u32,
    /// "exefs/main", "romfs/xrd777/...": the files of the update, which carries the whole game.
    pub files: BTreeMap<String, Entry>,
    /// The add-on contents: number and the one file name in each.
    pub addons: Vec<(u32, String)>,
}

/// A file of the dump that can be read from any place.
pub struct Random {
    bytes: Bytes,
    pub size: u64,
}

enum Bytes {
    /// As it lies on the disk, from this place on.
    File(File, u64),
    Memory(Vec<u8>),
    /// Packed in the container: unpacked from its beginning as far as asked for, quick as long as the places asked for go forward. And what has been
    /// gathered of it beforehand, by its place.
    Forward(Mutex<Forward>, HashMap<u64, Vec<u8>>),
}

const STEP: u64 = 32 << 20;

struct Forward {
    nup: PathBuf,
    at: u64,
    stored: u64,
    now: Option<Box<dyn Read + Send>>,
    pos: u64,
}

impl Forward {
    fn read(&mut self, at: u64, b: &mut [u8]) -> io::Result<()> {
        if self.now.is_none() || self.pos > at {
            self.now = Some(inside(&self.nup, self.at, self.stored, true).map_err(io::Error::other)?);
            self.pos = 0;
        }
        let now = self.now.as_mut().unwrap();
        let mut skip = vec![0; 1 << 20];
        while self.pos < at {
            let n = ((at - self.pos) as usize).min(skip.len());
            now.read_exact(&mut skip[..n])?;
            self.pos += n as u64;
        }
        now.read_exact(b)?;
        self.pos += b.len() as u64;
        Ok(())
    }
}

/// A file of a container from its beginning.
fn inside(nup: &Path, at: u64, stored: u64, packed: bool) -> Res<Box<dyn Read + Send>> {
    let mut f = File::open(nup)?;
    f.seek(SeekFrom::Start(at))?;
    let part = io::BufReader::with_capacity(1 << 20, f.take(stored));
    Ok(if packed { Box::new(zstd::Reader::new(part)?) } else { Box::new(part) })
}

impl Random {
    /// How far a walk through the file goes for these places; nothing if it can be read from any place as it is.
    pub fn walk(&self, places: &BTreeMap<u64, usize>) -> u64 {
        match self.bytes {
            Bytes::Forward(..) => places.last_key_value().map_or(0, |(at, n)| at + *n as u64),
            _ => 0,
        }
    }

    /// Takes the places out of a packed file in one walk and keeps them. `tell` hears how far it is; false ends it.
    pub fn gather(&mut self, places: &BTreeMap<u64, usize>, tell: &mut dyn FnMut(u64) -> bool) -> Res<()> {
        let size = self.size;
        let Bytes::Forward(f, have) = &mut self.bytes else { return Ok(()) };
        let f = f.get_mut().unwrap();
        (f.now, f.pos) = (None, 0);
        let mut said = 0;
        for (&at, &n) in places {
            if at.checked_add(n as u64).is_none_or(|e| e > size) {
                return Err(Fail::damaged("a block past the end of its archive"));
            }
            // long ways in steps, so that the player sees it move
            while at - f.pos > STEP {
                f.read(f.pos + STEP, &mut [])?;
                if !tell(f.pos) {
                    return Err(Fail::new(Kind::Stopped, "while the dump was read"));
                }
            }
            let mut b = vec![0; n];
            f.read(at, &mut b)?;
            have.insert(at, b);
            if f.pos - said > STEP {
                said = f.pos;
                if !tell(f.pos) {
                    return Err(Fail::new(Kind::Stopped, "while the dump was read"));
                }
            }
        }
        Ok(())
    }

    /// Many threads may read at once: the place goes with the call.
    pub fn read_at(&self, at: u64, n: usize) -> io::Result<Vec<u8>> {
        if at.checked_add(n as u64).is_none_or(|e| e > self.size) {
            return Err(io::Error::new(io::ErrorKind::UnexpectedEof, "past the end of a file of the dump"));
        }
        let (file, from) = match &self.bytes {
            Bytes::File(f, from) => (f, from),
            Bytes::Memory(b) => return Ok(b[at as usize..at as usize + n].to_vec()),
            Bytes::Forward(f, have) => {
                if let Some(b) = have.get(&at).and_then(|b| b.get(..n)) {
                    return Ok(b.to_vec());
                }
                let mut b = vec![0; n];
                f.lock().unwrap().read(at, &mut b)?;
                return Ok(b);
            }
        };
        let mut b = vec![0; n];
        let mut have = 0;
        while have < n {
            #[cfg(windows)]
            let k = std::os::windows::fs::FileExt::seek_read(file, &mut b[have..], from + at + have as u64)?;
            #[cfg(unix)]
            let k = std::os::unix::fs::FileExt::read_at(file, &mut b[have..], from + at + have as u64)?;
            if k == 0 {
                return Err(io::Error::new(io::ErrorKind::UnexpectedEof, "a file of the dump ends early"));
            }
            have += k;
        }
        Ok(b)
    }
}

impl Dump {
    pub fn open(path: &Path) -> Res<Self> {
        let d = if path.is_dir() { folder(path)? } else { container(path)? };
        if d.version != VERSION {
            return Err(Fail::new(Kind::OtherVersion(d.version), format!("version {} instead of {VERSION}", d.version)));
        }
        for n in ["main", "main.npdm", "rtld", "sdk", "subsdk0"] {
            if !d.files.contains_key(&format!("exefs/{n}")) {
                return Err(Fail::new(Kind::Missing(format!("exefs/{n}")), "a module of the program is not in the dump"));
            }
        }
        let mut head = [0u8; 0x50];
        d.stream("exefs/main")?.read_exact(&mut head)?;
        if head[0x40..] != BUILD {
            return Err(Fail::new(Kind::OtherGame(0), "the program has another mark"));
        }
        for k in 0..PAKS {
            for e in ["pak", "utoc", "ucas"] {
                let n = format!("romfs/xrd777/Content/Paks/pakchunk{k}-Sage.{e}");
                if !d.files.contains_key(&n) {
                    return Err(Fail::new(Kind::Missing(n), "an archive of the game is not in the dump"));
                }
            }
        }
        Ok(d)
    }

    fn entry(&self, name: &str) -> Res<&Entry> {
        self.files.get(name).ok_or_else(|| Fail::new(Kind::Missing(name.into()), "not in the dump"))
    }

    /// The file from its beginning, unpacked on the way.
    pub fn stream(&self, name: &str) -> Res<Box<dyn Read + Send>> {
        let e = self.entry(name)?;
        Ok(match &e.place {
            Place::Loose(p) => Box::new(File::open(p)?),
            Place::Inside { nup, at, stored, packed } => inside(nup, *at, *stored, *packed)?,
        })
    }

    pub fn whole(&self, name: &str) -> Res<Vec<u8>> {
        let e = self.entry(name)?;
        let mut b = Vec::with_capacity(e.size as usize);
        self.stream(name)?.read_to_end(&mut b)?;
        if b.len() as u64 != e.size || e.sha.is_some_and(|s| Sha256::digest(&b)[..] != s) {
            return Err(Fail::new(Kind::Damaged(name.into()), "not the size or the checksum the dump names"));
        }
        Ok(b)
    }

    /// How much of the archives lies packed in the container, and has to be walked through for what is wanted of it.
    pub fn packed(&self) -> u64 {
        let read = |n: &str| n.ends_with(".ucas") || n == crate::config::ARCHIVE;
        self.files.iter().filter(|(n, e)| read(n) && matches!(e.place, Place::Inside { packed: true, .. })).map(|f| f.1.size).sum()
    }

    /// The file for reading here and there. One that lies packed in the container is walked through from its beginning, which is well enough for a
    /// few places (see `Random::gather` for many); small ones are unpacked into memory.
    pub fn random(&self, name: &str) -> Res<Random> {
        let e = self.entry(name)?;
        let bytes = match &e.place {
            Place::Loose(p) => Bytes::File(File::open(p)?, 0),
            Place::Inside { nup, at, packed: false, .. } => Bytes::File(File::open(nup.as_path())?, *at),
            Place::Inside { .. } if e.size <= SMALL && !name.ends_with(".ucas") => Bytes::Memory(self.whole(name)?),
            Place::Inside { nup, at, stored, .. } => Bytes::Forward(Mutex::new(Forward { nup: nup.to_path_buf(), at: *at, stored: *stored, now: None, pos: 0 }), HashMap::new()),
        };
        Ok(Random { bytes, size: e.size })
    }
}

/// The name of an add-on content: that of the one file in it.
fn addon<'a>(title: u64, files: impl Iterator<Item = &'a String>) -> Option<(u32, String)> {
    let n = files.map(|n| n.rsplit('/').next().unwrap()).filter(|n| n.starts_with("dlc_")).min()?;
    Some(((title & 0xFFF) as u32, n.to_string()))
}

/// What is in one container.
#[derive(Default)]
struct Parts {
    /// The game itself and its updates: whether it is the first, the version, the files.
    games: Vec<(bool, u32, Vec<(String, Entry)>)>,
    addons: Vec<(u32, String)>,
    /// Another game was in it: which.
    other: Option<u64>,
}

/// What a file is that is no container.
fn no_container(h: &[u8], long: u64) -> Fail {
    let begins = |w: &[u8]| h.starts_with(w);
    let kind = if h.iter().take(0x80).all(|&b| b == 0) {
        // its first piece has not come yet
        Kind::Unfinished
    } else if begins(b"PK\x03\x04") || begins(b"Rar!") || begins(b"7z\xBC\xAF") {
        Kind::Archive
    } else if begins(b"PFS0") || h.get(0x100..0x104) == Some(b"HEAD") {
        Kind::Locked
    } else {
        Kind::NotADump
    };
    let first: String = h.iter().take(16).map(|b| format!("{b:02x} ")).collect();
    Fail::new(kind, format!("not a .nup: {long} bytes, the first of them {}", first.trim_end()))
}

/// A container, and what lies beside it: dumps come in one file, or the game, its update and its add-ons in a file each (`nup pack --split`).
fn container(path: &Path) -> Res<Dump> {
    let mut all = nup(path)?;
    if all.games.iter().any(|g| g.1 == VERSION) && !all.addons.is_empty() {
        return together(all);
    }
    if all.other.is_none() || !all.games.is_empty() || !all.addons.is_empty() {
        for p in containers(path.parent().unwrap_or(path)) {
            if p != path && let Ok(more) = nup(&p) {
                // the file that was given comes first
                for g in more.games {
                    if !all.games.iter().any(|h| (h.0, h.1) == (g.0, g.1)) {
                        all.games.push(g);
                    }
                }
                all.addons.extend(more.addons);
            }
        }
    }
    together(all)
}

/// The containers in a folder and in the folders right in it.
fn containers(dir: &Path) -> Vec<PathBuf> {
    let list = |d: &Path| std::fs::read_dir(d).map(|l| l.flatten().map(|e| e.path()).collect::<Vec<_>>()).unwrap_or_default();
    let mut out: Vec<PathBuf> = Vec::new();
    for p in list(dir) {
        if p.is_dir() { out.extend(list(&p)) } else { out.push(p) }
    }
    out.retain(|p| p.extension().is_some_and(|e| e.eq_ignore_ascii_case("nup")) && p.is_file());
    out.sort();
    out
}

/// One dump of all the parts: the newest version stands over the first one, and what it does not bring is there.
fn together(mut all: Parts) -> Res<Dump> {
    // the version the port is made for, or else the newest: its number is told
    let Some(best) = all.games.iter().map(|g| g.1).max_by_key(|&v| (v == VERSION, v)) else {
        let kind = match all.other {
            _ if !all.addons.is_empty() => Kind::OnlyAddons,
            Some(t) => Kind::OtherGame(t),
            None => Kind::NotADump,
        };
        return Err(Fail::new(kind, format!("{} add-ons of the game and no package of the game itself", all.addons.len())));
    };
    all.games.sort_by_key(|g| (g.1 == best, !g.0));
    let files = all.games.into_iter().filter(|g| g.0 || g.1 == best).flat_map(|g| g.2).collect();
    all.addons.sort();
    all.addons.dedup_by_key(|a| a.0);
    Ok(Dump { version: best, files, addons: all.addons })
}

/// One container: a table of folders and files, each file raw or as one Zstandard frame (NUP 1.0, github.com/a55uka/nup).
fn nup(path: &Path) -> Res<Parts> {
    let mut f = File::open(path)?;
    let long = f.metadata()?.len();
    let mut h = Vec::new();
    Read::by_ref(&mut f).take(0x200).read_to_end(&mut h)?;
    if h.len() < 0x80 || &h[..4] != b"NUP\x01" {
        return Err(no_container(&h, long));
    }
    let (toc_at, toc_size, whole) = (u64_at(&h, 8), u64_at(&h, 0x10), u64_at(&h, 0x40));
    if whole != long || toc_size > 1 << 28 || toc_at + toc_size > long {
        let kind = if whole > long { Kind::Unfinished } else { Kind::Damaged(String::new()) };
        return Err(Fail::new(kind, format!("the .nup says it has {whole} bytes, the file has {long}")));
    }
    f.seek(SeekFrom::Start(toc_at))?;
    let mut t = vec![0u8; toc_size as usize];
    f.read_exact(&mut t)?;
    if Sha256::digest(&t)[..] != h[0x18..0x38] || t.len() < 0x30 {
        // nothing but zeros at its end: that piece has not come yet
        let kind = if t.iter().rev().take(256).all(|&b| b == 0) { Kind::Unfinished } else { Kind::Damaged(String::new()) };
        return Err(Fail::new(kind, "the .nup's table of contents does not have its checksum"));
    }
    let nup = Arc::new(path.to_path_buf());
    let bad = || Fail::damaged("the .nup's table of contents does not hold together");
    let (packages, dirs, files) = (u32_at(&t, 4) as usize, u64_at(&t, 8) as usize, u64_at(&t, 0x10) as usize);
    let (names, names_size) = (u64_at(&t, 0x18) as usize, u64_at(&t, 0x20) as usize);
    // no more of anything than the table has bytes: sums of these stay sums
    if [packages, dirs, files, names, names_size].iter().any(|&n| n > t.len()) {
        return Err(bad());
    }
    let (d0, f0) = (0x30 + 0x40 * packages, 0x30 + 0x40 * packages + 0x18 * dirs);
    let c0 = Some(f0 + 0x50 * files).filter(|&v| v <= names && names + names_size <= t.len()).ok_or_else(bad)?;
    let name = |at: usize| -> Res<&str> {
        let (o, n) = (u32_at(&t, at) as usize, u32_at(&t, at + 4) as usize);
        let s = t.get(names + o..names + o + n).filter(|_| o + n <= names_size).ok_or_else(bad)?;
        std::str::from_utf8(s).ok().filter(|s| !s.contains(['/', '\\', ':'])).ok_or_else(bad)
    };
    // every file under a folder of the table, with its path
    let list = |root: usize| -> Res<Vec<(String, Entry)>> {
        let (mut todo, mut out, mut been) = (vec![(root, String::new())], Vec::new(), vec![false; dirs]);
        while let Some((d, at)) = todo.pop() {
            if d >= dirs || out.len() > 1 << 20 || todo.len() > 1 << 16 || std::mem::replace(&mut been[d], true) {
                return Err(bad());
            }
            let (first, n) = (u32_at(&t, d0 + 0x18 * d + 8) as usize, u32_at(&t, d0 + 0x18 * d + 12) as usize);
            for k in first..first + n {
                let c = c0 + 4 * k;
                if c + 4 > names {
                    return Err(bad());
                }
                let node = u32_at(&t, c) as usize;
                if node < dirs {
                    todo.push((node, format!("{at}{}/", name(d0 + 0x18 * node)?)));
                } else {
                    let e = f0 + 0x50 * (node - dirs);
                    if e + 0x50 > c0 {
                        return Err(bad());
                    }
                    let (size, off, stored, codec) = (u64_at(&t, e + 8), u64_at(&t, e + 0x10), u64_at(&t, e + 0x18), t[e + 0x40]);
                    if off.checked_add(stored).is_none_or(|v| v > long) || codec > 1 || codec == 0 && stored != size {
                        return Err(bad());
                    }
                    let place = Place::Inside { nup: nup.clone(), at: off, stored, packed: codec == 1 };
                    out.push((format!("{at}{}", name(e)?), Entry { size, sha: Some(t[e + 0x20..e + 0x40].try_into().unwrap()), place }));
                }
            }
        }
        Ok(out)
    };
    let mut out = Parts::default();
    for k in 0..packages {
        let p = 0x30 + 0x40 * k;
        let (title, root, version, kind) = (u64_at(&t, p), u32_at(&t, p + 8) as usize, u32_at(&t, p + 0x14), t[p + 0x18]);
        if title & !0x1FFF != GAME & !0x1FFF {
            out.other = Some(title);
            continue;
        }
        match kind {
            0 | 1 => out.games.push((kind == 0, version, list(root)?)),
            2 => out.addons.extend(addon(title, list(root)?.iter().map(|f| &f.0))),
            _ => {}
        }
    }
    Ok(out)
}

/// A folder: the dump tools' own tree (base, updates/262144, dlc), or one with exefs and romfs right in it.
fn folder(path: &Path) -> Res<Dump> {
    let whole = |p: &Path| p.join("exefs").join("main").is_file() && p.join("romfs").is_dir();
    let mut found: Option<(u32, PathBuf)> = None;
    let mut top = path.to_path_buf();
    // the updates in the folder given, or in one above it when a part of the dump was given
    for p in path.ancestors().take(4) {
        for u in ["updates", "update"] {
            let Ok(list) = std::fs::read_dir(p.join(u)) else { continue };
            for e in list.flatten() {
                if let Some(v) = e.file_name().to_str().and_then(|n| n.trim_start_matches('v').parse::<u32>().ok())
                    && whole(&e.path())
                    // the version the port is made for, or else the newest
                    && found.as_ref().is_none_or(|f| (v == VERSION, v) > (f.0 == VERSION, f.0))
                {
                    found = Some((v, e.path()));
                }
            }
        }
        if found.is_some() {
            top = p.to_path_buf();
            break;
        }
    }
    if found.is_none()
        && let Some(p) = path.ancestors().take(3).find(|p| whole(p))
    {
        // no number on it: the program's own mark tells the version
        found = Some((if head_of(&p.join("exefs").join("main"))? == BUILD { VERSION } else { 0 }, p.to_path_buf()));
        top = p.to_path_buf();
    }
    let Some((version, root)) = found else {
        // the folder a container lies in; the one that will do, or the trouble with the first
        let mut trouble = None;
        for p in containers(path) {
            match container(&p) {
                Ok(d) => return Ok(d),
                Err(e) => trouble = trouble.or(Some(e)),
            }
        }
        return Err(trouble.unwrap_or_else(|| Fail::new(Kind::NotADump, "no exefs and romfs in the folder, and no .nup")));
    };
    let mut files = BTreeMap::new();
    for from in [&top.join("base"), &root] {
        for part in ["exefs", "romfs"] {
            if from.join(part).is_dir() {
                walk(&from.join(part), part, &mut files)?;
            }
        }
    }
    let mut addons = Vec::new();
    for d in ["dlc", "addons", "addon"] {
        let Ok(list) = std::fs::read_dir(top.join(d)) else { continue };
        for e in list.flatten() {
            let Some(t) = e.file_name().to_str().and_then(|n| u64::from_str_radix(n, 16).ok()).filter(|t| t & !0x1FFF == GAME & !0x1FFF) else { continue };
            let mut in_it = BTreeMap::new();
            walk(&e.path(), "", &mut in_it)?;
            addons.extend(addon(t, in_it.keys()));
        }
    }
    addons.sort();
    addons.dedup_by_key(|a| a.0);
    Ok(Dump { version, files, addons })
}

/// The mark of the program the port is made for.
pub const BUILD: [u8; 16] = [0xd6, 0xc4, 0x15, 0xc3, 0xd1, 0xff, 0x71, 0x49, 0x0b, 0x10, 0x78, 0x4f, 0x46, 0xec, 0x5c, 0x2a];

fn head_of(p: &Path) -> Res<[u8; 16]> {
    let mut b = [0u8; 0x50];
    File::open(p)?.read_exact(&mut b)?;
    Ok(b[0x40..0x50].try_into().unwrap())
}

fn walk(dir: &Path, at: &str, out: &mut BTreeMap<String, Entry>) -> Res<()> {
    for e in std::fs::read_dir(dir)?.flatten() {
        let Ok(name) = e.file_name().into_string() else { continue };
        let here = if at.is_empty() { name.clone() } else { format!("{at}/{name}") };
        let t = e.file_type()?;
        if t.is_dir() {
            walk(&e.path(), &here, out)?;
        } else if name != ".listing" {
            out.insert(here, Entry { size: e.metadata()?.len(), sha: None, place: Place::Loose(e.path()) });
        }
    }
    Ok(())
}
