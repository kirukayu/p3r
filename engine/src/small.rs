//! A smaller game: the large films packed anew, and for whoever asks for it one language of voices instead of two. Everything else is the same byte for byte.
//! The voices and the films lie in the two large older archives: these are laid down again without what goes (archive.rs), the new films (films.rs) wait in a
//! file beside the title until it is their turn.

use std::collections::{HashMap, HashSet};
use std::fs::File;
use std::io::{self, BufWriter, Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};
use std::sync::Arc;

use sha1::{Digest, Sha1};

use crate::archive::{Anew, Archive, Entry, FOOT, Fate, Place, Plan};
use crate::dump::{Dump, Random};
use crate::paks::Lock;
use crate::sounds::{self, Work};
use crate::tight::{self, Tight};
use crate::{Fail, Kind, Res, films, z};

#[derive(Clone, Copy, PartialEq, Eq, Debug, Default)]
pub enum Voices {
    #[default]
    Both,
    English,
    Japanese,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Choice {
    pub voices: Voices,
    /// The large films packed anew; otherwise the originals.
    pub films: bool,
    /// The newer archives and the sounds as they are. They are packed anew otherwise: nothing is lost by it, and less is read at a load (tight.rs, sounds.rs).
    pub loose: bool,
}

impl Default for Choice {
    fn default() -> Self {
        Choice { voices: Voices::Both, films: true, loose: false }
    }
}

impl Choice {
    /// The game as it is.
    pub fn same(self) -> bool {
        self == Choice { voices: Voices::Both, films: false, loose: true }
    }
}

const ARCHIVES: [&str; 2] = ["romfs/xrd777/Content/Paks/pakchunk0-Sage.pak", "romfs/xrd777/Content/Paks/pakchunk1-Sage.pak"];
/// Where the archives have sounds and films.
const STREAM: &str = "/cridata/stream/";
/// Smaller films are not worth the work.
const FILM: u64 = 9_000_000;
/// The new films until they are in the title.
pub const ROOM: &str = "Persona 3 Reload.films.part";

/// The room the new films take beside the title until they are in it.
pub fn aside(c: Choice) -> u64 {
    if c.films { 3_400_000_000 } else { 0 }
}

/// So much less the newer archives are when they are packed anew, and the sounds: those of both languages, and those of one.
const TIGHT: u64 = 3_660_000_000;
const SOUNDS: [u64; 2] = [328_000_000, 192_000_000];

/// How much smaller the game becomes, about.
pub fn less(c: Choice) -> u64 {
    let (voices, films) = (c.voices != Voices::Both, c.films);
    (if c.loose { 0 } else { TIGHT + SOUNDS[voices as usize] }) + match (voices, films) {
        (false, false) => 0,
        (true, false) => 4_290_000_000,
        (false, true) => 2_600_000_000,
        (true, true) => 5_830_000_000,
    }
}

struct One {
    name: &'static str,
    size: u64,
    archive: Archive,
    plan: Plan,
    /// The files of sounds that are packed anew, by their number in the archive.
    sounds: Arc<HashMap<usize, Entry>>,
    /// Where the new films lie, by their number in the archive; and their sums.
    new: Arc<HashMap<usize, New>>,
}

type New = (u64, u64, [u8; 20]);

/// What the sounds are packed with: the number they are opened with, and how long each piece of them gets.
pub struct Sounds {
    pub key: u64,
    pub table: sounds::Table,
}

pub struct Small {
    all: Vec<One>,
    room: Arc<Room>,
    voices: Voices,
    tight: Option<Tight>,
    sounds: Option<Arc<Sounds>>,
}

/// A file that is gone when nobody needs it any more.
struct Room(PathBuf);

impl Drop for Room {
    fn drop(&mut self) {
        let _ = std::fs::remove_file(&self.0);
    }
}

fn read(d: &Dump, lock: &Lock, name: &str) -> Res<(Archive, Random)> {
    let bad = || Fail::new(Kind::Damaged(name.into()), "its lists are not understood");
    let f = d.random(name)?;
    let foot = f.read_at(f.size.checked_sub(FOOT as u64).ok_or_else(bad)?, FOOT)?;
    let (first, locked) = Archive::foot(&foot).ok_or_else(bad)?;
    let get = |p: Place| -> Res<Vec<u8>> {
        let mut b = f.read_at(p.at, usize::try_from(p.size).ok().filter(|n| *n < 64 << 20).ok_or_else(bad)?)?;
        if locked {
            lock.open(&mut b);
        }
        Ok(b)
    };
    let list = get(first)?;
    let [hashes, long] = Archive::more(&list).ok_or_else(bad)?;
    Ok((Archive::read(&foot, &list, &get(hashes)?, &get(long)?).ok_or_else(bad)?, f))
}

/// Whether a file is in the English voice, and the name of the same in the other one. Nothing for files that have to do with no voice.
fn twin(path: &str) -> Option<(bool, String)> {
    let at = path.find(STREAM)? + STREAM.len();
    let story = at + if path[at..].starts_with("astrea/") { 7 } else { 0 };
    let (head, rest) = path.split_at(story);
    Some(match rest.strip_prefix("en/") {
        Some(r) => (true, format!("{head}{r}")),
        None => (false, format!("{head}en/{rest}")),
    })
}

/// A file of an archive as it is in full, from its beginning.
struct Full<'a> {
    from: &'a Random,
    /// What is still to come: from where, how much, and how long it will be in full (0: it is not packed).
    blocks: std::vec::IntoIter<(u64, usize, usize)>,
    now: Vec<u8>,
    at: usize,
}

impl<'a> Full<'a> {
    fn new(from: &'a Random, e: &crate::archive::Entry) -> io::Result<Self> {
        let bad = || io::Error::from(io::ErrorKind::InvalidData);
        let mut blocks = Vec::new();
        if e.way == 0 {
            let (mut at, mut left) = (e.at + 53, e.size);
            while left > 0 {
                let n = left.min(1 << 20);
                blocks.push((at, n as usize, 0));
                (at, left) = (at + n, left - n);
            }
        } else {
            let n = u32::from_le_bytes(from.read_at(e.at + 48, 4)?.try_into().unwrap()) as usize;
            let (step, mut left) = (e.step as u64, e.full);
            if step == 0 || n as u64 != e.full.div_ceil(step) {
                return Err(bad());
            }
            for b in from.read_at(e.at + 52, n * 16)?.chunks_exact(16) {
                let [a, z] = [0, 8].map(|k| u64::from_le_bytes(b[k..k + 8].try_into().unwrap()));
                let full = left.min(step);
                blocks.push((e.at + a, z.checked_sub(a).filter(|n| *n <= step * 2).ok_or_else(bad)? as usize, full as usize));
                left -= full;
            }
        }
        Ok(Full { from, blocks: blocks.into_iter(), now: Vec::new(), at: 0 })
    }
}

impl Read for Full<'_> {
    fn read(&mut self, b: &mut [u8]) -> io::Result<usize> {
        if self.at == self.now.len() {
            let Some((at, n, full)) = self.blocks.next() else { return Ok(0) };
            let d = self.from.read_at(at, n)?;
            self.now = if full == 0 { d } else { z::unpack(&d, full).filter(|d| d.len() == full).ok_or(io::ErrorKind::InvalidData)? };
            self.at = 0;
        }
        let n = b.len().min(self.now.len() - self.at);
        b[..n].copy_from_slice(&self.now[self.at..self.at + n]);
        self.at += n;
        Ok(n)
    }
}

/// The two archives as they are, and what becomes of each file of theirs when only these voices stay.
fn voices_of(d: &Dump, lock: &Lock, voices: Voices) -> Res<(Vec<(Archive, Random)>, Vec<Vec<Fate>>)> {
    let old = ARCHIVES.iter().map(|n| read(d, lock, n)).collect::<Res<Vec<_>>>()?;
    let all: HashSet<String> = old.iter().flat_map(|(a, _)| a.entries.iter().map(|e| e.path.to_lowercase())).collect();
    let goes = |path: &str| {
        let keep = match voices {
            Voices::Both => return false,
            Voices::English => true,
            Voices::Japanese => false,
        };
        twin(&path.to_lowercase()).is_some_and(|(english, other)| english != keep && all.contains(&other))
    };
    let fates = old.iter().map(|(a, _)| a.entries.iter().map(|e| if goes(&e.path) { Fate::Goes } else { Fate::Stays }).collect()).collect();
    Ok((old, fates))
}

fn done(old: Vec<(Archive, Random)>, mut fates: Vec<Vec<Fate>>, new: Vec<HashMap<usize, New>>, room: Arc<Room>, voices: Voices, sounds: Option<Arc<Sounds>>) -> Small {
    // whatever sounds stay are packed anew
    for ((a, _), f) in old.iter().zip(&mut fates) {
        for (e, f) in a.entries.iter().zip(f).filter(|(_, f)| **f == Fate::Stays) {
            if let Some(v) = sounds.as_ref().and_then(|s| s.table.of(&e.path)).filter(|v| Work::fits(e) && v.len() == Work::pieces(e)) {
                *f = Fate::Sounds(v);
            }
        }
    }
    let all = old.into_iter().zip(ARCHIVES).zip(fates).zip(new).map(|((((archive, f), name), fates), new)| {
        let own = archive.entries.iter().zip(&fates).enumerate().filter(|(_, (_, f))| matches!(f, Fate::Sounds(_))).map(|(i, (e, _))| (i, e.clone())).collect();
        One { name, size: f.size, plan: archive.plan(&fates), archive, sounds: Arc::new(own), new: Arc::new(new) }
    }).collect();
    Small { all, room, voices, tight: None, sounds }
}

/// The same films with one language of voices, out of a smaller game that has both: nothing is packed a second time.
pub fn with_voices(d: &Dump, lock: &Lock, voices: Voices, of: &Small, sounds: Option<Arc<Sounds>>) -> Res<Small> {
    let (old, mut fates) = voices_of(d, lock, voices)?;
    let mut new = vec![HashMap::new(); old.len()];
    for (k, o) in of.all.iter().enumerate() {
        for (i, n) in o.new.iter().filter(|(i, _)| fates[k][**i] == Fate::Stays).map(|(i, n)| (*i, *n)).collect::<Vec<_>>() {
            fates[k][i] = Fate::New(n.1, n.2);
            new[k].insert(i, n);
        }
    }
    Ok(done(old, fates, new, of.room.clone(), voices, sounds))
}

/// What the smaller game's archives will be. `dir`: where the new films may wait. `tell` hears how much of the films is done; false ends it.
pub fn prepare(d: &Dump, lock: &Lock, choice: Choice, sounds: Option<Arc<Sounds>>, dir: &Path, threads: usize, tell: &(dyn Fn(u64, u64) -> bool + Sync)) -> Res<Small> {
    let room = Arc::new(Room(if choice.films { dir.join(ROOM) } else { Default::default() })); /* (only whoever has made the file takes it away) */
    let (old, mut fates) = voices_of(d, lock, choice.voices)?;
    let mut new = vec![HashMap::new(); old.len()];
    if choice.films {
        let mut list = Vec::new();
        for (k, (a, f)) in old.iter().enumerate() {
            for (i, e) in a.entries.iter().enumerate().filter(|(i, e)| fates[k][*i] == Fate::Stays && e.full >= FILM && e.path.to_lowercase().ends_with(".usm")) {
                let mut begin = vec![0; 8192];
                Full::new(f, e)?.read_exact(&mut begin)?;
                if films::wide(&begin, e.full) {
                    list.push((k, i));
                }
            }
        }
        let of: u64 = list.iter().map(|&(k, i)| old[k].0.entries[i].full).sum();
        let mut out = BufWriter::with_capacity(1 << 20, File::create(&room.0)?);
        let films = list.iter().map(|&(k, i)| {
            let e = &old[k].0.entries[i];
            Ok((e.full, Box::new(Full::new(&old[k].1, e)?) as Box<dyn Read>))
        });
        let made = films::shrink(films, &mut out, threads, &|n| tell(n, of)).map_err(|e| if e.kind() == io::ErrorKind::Interrupted { Fail::new(Kind::Stopped, "while the films were packed") } else { e.into() })?;
        let mut out = out.into_inner().map_err(|e| Fail::from(e.into_error()))?;
        out.sync_all()?;
        drop(out);
        out = File::open(&room.0)?;
        let mut b = vec![0; 1 << 20];
        for (&(k, i), m) in list.iter().zip(&made) {
            let Some((at, size)) = *m else { continue };
            out.seek(SeekFrom::Start(at))?;
            let (mut sum, mut left) = (Sha1::new(), size);
            while left > 0 {
                let n = left.min(b.len() as u64) as usize;
                out.read_exact(&mut b[..n])?;
                sum.update(&b[..n]);
                left -= n as u64;
            }
            let sum = sum.finalize().into();
            fates[k][i] = Fate::New(size, sum);
            new[k].insert(i, (at, size, sum));
        }
    }
    Ok(done(old, fates, new, room, choice.voices, sounds))
}

impl Small {
    /// The older archives as they are.
    pub fn same() -> Small {
        Small { all: Vec::new(), room: Arc::new(Room(Default::default())), voices: Voices::Both, tight: None, sounds: None }
    }

    pub fn is_same(&self) -> bool {
        self.all.is_empty() && self.tight.is_none()
    }

    pub fn tighter(mut self, t: Tight) -> Small {
        self.tight = Some(t);
        self
    }

    /// How large this file of the game has become; nothing if it is as it was.
    pub fn size(&self, name: &str) -> Option<u64> {
        let tight = || self.tight.as_ref().and_then(|t| t.files().into_iter().find(|f| f.0 == name)).map(|f| f.1);
        self.all.iter().find(|o| o.name == name).map(|o| o.plan.size).or_else(tight)
    }

    /// The files the dump has not got by these names: each one's name, and of which of the dump's it is made.
    pub fn more(&self, has: &dyn Fn(&str) -> bool) -> Vec<(String, String)> {
        let Some(t) = &self.tight else { return Vec::new() };
        let new: Vec<_> = t.files().into_iter().map(|f| f.0).filter(|n| !has(n)).collect();
        let beside = new.iter().filter_map(|n| n.strip_suffix(".ucas")).map(|n| (format!("{n}.pak"), tight::EMPTY.to_string())).collect::<Vec<_>>();
        new.into_iter().map(|n| (n.clone(), Tight::source(&n).unwrap())).chain(beside).collect()
    }

    /// It as it is now, out of it as it was.
    pub fn anew(&self, name: &str, old: Box<dyn Read + Send>) -> Option<Box<dyn Read + Send>> {
        let Some(o) = self.all.iter().find(|o| o.name == name) else {
            return self.tight.as_ref()?.open(name, old);
        };
        let (new, room) = (o.new.clone(), self.room.0.clone());
        let film = move |i: usize| -> io::Result<Box<dyn Read + Send>> {
            let &(at, size, _) = new.get(&i).ok_or(io::ErrorKind::NotFound)?;
            let mut f = File::open(&room)?;
            f.seek(SeekFrom::Start(at))?;
            Ok(Box::new(f.take(size)))
        };
        let (files, sounds) = (o.sounds.clone(), self.sounds.clone());
        let sound = move |i: usize| {
            let (s, e) = (sounds.as_ref()?, files.get(&i)?);
            Some(Work::new(e.clone(), Some(s.table.of(&e.path)?), s.key, crate::shaders::workers()))
        };
        Some(Box::new(Anew::new(&o.archive, &o.plan, o.size, old, Box::new(film), Box::new(sound))))
    }

    /// By this name beside the archives the port knows that only one language is there (runtime/src/runtime/boot.c).
    pub fn mark(&self) -> Option<&'static str> {
        match self.voices {
            Voices::Both => None,
            Voices::English => Some("voices-en"),
            Voices::Japanese => Some("voices-ja"),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn both_voices_of_a_file() {
        let t = |p: &str| twin(p).unwrap();
        assert_eq!(t("xrd777/content/xrd777/cridata/stream/en/voice_dungeon.awb"), (true, "xrd777/content/xrd777/cridata/stream/voice_dungeon.awb".into()));
        assert_eq!(t("a/cridata/stream/astrea/movie/x.usm"), (false, "a/cridata/stream/astrea/en/movie/x.usm".into()));
        assert_eq!(t("a/cridata/stream/astrea/en/movie/x.usm").1, "a/cridata/stream/astrea/movie/x.usm");
        assert!(twin("engine/content/localization/engine/en/engine.locres").is_none());
    }
}
