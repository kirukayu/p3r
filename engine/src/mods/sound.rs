//! Sounds that a mod puts in the place of the game's. On a PC a program hands them out (Ryo, by RyoTune) by the names of folders and by notes beside the
//! files; here that is settled beforehand, and the port gets all the sounds in one file and a list of what each is for (runtime/src/runtime/sound.c).

use std::collections::BTreeMap;
use std::io::{Read, Seek, SeekFrom};
use std::path::PathBuf;
use std::sync::Mutex;

use super::Wrong;
use super::pack::{Body, Heap};
use crate::u32_at;

/// A sound that has come, and where it lies for the time being.
struct Sound {
    at: u64,
    size: u64,
    kind: &'static str,
    channels: u32,
    rate: u32,
    samples: u64,
    loops: bool,
}

pub struct Sounds {
    heap: Mutex<Heap>,
    all: Mutex<BTreeMap<usize, Sound>>,
}

pub fn is_sound(name: &str) -> bool {
    let n = name.to_ascii_lowercase();
    [".hca", ".adx", ".wav"].iter().any(|e| n.ends_with(e))
}

fn two(b: &[u8], at: usize) -> u32 {
    u16::from_be_bytes([b[at], b[at + 1]]) as u32
}

fn four(b: &[u8], at: usize) -> u32 {
    u32_at(b, at).swap_bytes()
}

/// What its own head says of a sound. None: not one the console's game has a voice for.
fn head(b: &[u8]) -> Option<Sound> {
    let mut s = Sound { at: 0, size: b.len() as u64, kind: "hca", channels: 0, rate: 0, samples: 0, loops: false };
    if b.len() >= 32 && u32_at(b, 0) & 0x7F7F_7F7F == u32::from_le_bytes(*b"HCA\0") {
        // parts with names of four letters, the highest bit of each set where the sound is locked
        let long = (two(b, 6) as usize).min(b.len());
        let mut at = 8;
        while at + 16 <= long {
            let name = (u32_at(b, at) & 0x7F7F_7F7F).to_le_bytes();
            at += match &name {
                b"fmt\0" => {
                    s.channels = b[at + 4] as u32;
                    s.rate = four(b, at + 4) & 0xFF_FFFF;
                    s.samples = (four(b, at + 8) as u64 * 1024).saturating_sub(two(b, at + 12) as u64 + two(b, at + 14) as u64);
                    16
                }
                b"comp" => 16,
                b"dec\0" => 12,
                b"vbr\0" => 8,
                b"ath\0" => 6,
                b"loop" => {
                    s.loops = true;
                    16
                }
                b"ciph" => 6,
                b"rva\0" => 8,
                _ => break,
            };
        }
    } else if b.len() >= 0x40 && b[0] == 0x80 && b[1] == 0 {
        (s.kind, s.channels, s.rate, s.samples) = ("adx", b[7] as u32, four(b, 8), four(b, 12) as u64);
        let at = match b[0x12] {
            3 => 0x14,
            4 => 0x20,
            _ => return Some(s).filter(fits),
        };
        s.loops = four(b, at + 4) != 0;
    }
    Some(s).filter(fits)
}

fn fits(s: &Sound) -> bool {
    (1..=2).contains(&s.channels) && (1..=48000).contains(&s.rate) && s.samples > 0
}

/// What a note says, or a folder's name; one farther in over one farther out.
#[derive(Clone, Default)]
struct Say {
    sheet: Option<String>,
    cue: Option<String>,
    volume: Option<String>,
    kinds: Option<String>,
    player: Option<String>,
    in_turn: Option<bool>,
    on: Option<bool>,
    shared: Option<String>,
    /// The game has its voices twice under the same names; a mod's folder EN or JP is for one of them.
    words: &'static str,
    /// The numbers are those of songs.
    song: bool,
}

impl Say {
    /// "name: what" on each line, a list in brackets or line by line.
    fn hear(&mut self, note: &str) {
        let all = notes(note);
        let get = |k: &str| all.iter().find(|n| n.0 == k).map(|n| n.1.clone()).filter(|v| !v.is_empty() && v != "null" && v != "~");
        let over = |to: &mut Option<String>, k: &str| {
            if let Some(v) = get(k) {
                *to = Some(v);
            }
        };
        over(&mut self.sheet, "acb_name");
        over(&mut self.cue, "cue_name");
        over(&mut self.volume, "volume");
        over(&mut self.kinds, "category_ids");
        over(&mut self.player, "player_id");
        over(&mut self.shared, "shared_container_id");
        self.in_turn = get("playback_mode").map(|v| v.eq_ignore_ascii_case("sequential")).or(self.in_turn);
        self.on = get("is_enabled").map(|v| !v.eq_ignore_ascii_case("false")).or(self.on);
    }
}

/// The lines of a note: a name and what stands behind it, without quotes and remarks; a list as "1,2,3".
pub fn notes(s: &str) -> Vec<(String, String)> {
    let mut out: Vec<(String, String)> = Vec::new();
    for l in s.trim_start_matches('\u{FEFF}').lines() {
        let l = l.split(" #").next().unwrap_or("").trim_end();
        let t = l.trim_start();
        if t.starts_with('#') {
            continue;
        }
        if let Some(v) = t.strip_prefix("- ") {
            if let Some(last) = out.last_mut() {
                last.1 += if last.1.is_empty() { "" } else { "," };
                last.1 += v.trim().trim_matches(['"', '\'']);
            }
            continue;
        }
        let Some((k, v)) = t.split_once(':') else { continue };
        let v = v.trim().trim_matches(['[', ']']).split(',').map(|p| p.trim().trim_matches(['"', '\''])).collect::<Vec<_>>().join(",");
        out.push((k.trim().trim_matches(['"', '\'']).to_ascii_lowercase(), v));
    }
    out
}

/// Several sounds for one thing the game asks for: one of them is played.
struct Group {
    shared: Option<String>,
    in_turn: bool,
    on: bool,
    all: Vec<(usize, Say)>,
}

/// All sounds of a mod by what they are for: sheet and cue in small letters; what was said last counts.
#[derive(Default)]
struct Order {
    said: BTreeMap<(String, String), (String, Vec<Group>)>,
    /// So many folders have been handed over: what comes out of one is no group with what came out of it before.
    turn: usize,
}

/// What a script has played: for which cue, a file of the mod's or nothing at all, and the theme it belongs to (0: none).
pub struct Theme {
    pub cue: String,
    pub song: Option<usize>,
    pub theme: u16,
}

/// The files below a folder: the rest of the path, and their number in the mod.
type Below<'a> = Vec<(&'a str, usize)>;

impl Order {
    /// One folder, and then those in it, by the alphabet. `first`: it is the one that was handed over.
    fn folder(&mut self, name: &str, all: &Below, note: &dyn Fn(usize) -> Option<String>, say: &Say, first: bool) {
        let mut say = say.clone();
        let here = |n: &str| all.iter().find(|f| f.0.eq_ignore_ascii_case(n)).and_then(|f| note(f.1));
        if let Some(n) = here("config.yaml") {
            say.hear(&n);
        }
        let last = name.trim_end_matches('/').rsplit('/').next().unwrap_or("");
        if let Some((stem, end)) = last.rsplit_once('.').filter(|e| !e.1.is_empty()) {
            say.shared = Some(format!("{} {name}", self.turn));
            match end.to_ascii_lowercase().as_str() {
                "acb" => say.sheet = Some(stem.into()),
                "cue" => say.cue = Some(stem.into()),
                _ => {}
            }
        }
        let mut files: Vec<_> = all.iter().filter(|f| !f.0.contains('/') && is_sound(f.0)).collect();
        files.sort_by_key(|f| f.0.to_lowercase());
        for (file, i) in files {
            let mut say = say.clone();
            let stem = &file[..file.len() - 4];
            if let Some(n) = here(&format!("{stem}.yaml")) {
                say.hear(&n);
            }
            self.sound(*i, stem, say);
        }
        let mut inner: BTreeMap<String, (&str, Below)> = BTreeMap::new();
        for (path, i) in all {
            if let Some((d, rest)) = path.split_once('/') {
                inner.entry(d.to_lowercase()).or_insert_with(|| (d, Vec::new())).1.push((rest, *i));
            }
        }
        for (d, all) in inner.into_values() {
            let words = match d.to_ascii_lowercase().as_str() {
                "en" if first => "@en",
                "jp" if first => "@jp",
                _ => say.words,
            };
            self.folder(&format!("{name}{d}/"), &all, note, &Say { words, ..say.clone() }, false);
        }
    }

    fn sound(&mut self, i: usize, stem: &str, say: Say) {
        // a number in front is the game's own number of a piece
        let cue = say.cue.clone().unwrap_or_else(|| match stem.split('_').next().and_then(|n| n.parse::<i32>().ok()) {
            Some(n) if say.song => format!("link_{n:02}"),
            Some(n) => n.to_string(),
            None => stem.to_string(),
        });
        let sheet = say.sheet.clone().unwrap_or_else(|| "bgm".into()).to_lowercase() + say.words;
        let groups = &mut self.said.entry((sheet, cue.to_lowercase())).or_insert_with(|| (cue, Vec::new())).1;
        let same = say.shared.is_some().then(|| groups.iter().position(|g| g.shared == say.shared)).flatten();
        let k = same.unwrap_or_else(|| {
            groups.push(Group { shared: say.shared.clone(), in_turn: say.in_turn.unwrap_or(false), on: say.on.unwrap_or(true), all: Vec::new() });
            groups.len() - 1
        });
        groups[k].all.push((i, say));
    }
}

/// What the two files are called in a mod's folder, and how the list begins.
pub const LIST: &str = "sound.txt";
pub const HEAP: &str = "sound.bin";
const FIRST: &str = "sound 1\n";

impl Sounds {
    pub fn new(room: PathBuf) -> Self {
        Self { heap: Mutex::new(Heap::new(room)), all: Mutex::default() }
    }

    /// One that has come. False: the console's game could not play it.
    pub fn add(&self, i: usize, b: &[u8]) -> Result<bool, Wrong> {
        let Some(mut s) = head(b) else { return Ok(false) };
        let mut h = self.heap.lock().unwrap_or_else(|e| e.into_inner());
        s.at = h.end();
        h.add(b)?;
        drop(h);
        self.all.lock().unwrap_or_else(|e| e.into_inner()).insert(i, s);
        Ok(true)
    }

    /// The list and the sounds it names, each at a multiple of 4096. `roots`: the folders of sounds, each with '/' at its end, a later one over an earlier.
    pub fn files(self, names: &[&str], roots: &[String], themes: &[Theme], note: &dyn Fn(usize) -> Option<String>, room: PathBuf) -> Result<Option<(String, Body)>, Wrong> {
        let all = self.all.into_inner().unwrap_or_else(|e| e.into_inner());
        if all.is_empty() && themes.is_empty() {
            return Ok(None);
        }
        let mut order = Order::default();
        for r in roots {
            let below: Below = names.iter().enumerate().filter(|n| n.1.len() > r.len() && n.1.is_char_boundary(r.len()) && n.1[..r.len()].eq_ignore_ascii_case(r)).map(|(i, n)| (&n[r.len()..], i)).collect();
            order.turn += 1;
            // (as it is written in the mod)
            let own = below.first().map_or(r.as_str(), |b| &names[b.1][..r.len()]);
            order.folder(own, &below, note, &Say { song: own.to_lowercase().ends_with("bgme/p3r/"), ..Say::default() }, true);
        }
        let from = self.heap.into_inner().unwrap_or_else(|e| e.into_inner()).body()?;
        let mut file = match &from {
            Body::File(p, _) => Some(std::fs::File::open(p).map_err(|_| Wrong::Full)?),
            Body::Bytes(_) => None,
        };
        let mut read = |s: &Sound| -> Result<Vec<u8>, Wrong> {
            match (&from, &mut file) {
                (Body::Bytes(b), _) => Ok(b[s.at as usize..(s.at + s.size) as usize].to_vec()),
                (_, Some(f)) => {
                    let mut b = vec![0; s.size as usize];
                    f.seek(SeekFrom::Start(s.at)).and_then(|_| f.read_exact(&mut b)).map_err(|_| Wrong::Full)?;
                    Ok(b)
                }
                _ => Err(Wrong::Full),
            }
        };
        let (mut heap, mut list, mut laid) = (Heap::new(room), FIRST.to_string(), BTreeMap::new());
        let short = |s: &str| (1..64).contains(&s.len()) && !s.contains(['\t', '\n', '\r']);
        let number = |v: &Option<String>| v.as_deref().and_then(|v| v.parse::<f32>().ok()).filter(|v| v.is_finite() && *v >= 0.0);
        let mut lay = |i: usize, s: &Sound| -> Result<u64, Wrong> {
            if let Some(at) = laid.get(&i) {
                return Ok(*at);
            }
            heap.even(4096)?;
            let at = heap.end();
            heap.add(&read(s)?)?;
            laid.insert(i, at);
            Ok(at)
        };
        for ((sheet, _), (cue, groups)) in &order.said {
            let Some(g) = groups.iter().rev().find(|g| g.on).filter(|_| short(sheet) && short(cue)) else { continue };
            for (i, say) in &g.all {
                let Some(s) = all.get(i) else { continue };
                let at = lay(*i, s)?;
                let line = [
                    sheet.clone(),
                    cue.clone(),
                    at.to_string(),
                    s.size.to_string(),
                    s.kind.to_string(),
                    s.channels.to_string(),
                    s.rate.to_string(),
                    s.samples.to_string(),
                    (s.loops as u8).to_string(),
                    number(&say.volume).unwrap_or(0.15).to_string(),
                    say.kinds.clone().filter(|k| k.split(',').all(|n| n.parse::<u16>().is_ok())).unwrap_or_else(|| "-".into()),
                    if g.in_turn { "turn" } else { "random" }.to_string(),
                    say.player.clone().filter(|p| p.parse::<u32>().is_ok()).unwrap_or_else(|| "-".into()),
                ];
                list += &(line.join("\t") + "\n");
            }
        }
        // (a cue that a folder hands out a sound for is that folder's)
        let mut silent = false;
        for t in themes.iter().filter(|t| short(&t.cue) && !order.said.contains_key(&("bgm".into(), t.cue.to_lowercase()))) {
            let Some(i) = t.song else {
                silent = true;
                list += &format!("bgm\t{}\t0\t0\tnone\t1\t48000\t1\t0\t0\t-\trandom\t-\t{}\n", t.cue, t.theme);
                continue;
            };
            let Some(s) = all.get(&i) else { continue };
            let mut say = Say::default();
            let beside = names[i][..names[i].len() - 4].to_string() + ".yaml";
            if let Some(n) = names.iter().position(|n| n.eq_ignore_ascii_case(&beside)).and_then(note) {
                say.hear(&n);
            }
            let (at, volume) = (lay(i, s)?, number(&say.volume).unwrap_or(0.15));
            list += &format!("bgm\t{}\t{at}\t{}\t{}\t{}\t{}\t{}\t{}\t{volume}\t-\trandom\t-\t{}\n", t.cue, s.size, s.kind, s.channels, s.rate, s.samples, s.loops as u8, t.theme);
        }
        if let Body::File(p, _) = &from {
            drop(file);
            let _ = std::fs::remove_file(p);
        }
        if laid.is_empty() && !silent { Ok(None) } else { Ok(Some((list, heap.body()?))) }
    }
}

#[cfg(test)]
pub mod tests {
    use super::*;

    pub fn hca(frames: u32, loops: bool) -> Vec<u8> {
        let mut b = b"HCA\0\x02\0\0\x40fmt\0".to_vec();
        b.extend((2u32 << 24 | 44100).to_be_bytes());
        b.extend(frames.to_be_bytes());
        b.extend([0, 128, 0, 72]);
        b.extend(b"comp");
        b.extend([0; 12]);
        if loops {
            b.extend(b"loop");
            b.extend([0; 12]);
        }
        b.resize(0x40, 0);
        b.extend([frames as u8; 100]);
        b
    }

    #[test]
    fn the_last_word_on_a_piece_counts() {
        let d = std::env::temp_dir().join(format!("p3r-sound-{}", std::process::id()));
        let files: Vec<(&str, Vec<u8>)> = vec![
            ("Ryo/P3R/link_25.hca", hca(3, false)),
            ("Ryo/P3R/link_25.yaml", b"volume: 0.25\ncategory_ids: [0, 13, 21] # three".to_vec()),
            ("Ryo/P3R/12_something.hca", hca(4, true)),
            ("Ryo/P3R/EN/config.yaml", b"\xEF\xBB\xBFacb_name: \"Voice_One\"\r\nplayer_id: -1\r\nvolume: 1\r\n".to_vec()),
            ("Ryo/P3R/EN/a_1.hca", hca(5, false)),
            ("Ryo/P3R/jp/Voice_One.acb/a_1.hca", hca(11, false)),
            ("Night/EN/link_25.cue/en/c.hca", hca(12, false)),
            ("Night/LINK_97.cue/b.hca", hca(6, false)),
            ("Night/LINK_97.cue/a.hca", hca(7, false)),
            ("Night/link_25.hca", hca(8, false)),
            ("Night/off.hca", hca(9, false)),
            ("Night/off.yaml", b"is_enabled: false".to_vec()),
            ("Night/bad.hca", b"not a sound".to_vec()),
            ("Night/more/Voice_One.acb/a_1.cue/x.hca", hca(10, false)),
            ("Night/more/Voice_One.acb/a_1.cue/config.yaml", b"playback_mode: Sequential\nplayer_id: 3\ncategory_ids:\n  - 2\n  - 9\n".to_vec()),
        ];
        let s = Sounds::new(d.join("a"));
        let came: Vec<bool> = files.iter().enumerate().filter(|f| is_sound(f.1.0)).map(|(i, f)| s.add(i, &f.1).unwrap()).collect();
        assert_eq!(came.iter().filter(|c| !**c).count(), 1);
        let names: Vec<&str> = files.iter().map(|f| f.0).collect();
        let note = |i: usize| Some(String::from_utf8_lossy(&files[i].1).into_owned());
        let (list, heap) = s.files(&names, &["ryo/p3r/".into(), "night/link_97.cue/".into(), "night/".into()], &[], &note, d.join("b")).unwrap().unwrap();
        let heap = heap.bytes().unwrap();
        let lines: Vec<Vec<&str>> = list.lines().skip(1).map(|l| l.split('\t').collect()).collect();
        assert!(list.starts_with("sound 1\n") && lines.iter().all(|l| l.len() == 13));
        let told: Vec<(&str, &str, &str, &str, &str, &str, &str)> = lines.iter().map(|l| (l[0], l[1], l[7], l[8], l[9], l[10], l[11])).collect();
        assert_eq!(
            told,
            [
                ("bgm", "12", "3896", "1", "0.15", "-", "random"),
                ("bgm", "link_25", "7992", "0", "0.15", "-", "random"),
                ("bgm", "LINK_97", "6968", "0", "0.15", "-", "random"),
                ("bgm", "LINK_97", "5944", "0", "0.15", "-", "random"),
                ("bgm@en", "link_25", "12088", "0", "0.15", "-", "random"),
                ("voice_one", "a_1", "10040", "0", "0.15", "2,9", "turn"),
                ("voice_one@en", "a_1", "4920", "0", "1", "-", "random"),
                ("voice_one@jp", "a_1", "11064", "0", "0.15", "-", "random"),
            ]
        );
        assert_eq!((lines[5][12], lines[6][12]), ("3", "-"));
        for l in &lines {
            let (at, n): (usize, usize) = (l[2].parse().unwrap(), l[3].parse().unwrap());
            assert!(at % 4096 == 0 && heap[at..at + 4] == *b"HCA\0" && heap[at + n - 1] as u64 * 1024 - 200 == l[7].parse::<u64>().unwrap());
        }
        let _ = std::fs::remove_dir_all(&d);
    }

    #[test]
    fn a_sound_tells_what_it_is() {
        let mut locked = hca(100, true);
        for k in [0, 8, 24, 40] {
            locked[k..k + 4].iter_mut().filter(|c| **c != 0).for_each(|c| *c |= 0x80);
        }
        let s = head(&locked).unwrap();
        assert_eq!((s.kind, s.channels, s.rate, s.samples, s.loops), ("hca", 2, 44100, 102_200, true));
        let mut a = vec![0x80, 0, 0, 0x3C, 3, 18, 4, 1, 0, 0, 0xBB, 0x80, 0, 1, 0, 0, 1, 0xF4, 4, 0];
        a.resize(0x60, 0);
        a[0x27] = 1;
        let s = head(&a).unwrap();
        assert_eq!((s.kind, s.channels, s.rate, s.samples, s.loops), ("adx", 1, 48000, 65536, true));
        a[7] = 6;
        assert!(head(&a).is_none() && head(b"RIFF").is_none());
    }
}
