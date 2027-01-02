//! The game's older archives (.pak, version 11 of Unreal Engine 4.27), laid down anew with some files left out and others in a new form. What stays is copied
//! as it lies, byte for byte; only the lists at the end are written again, and they are not locked any more: the engine takes them either way.

use std::collections::{BTreeMap, HashMap};
use std::io::{self, Read};

use sha1::{Digest, Sha1};
use std::sync::Arc;

use crate::sounds::{OLD, PIECE, Work};

const MAGIC: u32 = 0x5A6F_12E1;
/// What stands at the end of the file: whether its lists are locked, where they are, their sum, and the names of five ways to pack.
pub const FOOT: usize = 221;
/// What stands in front of a file that is not packed.
const FRONT: usize = 53;

/// Where one of the lists lies in the archive.
#[derive(Clone, Copy, Debug)]
pub struct Place {
    pub at: u64,
    pub size: u64,
}

/// One file in the archive.
#[derive(Clone, Debug)]
pub struct Entry {
    /// From "xrd777/Content/" or the like on.
    pub path: String,
    /// The place of what stands in front of it, and how long it is with that and what fills it up to the next one.
    pub at: u64,
    pub whole: u64,
    /// As it lies there, and in full.
    pub size: u64,
    pub full: u64,
    /// The way it is packed (0: not at all), whether it is locked.
    pub way: u8,
    pub locked: bool,
    /// Its line in the list of files.
    line: usize,
    blocks: Vec<u32>,
    /// How long a packed block is in full.
    pub step: u32,
}

/// What becomes of a file.
#[derive(Clone, Debug, PartialEq)]
pub enum Fate {
    Stays,
    Goes,
    /// A new form of it, so long, not packed, with this sum.
    New(u64, [u8; 20]),
    /// Sounds, packed anew: so long is each piece (sounds.rs).
    Sounds(Arc<Vec<u32>>),
}

pub struct Archive {
    pub entries: Vec<Entry>,
    mount: String,
    seed: u64,
    /// The sums of the names, and the files by folders twice: as the engine wants them for finding, and in full.
    hashes: Vec<(u64, i32)>,
    short: Tree,
    long: Tree,
    ways: [u8; 160],
}

/// Folders, their files, and each file's line.
type Tree = Vec<(Vec<u8>, Vec<(Vec<u8>, i32)>)>;

struct Reader<'a>(&'a [u8]);

impl<'a> Reader<'a> {
    fn take(&mut self, n: usize) -> Option<&'a [u8]> {
        let (a, b) = self.0.split_at_checked(n)?;
        self.0 = b;
        Some(a)
    }
    fn u32(&mut self) -> Option<u32> {
        Some(u32::from_le_bytes(self.take(4)?.try_into().ok()?))
    }
    fn u64(&mut self) -> Option<u64> {
        Some(u64::from_le_bytes(self.take(8)?.try_into().ok()?))
    }
    /// A text with its length in front of it, as it lies there; `wide` ones have a length below zero.
    fn text(&mut self) -> Option<Vec<u8>> {
        let n = i32::from_le_bytes(self.0.get(..4)?.try_into().ok()?);
        let bytes = if n < 0 { n.unsigned_abs().checked_mul(2)? } else { n as u32 };
        Some(self.take(4 + bytes as usize)?.to_vec())
    }
    fn place(&mut self) -> Option<Place> {
        let p = Place { at: self.u64()?, size: self.u64()? };
        self.take(20)?;
        Some(p)
    }
    fn tree(&mut self) -> Option<Tree> {
        let mut t = Vec::new();
        for _ in 0..self.u32()? {
            let name = self.text()?;
            let mut files = Vec::new();
            for _ in 0..self.u32()? {
                files.push((self.text()?, self.u32()? as i32));
            }
            t.push((name, files));
        }
        Some(t)
    }
}

/// The text without its length and its end.
fn said(b: &[u8]) -> String {
    let n = i32::from_le_bytes(b[..4].try_into().unwrap());
    if n < 0 {
        let w: Vec<u16> = b[4..].chunks(2).map(|c| u16::from_le_bytes([c[0], c[1]])).take_while(|c| *c != 0).collect();
        String::from_utf16_lossy(&w)
    } else {
        b[4..].iter().take_while(|c| **c != 0).map(|c| *c as char).collect()
    }
}

fn sum(b: &[u8]) -> [u8; 20] {
    Sha1::digest(b).into()
}

impl Archive {
    /// The first list's place, out of the archive's last bytes.
    pub fn foot(b: &[u8]) -> Option<(Place, bool)> {
        let mut r = Reader(b.get(16..FOOT)?);
        let locked = r.take(1)?[0] != 0;
        if r.u32()? != MAGIC || r.u32()? != 11 {
            return None;
        }
        Some((Place { at: r.u64()?, size: r.u64()? }, locked))
    }

    /// The other two lists' places, out of the first one (unlocked).
    pub fn more(list: &[u8]) -> Option<[Place; 2]> {
        let mut r = Reader(list);
        r.text()?;
        r.take(12)?;
        if r.u32()? != 1 {
            return None;
        }
        let a = r.place()?;
        if r.u32()? != 1 {
            return None;
        }
        Some([a, r.place()?])
    }

    /// The archive out of its lists. `end`: where they begin, for the last file's length.
    pub fn read(foot: &[u8], list: &[u8], hashes: &[u8], long: &[u8]) -> Option<Self> {
        let end = Self::foot(foot)?.0.at;
        let mut r = Reader(list);
        let mount = r.text()?;
        let (count, seed) = (r.u32()? as usize, r.u64()?);
        r.take(4 + 36 + 4 + 36)?;
        let n = r.u32()? as usize;
        let lines = r.take(n)?;
        // files that could not be written in the short form: the game has none
        if r.u32()? != 0 {
            return None;
        }
        let mut h = Reader(hashes);
        let hashes = (0..h.u32()?).map(|_| Some((h.u64()?, h.u32()? as i32))).collect::<Option<Vec<_>>>()?;
        let short = h.tree()?;
        let long = Reader(long).tree()?;
        // names are counted from where the archive is laid over the game
        let root = said(&mount);
        let root = root.trim_start_matches("../");
        let mut entries = Vec::with_capacity(count);
        for (folder, files) in &long {
            let folder = said(folder);
            for (name, line) in files {
                let line = usize::try_from(*line).ok()?;
                entries.push(Self::entry(lines, line, format!("{root}{}{}", folder.trim_start_matches('/'), said(name)))?);
            }
        }
        if entries.len() != count || hashes.len() != count {
            return None;
        }
        entries.sort_by_key(|e| e.at);
        let mut next = end;
        for e in entries.iter_mut().rev() {
            let front = FRONT as u64 + if e.way != 0 { 4 + 16 * e.blocks.len().max(1) as u64 } else { 0 };
            e.whole = next.checked_sub(e.at)?;
            // what fills it up is short: a hole would be something this does not know
            if e.whole < front + e.size || e.whole > front + e.size + 0x1_0000 {
                return None;
            }
            next = e.at;
        }
        if next != 0 {
            return None;
        }
        Some(Archive { entries, mount: said(&mount), seed, hashes, short, long, ways: foot.get(FOOT - 160..FOOT)?.try_into().ok()? })
    }

    fn entry(lines: &[u8], line: usize, path: String) -> Option<Entry> {
        let mut r = Reader(lines.get(line..)?);
        let f = r.u32()?;
        let step = if f & 0x3F == 0x3F { r.u32()? } else { (f & 0x3F) << 11 };
        let mut number = |short: u32| if f >> short & 1 == 1 { r.u32().map(u64::from) } else { r.u64() };
        let (at, full) = (number(31)?, number(30)?);
        let (way, locked, n) = ((f >> 23 & 0x3F) as u8, f >> 22 & 1 == 1, (f >> 6 & 0xFFFF) as usize);
        let size = if way != 0 { number(29)? } else { full };
        let blocks = if n > 1 || n == 1 && locked { (0..n).map(|_| r.u32()).collect::<Option<_>>()? } else { vec![0; n] };
        Some(Entry { path, at, whole: 0, size, full, way, locked, line, blocks, step })
    }

    /// The new archive: for each file, in the order they lie in, what becomes of it. What comes out is its size, its pieces in order, and its end.
    pub fn plan(&self, fates: &[Fate]) -> Plan {
        let (mut at, mut pieces, mut lines, mut moved) = (0u64, Vec::new(), Vec::new(), HashMap::new());
        for (i, (e, f)) in self.entries.iter().zip(fates).enumerate() {
            let (size, full) = match f {
                Fate::Goes => continue,
                Fate::Stays => (e.size, e.full),
                Fate::New(n, _) => (*n, *n),
                Fate::Sounds(v) => (v.iter().map(|s| (s & !OLD) as u64).sum(), e.full),
            };
            let new = matches!(f, Fate::New(..));
            let sounds = if let Fate::Sounds(v) = f { Some(v) } else { None };
            moved.insert(e.line as i32, lines.len() as i32);
            let blocks = if new { 0 } else { sounds.map_or(e.blocks.len(), |v| v.len()) as u32 };
            let step = if new { 0 } else { sounds.map_or(e.step, |_| (PIECE as u64).min(e.full) as u32) };
            let small = |n: u64| n <= u32::MAX as u64;
            let given = if step == 0 { 0 } else if step & 0x7FF == 0 && step >> 11 < 0x3F { step >> 11 } else { 0x3F };
            let flags = (small(at) as u32) << 31 | (small(full) as u32) << 30 | (small(size) as u32) << 29 | if new { 0 } else if sounds.is_some() { 1 << 23 } else { (e.way as u32) << 23 | (e.locked as u32) << 22 } | blocks << 6 | given;
            lines.extend(flags.to_le_bytes());
            if given == 0x3F {
                lines.extend(step.to_le_bytes());
            }
            let mut number = |n: u64| if small(n) { lines.extend((n as u32).to_le_bytes()) } else { lines.extend(n.to_le_bytes()) };
            number(at);
            number(full);
            if let Some(v) = sounds {
                number(size);
                if blocks > 1 {
                    v.iter().for_each(|s| lines.extend((s & !OLD).to_le_bytes()));
                }
            } else if !new && e.way != 0 {
                number(size);
                if blocks > 1 || blocks == 1 && e.locked {
                    e.blocks.iter().for_each(|b| lines.extend(b.to_le_bytes()));
                }
            }
            match f {
                Fate::New(n, sum) => {
                    let mut front = vec![0; 8];
                    front.extend(n.to_le_bytes());
                    front.extend(n.to_le_bytes());
                    front.extend([0; 4]);
                    front.extend(sum);
                    front.resize(FRONT, 0);
                    let fill = (FRONT as u64 + n).next_multiple_of(16) - FRONT as u64 - n;
                    at += FRONT as u64 + n + fill;
                    pieces.push(Piece { file: i, front: Some((front, fill as usize)), sounds: false });
                }
                Fate::Sounds(v) => {
                    // as in front of every packed file: its sizes, the way, where each piece lies from here on
                    let mut front = vec![0; 8];
                    front.extend(size.to_le_bytes());
                    front.extend(full.to_le_bytes());
                    front.extend(1u32.to_le_bytes());
                    front.extend([0; 20]);
                    front.extend((v.len() as u32).to_le_bytes());
                    let mut from = (FRONT + 4 + 16 * v.len()) as u64;
                    for s in v.iter() {
                        front.extend(from.to_le_bytes());
                        from += (s & !OLD) as u64;
                        front.extend(from.to_le_bytes());
                    }
                    front.push(0);
                    front.extend(step.to_le_bytes());
                    at += from.next_multiple_of(16);
                    pieces.push(Piece { file: i, front: Some((front, (from.next_multiple_of(16) - from) as usize)), sounds: true });
                }
                _ => {
                    at += e.whole;
                    pieces.push(Piece { file: i, front: None, sounds: false });
                }
            }
        }
        let count = pieces.len() as u32;
        let tree = |t: &Tree| {
            let mut out = Vec::new();
            let left: Vec<(&Vec<u8>, Vec<(&Vec<u8>, i32)>)> = t.iter().map(|(n, f)| (n, f.iter().filter_map(|(n, l)| Some((n, *moved.get(l)?))).collect())).collect();
            // a folder whose files are all gone goes, too; the ones that never had any stay
            let left: Vec<_> = left.into_iter().zip(t).filter(|((_, f), (_, was))| !f.is_empty() || was.is_empty()).map(|(l, _)| l).collect();
            out.extend((left.len() as u32).to_le_bytes());
            for (n, f) in left {
                out.extend(n);
                out.extend((f.len() as u32).to_le_bytes());
                for (n, l) in f {
                    out.extend(n);
                    out.extend(l.to_le_bytes());
                }
            }
            out
        };
        let mut hashes = Vec::new();
        let kept: Vec<(u64, i32)> = self.hashes.iter().filter_map(|(h, l)| Some((*h, *moved.get(l)?))).collect();
        hashes.extend((kept.len() as u32).to_le_bytes());
        for (h, l) in kept {
            hashes.extend(h.to_le_bytes());
            hashes.extend(l.to_le_bytes());
        }
        hashes.extend(tree(&self.short));
        let long = tree(&self.long);
        // the first list names the places of the other two, which stand behind it: its own length does not hang on them
        let list = |a: u64, b: u64| {
            let mut out = text(&self.mount);
            out.extend(count.to_le_bytes());
            out.extend(self.seed.to_le_bytes());
            for (at, l) in [(a, &hashes), (b, &long)] {
                out.extend(1u32.to_le_bytes());
                out.extend(at.to_le_bytes());
                out.extend((l.len() as u64).to_le_bytes());
                out.extend(sum(l));
            }
            out.extend((lines.len() as u32).to_le_bytes());
            out.extend(&lines);
            out.extend(0u32.to_le_bytes());
            out
        };
        let n = list(0, 0).len() as u64;
        let first = list(at + n, at + n + hashes.len() as u64);
        let mut end = first.clone();
        end.extend(&hashes);
        end.extend(&long);
        end.extend([0; 17]);
        end.extend(MAGIC.to_le_bytes());
        end.extend(11u32.to_le_bytes());
        end.extend(at.to_le_bytes());
        end.extend(n.to_le_bytes());
        end.extend(sum(&first));
        end.extend(self.ways);
        Plan { size: at + end.len() as u64, pieces, end }
    }
}

fn text(s: &str) -> Vec<u8> {
    let mut b = (s.len() as u32 + 1).to_le_bytes().to_vec();
    b.extend(s.as_bytes());
    b.push(0);
    b
}

/// A file of the new archive: as it lay, or with what goes in front of it and how much fills it up.
pub struct Piece {
    pub file: usize,
    pub front: Option<(Vec<u8>, usize)>,
    /// Packed out of what lies there on the way, not a new form that waits somewhere.
    pub sounds: bool,
}

pub struct Plan {
    pub size: u64,
    pub pieces: Vec<Piece>,
    pub end: Vec<u8>,
}

/// The new archive's bytes from its beginning, out of the old one's, read from its beginning as well. All of the old one is read, so that its own sum can be
/// looked at by whoever gives it.
pub struct Anew<'a> {
    old: Box<dyn Read + Send + 'a>,
    /// What has been read of it.
    gone: u64,
    size: u64,
    steps: std::vec::IntoIter<Step>,
    now: Step,
    new: Box<dyn Fn(usize) -> io::Result<Box<dyn Read + Send + 'a>> + Send + 'a>,
    open: Option<Box<dyn Read + Send + 'a>>,
    sounds: Box<dyn Fn(usize) -> Option<Work> + Send + 'a>,
    /// Where each file of sounds begins in the old one.
    places: HashMap<usize, u64>,
    work: Option<Work>,
    made: (Vec<u8>, usize),
}

/// The old archive as its files of sounds are read out of it: how much has gone by is counted.
struct Count<'b, 'a>(&'b mut Box<dyn Read + Send + 'a>, &'b mut u64);

impl Read for Count<'_, '_> {
    fn read(&mut self, b: &mut [u8]) -> io::Result<usize> {
        let n = self.0.read(b)?;
        *self.1 += n as u64;
        Ok(n)
    }
}

#[derive(Clone)]
enum Step {
    /// So many bytes of the old one from this place on.
    Old(u64, u64),
    /// The new form of this file, so long.
    New(usize, u64),
    Bytes(Vec<u8>, usize),
    /// The sounds of this file, packed out of what lay there.
    Sounds(usize),
    /// The rest of the old one is looked through.
    Rest,
}

impl<'a> Anew<'a> {
    pub fn new(a: &Archive, p: &Plan, size: u64, old: Box<dyn Read + Send + 'a>, new: Box<dyn Fn(usize) -> io::Result<Box<dyn Read + Send + 'a>> + Send + 'a>, sounds: Box<dyn Fn(usize) -> Option<Work> + Send + 'a>) -> Self {
        let (mut steps, mut places) = (Vec::new(), HashMap::new());
        for x in &p.pieces {
            let e = &a.entries[x.file];
            match &x.front {
                None => match steps.last_mut() {
                    Some(Step::Old(at, n)) if *at + *n == e.at => *n += e.whole,
                    _ => steps.push(Step::Old(e.at, e.whole)),
                },
                Some((front, fill)) => {
                    let n = u64::from_le_bytes(front[8..16].try_into().unwrap());
                    if x.sounds {
                        places.insert(x.file, e.at);
                    }
                    steps.extend([Step::Bytes(front.clone(), 0), if x.sounds { Step::Sounds(x.file) } else { Step::New(x.file, n) }, Step::Bytes(vec![0; *fill], 0)]);
                }
            }
        }
        steps.push(Step::Bytes(p.end.clone(), 0));
        steps.push(Step::Rest);
        Anew { old, gone: 0, size, steps: steps.into_iter(), now: Step::Bytes(Vec::new(), 0), new, open: None, sounds, places, work: None, made: (Vec::new(), 0) }
    }

    fn skip(&mut self, n: u64) -> io::Result<()> {
        let k = io::copy(&mut self.old.by_ref().take(n), &mut io::sink())?;
        self.gone += k;
        if k == n { Ok(()) } else { Err(io::ErrorKind::UnexpectedEof.into()) }
    }
}

impl Read for Anew<'_> {
    fn read(&mut self, b: &mut [u8]) -> io::Result<usize> {
        loop {
            match &mut self.now {
                Step::Bytes(d, at) if *at < d.len() => {
                    let n = b.len().min(d.len() - *at);
                    b[..n].copy_from_slice(&d[*at..*at + n]);
                    *at += n;
                    return Ok(n);
                }
                Step::Old(at, left) if *left > 0 => {
                    let (at, most) = (*at, (*left).min(b.len() as u64) as usize);
                    if self.gone < at {
                        self.skip(at - self.gone)?;
                    }
                    let n = self.old.read(&mut b[..most])?;
                    if n == 0 && most > 0 {
                        return Err(io::ErrorKind::UnexpectedEof.into());
                    }
                    self.gone += n as u64;
                    self.now = Step::Old(at + n as u64, { let Step::Old(_, l) = self.now else { unreachable!() }; l - n as u64 });
                    return Ok(n);
                }
                Step::New(i, left) if *left > 0 => {
                    let (i, most) = (*i, (*left).min(b.len() as u64) as usize);
                    if self.open.is_none() {
                        self.open = Some((self.new)(i)?);
                    }
                    let n = self.open.as_mut().unwrap().read(&mut b[..most])?;
                    if n == 0 && most > 0 {
                        return Err(io::ErrorKind::UnexpectedEof.into());
                    }
                    *left -= n as u64;
                    return Ok(n);
                }
                Step::Sounds(i) => {
                    let i = *i;
                    if self.made.1 < self.made.0.len() {
                        let n = b.len().min(self.made.0.len() - self.made.1);
                        b[..n].copy_from_slice(&self.made.0[self.made.1..self.made.1 + n]);
                        self.made.1 += n;
                        return Ok(n);
                    }
                    if self.work.is_none() {
                        self.skip(self.places[&i].checked_sub(self.gone).ok_or(io::ErrorKind::InvalidData)?)?;
                        self.work = Some((self.sounds)(i).ok_or(io::ErrorKind::NotFound)?);
                    }
                    match self.work.as_mut().unwrap().next(&mut Count(&mut self.old, &mut self.gone))? {
                        Some((d, _)) => self.made = (d, 0),
                        None => {
                            self.work = None;
                            self.now = self.steps.next().ok_or(io::ErrorKind::InvalidData)?;
                        }
                    }
                }
                Step::Rest => {
                    self.skip(self.size - self.gone)?;
                    return if self.old.read(&mut [0; 1])? == 0 { Ok(0) } else { Err(io::ErrorKind::InvalidData.into()) };
                }
                _ => {
                    self.open = None;
                    match self.steps.next() {
                        Some(s) => self.now = s,
                        None => return Ok(0),
                    }
                }
            }
        }
    }
}

/// Files by their path in small letters.
pub fn by_path(a: &Archive) -> BTreeMap<String, usize> {
    a.entries.iter().enumerate().map(|(i, e)| (e.path.to_lowercase(), i)).collect()
}
