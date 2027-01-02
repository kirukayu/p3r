//! The game's shaders for the first Switch's graphics chip: 32 thousand taken out of the dump, put into GLSL by the translator, changed where the port
//! has its own idea (port/recipes), compiled by uam, and written into one file under the marks the game knows them by.
//! The two tools are programs of their own, open source like this one, kept running and fed one shader after another.

use std::borrow::Cow;
use std::collections::{HashMap, HashSet};
use std::io::{BufRead, BufReader, BufWriter, Read, Write};
use std::path::{Path, PathBuf};
use std::process::{Child, ChildStdin, ChildStdout, Command, Stdio};
use std::sync::atomic::{AtomicBool, AtomicU64, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex, OnceLock};

use sha2::{Digest, Sha256};

use crate::dump::Random;
use crate::paks::{Paks, Wanted};
use crate::{Fail, Kind, Res, u32_at, u64_at};

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub enum Stage {
    Vertex = 0,
    Geometry = 3,
    Pixel = 4,
    Compute = 5,
}

impl Stage {
    fn word(self) -> &'static str {
        match self {
            Stage::Vertex => "vs",
            Stage::Geometry => "gs",
            Stage::Pixel => "ps",
            Stage::Compute => "cs",
        }
    }
}

pub struct Shader {
    pub key: u64,
    pub stage: Stage,
    control: Vec<u8>,
    code: Vec<u8>,
}

fn bad(m: impl Into<String>) -> Fail {
    Fail::damaged(&m.into())
}

/// The dump is right, each shader of it had its mark: it is the tools that do not get on, for want of memory or because something stops them.
fn tools_fail(m: String) -> Fail {
    Fail::new(Kind::System, m)
}

// --- out of the dump ---

/// Where each shader lies: archive and package, then places in it with the shaders' marks.
pub struct Index(Vec<(String, String, Vec<(u32, u64)>)>);

impl Index {
    pub fn read(text: &str) -> Res<Self> {
        let mut out: Vec<(String, String, Vec<(u32, u64)>)> = Vec::new();
        for l in text.lines().filter(|l| !l.starts_with('#')) {
            let wrong = || bad(format!("a line of the shaders' index is not understood: {l}"));
            if let Some(r) = l.strip_prefix("@ ") {
                let (a, p) = r.split_once(' ').ok_or_else(wrong)?;
                out.push((a.into(), p.into(), Vec::new()));
            } else {
                let (at, key) = l.split_once(' ').ok_or_else(wrong)?;
                let hit = (u32::from_str_radix(at, 16).map_err(|_| wrong())?, u64::from_str_radix(key, 16).map_err(|_| wrong())?);
                out.last_mut().ok_or_else(wrong)?.2.push(hit);
            }
        }
        Ok(Self(out))
    }

    /// What `collect` will read of the archives.
    pub fn want(&self, p: &Paks, w: &mut Wanted) {
        self.0.iter().for_each(|(_, path, _)| p.want(w, path));
    }

    pub fn len(&self) -> usize {
        self.0.iter().map(|p| p.2.len()).sum()
    }

    /// The packages it names.
    pub fn paths(&self) -> impl Iterator<Item = &str> {
        self.0.iter().filter(|p| !p.0.ends_with(".pak")).map(|p| p.1.as_str())
    }

    pub fn is_empty(&self) -> bool {
        self.0.is_empty()
    }
}

/// A shader record of the engine: a header, the machine code, the control section, a tail.
fn record(b: &[u8]) -> Option<(&[u8], &[u8])> {
    const MARK: [u8; 8] = [0x34, 0x12, 0x76, 0x98, 0xC9, 0, 0, 0];
    let k = b.windows(8).position(|w| w == MARK)?;
    if k < 12 || k + 0x48 > b.len() {
        return None;
    }
    let (control, code) = (u32_at(b, k - 4) as usize, u32_at(b, k + 0x44) as usize);
    let c = (k - 4).checked_sub(code).filter(|&c| c >= 4)?;
    (u32_at(b, c - 4) as usize == code && k + control <= b.len()).then(|| (&b[k..k + control], &b[c..c + code]))
}

fn stage_of(control: &[u8], code: &[u8]) -> Option<Stage> {
    if control.get(0x56) == Some(&5) {
        return Some(Stage::Compute);
    }
    let w = u32_at(code.get(..4)?, 0);
    match w >> 10 & 15 {
        1 => Some(Stage::Vertex),
        0 if w & 31 == 1 => Some(Stage::Vertex),
        4 => Some(Stage::Geometry),
        5 => Some(Stage::Pixel),
        _ => None,
    }
}

fn mark(control: &[u8], code: &[u8]) -> u64 {
    let h = Sha256::new().chain_update(&control[..0x30]).chain_update([0; 4]).chain_update(&control[0x34..0x48]).chain_update(code).finalize();
    u64::from_be_bytes(h[..8].try_into().unwrap())
}

/// The shader whose bytes begin at `at` in a package: its length in front, the size it unpacks to behind.
fn shader_at(b: &[u8], at: usize, key: u64) -> Res<Shader> {
    let wrong = || bad(format!("the shader {key:016x} is not where it should be"));
    let n = at.checked_sub(4).filter(|&a| a + 4 <= b.len()).map(|a| u32_at(b, a) as usize).ok_or_else(wrong)?;
    let raw = b.get(at..at + n).ok_or_else(wrong)?;
    let whole = if raw.starts_with(b"LSLG") {
        raw.to_vec()
    } else {
        let size = b.get(at + n..at + n + 4).map(|v| u32_at(v, 0) as usize).filter(|&s| s < 1 << 26).ok_or_else(wrong)?;
        lz4_flex::block::decompress(raw, size).map_err(|_| wrong())?
    };
    let (control, code) = record(&whole).ok_or_else(wrong)?;
    if mark(control, code) != key {
        return Err(wrong());
    }
    let stage = stage_of(control, code).ok_or_else(wrong)?;
    Ok(Shader { key, stage, control: control.to_vec(), code: code.to_vec() })
}

/// The engine's own shaders lie in a file of the older archive, which begins here (its own header first: sizes, then the blocks it is packed in).
const GLOBAL_AT: u64 = 18_646_368;

pub fn global(f: &Random) -> Res<Vec<u8>> {
    let wrong = || bad("the engine's shaders are not where they should be");
    let h = f.read_at(GLOBAL_AT, 53)?;
    let (raw, n) = (u64_at(&h, 16), u32_at(&h, 48) as usize);
    if u64_at(&h, 0) != 0 && u64_at(&h, 0) != GLOBAL_AT || u32_at(&h, 24) == 0 || n > 4096 || raw > 1 << 28 {
        return Err(wrong());
    }
    let list = f.read_at(GLOBAL_AT + 52, 16 * n)?;
    let mut out = Vec::with_capacity(raw as usize);
    for e in list.chunks_exact(16) {
        let (a, z) = (u64_at(e, 0), u64_at(e, 8));
        if z < a || z - a > 1 << 20 {
            return Err(wrong());
        }
        out.extend(crate::z::unpack(&f.read_at(GLOBAL_AT + a, (z - a) as usize)?, 1 << 20).ok_or_else(wrong)?);
    }
    if out.len() as u64 != raw {
        return Err(wrong());
    }
    Ok(out)
}

/// Every shader of the index, out of the player's dump: `old` is the older archive (`config::ARCHIVE`).
pub fn collect(old: &Random, paks: &Paks, index: &Index, mut tell: impl FnMut(usize) -> bool) -> Res<Vec<Shader>> {
    let mut out = Vec::with_capacity(index.len());
    for (archive, path, places) in &index.0 {
        let b = if archive.ends_with(".pak") { global(old)? } else { paks.asset(path)?.0 };
        for &(at, key) in places {
            out.push(shader_at(&b, at as usize, key)?);
        }
        if !tell(out.len()) {
            return Err(Fail::new(Kind::Stopped, "while the shaders were read"));
        }
    }
    Ok(out)
}

// --- the port's own ---

pub struct Recipe {
    pub key: u64,
    /// The module goes into a file of its own beside the pack, not into the pack.
    file: Option<String>,
    stage: Stage,
    base: Option<u64>,
    registers: u32,
    /// What it is bound to, as the pack keeps it.
    head: Vec<u8>,
    /// Names of the game's text that stand for others in the runs marked so.
    names: Vec<(String, String)>,
    lines: Vec<Line>,
}

enum Line {
    /// The first line, how many, and whether the names are changed.
    Copy(u32, u32, bool),
    Own(String),
}

/// The line with every whole word of the list changed for its other.
fn renamed(l: &str, names: &[(String, String)]) -> String {
    let word = |c: char| c.is_ascii_alphanumeric() || c == '_';
    let (mut out, mut rest) = (String::with_capacity(l.len() + 16), l);
    while let Some(a) = rest.find(word) {
        let n = rest[a..].find(|c| !word(c)).unwrap_or(rest.len() - a);
        let w = &rest[a..a + n];
        out.push_str(&rest[..a]);
        out.push_str(names.iter().find(|x| x.0 == w).map_or(w, |x| &x.1));
        rest = &rest[a + n..];
    }
    out + rest
}

pub fn recipes(text: &str) -> Res<Vec<Recipe>> {
    let mut out: Vec<Recipe> = Vec::new();
    for l in text.split('\n') {
        let wrong = || bad(format!("a line of a recipe is not understood: {}", &l[..l.len().min(80)]));
        if let Some(own) = l.strip_prefix('+') {
            out.last_mut().ok_or_else(wrong)?.lines.push(Line::Own(own.into()));
        } else if let Some(r) = l.strip_prefix("= ") {
            let w: Vec<&str> = r.split(' ').collect();
            let key = |s: &str| u64::from_str_radix(s, 16).map_err(|_| wrong());
            if w.len() < 4 {
                return Err(wrong());
            }
            let stage = match w[1] {
                "vert" => Stage::Vertex,
                "geom" => Stage::Geometry,
                "frag" => Stage::Pixel,
                "comp" => Stage::Compute,
                _ => return Err(wrong()),
            };
            let registers = if w.len() == 6 { w[5].parse().map_err(|_| wrong())? } else { 0 };
            let file = w[0].strip_prefix("file:").map(String::from);
            out.push(Recipe { key: if file.is_some() { 0 } else { key(w[0])? }, file, stage, base: if w[3] == "-" { None } else { Some(key(w[3])?) }, registers, head: Vec::new(), names: Vec::new(), lines: Vec::new() });
        } else if let Some(h) = l.strip_prefix(": ") {
            out.last_mut().ok_or_else(wrong)?.head = (0..h.len() / 2).map(|i| u8::from_str_radix(&h[2 * i..2 * i + 2], 16)).collect::<Result<_, _>>().map_err(|_| wrong())?;
        } else if let Some(n) = l.strip_prefix("~ ") {
            let (a, b) = n.split_once(' ').ok_or_else(wrong)?;
            out.last_mut().ok_or_else(wrong)?.names.push((a.into(), b.into()));
        } else if !l.is_empty() {
            let (run, other) = l.strip_suffix(" ~").map_or((l, false), |r| (r, true));
            let (a, n) = run.split_once(' ').ok_or_else(wrong)?;
            out.last_mut().ok_or_else(wrong)?.lines.push(Line::Copy(a.parse().map_err(|_| wrong())?, n.parse().map_err(|_| wrong())?, other));
        }
    }
    Ok(out)
}

impl Recipe {
    /// The shader's text: runs of the game's lines, lines of ours.
    fn text(&self, base: Option<&str>) -> Res<String> {
        let lines: Vec<&str> = base.unwrap_or("").split('\n').collect();
        let mut out: Vec<Cow<str>> = Vec::new();
        for l in &self.lines {
            match l {
                Line::Own(s) => out.push(s.into()),
                Line::Copy(a, n, other) => {
                    let run = lines.get(*a as usize..(*a + *n) as usize).ok_or_else(|| bad(format!("the recipe {:016x} asks for lines its base does not have", self.key)))?;
                    out.extend(run.iter().map(|l| if *other { renamed(l, &self.names).into() } else { Cow::from(*l) }));
                }
            }
        }
        Ok(out.join("\n"))
    }
}

// --- the two tools ---

pub struct Tools {
    pub translate: PathBuf,
    pub uam: PathBuf,
}

struct Server {
    child: Child,
    to: BufWriter<ChildStdin>,
    from: BufReader<ChildStdout>,
}

impl Drop for Server {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
    }
}

impl Server {
    fn start(p: &Path, args: &[&str]) -> Res<Self> {
        let mut c = Command::new(p);
        c.args(args).stdin(Stdio::piped()).stdout(Stdio::piped()).stderr(Stdio::null()).env("UAM_RA_RETRIES", "16");
        #[cfg(windows)]
        {
            use std::os::windows::process::CommandExt;
            // no window of its own, and whatever else the player does goes first
            c.creation_flags(0x0800_0000 | 0x0000_4000);
        }
        let mut child = c.spawn().map_err(|e| Fail::new(Kind::System, format!("{} does not start: {e}", p.file_name().unwrap_or_default().to_string_lossy())))?;
        let (to, from) = (child.stdin.take().unwrap(), child.stdout.take().unwrap());
        Ok(Self { child, to: BufWriter::with_capacity(1 << 16, to), from: BufReader::with_capacity(1 << 16, from) })
    }

    fn take(&mut self, n: usize) -> std::io::Result<Vec<u8>> {
        let mut b = vec![0; n];
        self.from.read_exact(&mut b)?;
        Ok(b)
    }

    fn compile(&mut self, stage: Stage, registers: u32, glsl: &[u8]) -> std::io::Result<Option<Vec<u8>>> {
        for v in [stage as u32, registers, glsl.len() as u32] {
            self.to.write_all(&v.to_le_bytes())?;
        }
        self.to.write_all(glsl)?;
        self.to.flush()?;
        let h = self.take(8)?;
        let m = self.take(u32_at(&h, 4) as usize)?;
        Ok((u32_at(&h, 0) == 0).then_some(m))
    }

    fn translate(&mut self, s: &Shader) -> std::io::Result<Result<(String, String), String>> {
        let c = &s.control;
        let code = &s.code[..(u32_at(c, 0x38) as usize).min(s.code.len())];
        let (a, z) = (u32_at(c, 0x40) as usize, u32_at(c, 0x44) as usize);
        let own = if a < z && z <= s.code.len() { &s.code[a..z] } else { &[][..] };
        let mut n = [0u32; 14];
        if s.stage == Stage::Compute {
            for k in 0..3 {
                n[1 + k] = u32_at(c, 0x58 + 4 * k);
            }
            (n[4], n[5]) = (u32_at(c, 0x64).div_ceil(16) * 16, u32_at(c, 0x68));
            let two = u16::from_le_bytes([c[0xBA], c[0xBB]]) as u32;
            n[6..].copy_from_slice(&[c[0xB1] as u32, c[0xB2] as u32, c[0xB3] as u32, two, c[0xA9] as u32 * 4, c[0xB4] as u32, c[0xB5] as u32, c[0xAA] as u32 * 4]);
        } else {
            n[0] = 25 + s.stage as u32;
        }
        let words: Vec<String> = n.iter().map(u32::to_string).collect();
        writeln!(self.to, "{} {} {} {}", s.stage.word(), words.join(" "), code.len(), own.len())?;
        self.to.write_all(code)?;
        self.to.write_all(own)?;
        self.to.flush()?;
        let mut l = String::new();
        self.from.read_line(&mut l)?;
        let w: Vec<&str> = l.trim_end().split(' ').collect();
        let size = |i: usize| w.get(i).and_then(|v| v.parse::<usize>().ok()).ok_or_else(|| std::io::Error::other("the translator has stopped"));
        let text = |b: Vec<u8>| String::from_utf8_lossy(&b).into_owned();
        if w[0] == "ok" {
            let (g, m) = (size(1)?, size(2)?);
            return Ok(Ok((text(self.take(g)?), text(self.take(m)?))));
        }
        let n = size(1)?;
        Ok(Err(text(self.take(n)?)))
    }
}

/// What a shader is bound to, from the translator's words to the pack's bytes (Ounce2NX's o2n_shpack.py, with the port's additions: textures and buffers
/// that the game reads through a table of its own, in constant bank 16).
fn head(stage: Stage, meta: &str) -> Vec<u8> {
    let (mut cb, mut sb, mut tx, mut im, mut c2) = (Vec::new(), Vec::new(), Vec::new(), Vec::new(), Vec::<(u8, u8, u16, u16)>::new());
    let mut pass = 0;
    let slot = |handle: i64, base: i64, limit: i64| Some(4 * handle - base).filter(|o| *o >= 0 && o % 8 == 0).map(|o| o / 8).filter(|s| *s < limit).map(|s| s as u8);
    // a handle made of two words of a bank: (kind, texture word, sampler word)
    let words = |handle: i64, bank: i64| -> Option<(u8, u16, u16)> {
        let h = handle as u32;
        let (o0, o1, kind) = (h & 0x3FFF, h >> 14 & 0x3FFF, h >> 28);
        let (t, s) = if bank < 0 { (2, 2) } else { (bank & 0xFFFF, if bank >> 16 != 0 { (bank >> 16) - 1 } else { bank & 0xFFFF }) };
        let end = match t {
            16 => 0x1_0000,
            2 => 0x968,
            _ => return None,
        };
        if kind > 3 || 4 * o0 + 4 > end {
            return None;
        }
        let k = kind as u8 | if t == 16 { 0x80 } else { 0 };
        match kind {
            0 => Some((k, 4 * o0 as u16, 0)),
            3 => Some((k, 4 * o0 as u16, o1 as u16)),
            _ if s != t || 4 * o1 + 4 > end => None,
            _ => Some((k, 4 * o0 as u16, 4 * o1 as u16)),
        }
    };
    for l in meta.lines() {
        let mut w = l.split(' ');
        let kind = w.next().unwrap_or("");
        let v: Vec<i64> = w.filter_map(|x| x.parse().ok()).collect();
        match (kind, &v[..]) {
            ("cb", &[b, s]) if (0..16).contains(&b) && (0..19).contains(&s) => cb.push((b as u8, s as u8)),
            ("sb", &[b, _, bank, off]) if (0..16).contains(&b) => {
                let base = [68, 132, 196, 260, 324, 196][stage as usize];
                let s = if bank == 16 && off >= 0 && off % 4 == 0 && off / 4 < 0x7F {
                    Some(0x80 | (off / 4) as u8)
                } else if bank != 0 {
                    None
                } else if stage == Stage::Compute && (132..base).contains(&off) {
                    ((off - 132) % 4 == 0).then(|| 0x40 | ((off - 132) / 4) as u8)
                } else {
                    Some(off - base).filter(|o| *o >= 0 && o % 4 == 0 && o / 4 < 16).map(|o| (o / 4) as u8)
                };
                if let Some(s) = s {
                    sb.push((b as u8, s));
                }
            }
            ("tx", &[b, handle, n, bank]) if n < 4096 => {
                let n = n.max(1);
                if let Some(s) = (bank < 0).then(|| slot(handle, 0x20, 32)).flatten() {
                    for i in (0..n).filter(|i| b + i < 32 && s as i64 + i < 32) {
                        tx.push(((b + i) as u8, s + i as u8));
                    }
                } else if let Some(s) = (bank < 0 && n <= 1 && b < 32).then(|| slot(handle, 0x120, 8)).flatten() {
                    tx.push((b as u8, 0x80 | s));
                } else if let Some((k, t, s)) = words(handle, bank) {
                    if k & 0x80 != 0 {
                        if n == 1 && b < 32 {
                            c2.push((b as u8, k, t, s));
                        }
                    } else if n == 1 || k == 0 {
                        for i in (0..n).filter(|i| b + i < 32 && t as i64 + 8 * i + 4 <= 0x968) {
                            c2.push(((b + i) as u8, k, t + 8 * i as u16, s));
                        }
                    }
                }
            }
            ("im", &[b, handle, _, bank]) => {
                if bank >= 0
                    && b < 8
                    && let Some((0x80, t, _)) = words(handle, bank)
                {
                    c2.push((b as u8, 0x80 | 0x40, t, 0));
                } else if let Some(s) = (bank < 0 && b < 8).then(|| slot(handle, 0x120, 8)).flatten() {
                    im.push((b as u8, s));
                }
            }
            ("gp", _) => pass = 1,
            _ => {}
        }
    }
    let mut out = vec![stage as u8, cb.len() as u8, tx.len() as u8, im.len() as u8, sb.len() as u8, pass, c2.len() as u8, 0];
    out.extend(cb.iter().chain(&tx).chain(&im).chain(&sb).flat_map(|p| [p.0, p.1]));
    for (b, k, t, s) in c2 {
        out.extend([b, k]);
        out.extend(t.to_le_bytes());
        out.extend(s.to_le_bytes());
    }
    out.resize(out.len().next_multiple_of(8), 0);
    out
}

// --- all of it ---

/// Shaders the game carries and never draws with, which the tools cannot do; the port has always been without them.
const LEFT_OUT: usize = 64;

pub struct Pack {
    /// Modules in files of their own: name, bytes.
    pub files: Vec<(String, Vec<u8>)>,
    pub shaders: usize,
    pub left_out: Vec<u64>,
    /// The finished file.
    pub bytes: Vec<u8>,
}

type Slot = Arc<OnceLock<Option<Vec<u8>>>>;

/// How many shaders are worked on at once: every thread but one, and no more than the memory carries.
pub fn workers() -> usize {
    std::thread::available_parallelism().map_or(4, |n| n.get()).saturating_sub(1).clamp(1, 16)
}

/// How long a shader takes, more or less: by its size, and a little for each. The large ones come first, so a count alone would creep and then run.
fn work_of(s: &Shader) -> u64 {
    s.code.len() as u64 + 1500
}

/// `tell` hears how many are done and what part of the work that is; false ends it.
pub fn build(tools: &Tools, shaders: &[Shader], own: &[Recipe], threads: usize, tell: &(dyn Fn(usize, f64) -> bool + Sync)) -> Res<Pack> {
    let first: u64 = shaders.iter().map(work_of).sum();
    // our own need no translating: a sixteenth of the time all together
    let each = first / 15 / (own.len() as u64).max(1);
    let (whole, worked) = ((first + each * own.len() as u64).max(1), AtomicU64::new(0));
    let replaced: HashSet<u64> = own.iter().filter(|r| r.file.is_none()).map(|r| r.key).collect();
    let files: Mutex<Vec<(String, Vec<u8>)>> = Mutex::default();
    let bases: HashSet<u64> = own.iter().filter_map(|r| r.base).collect();
    let texts: Mutex<HashMap<u64, Arc<String>>> = Mutex::default();
    let same: Mutex<HashMap<[u8; 32], Slot>> = Mutex::default();
    let entries: Mutex<Vec<(u64, Vec<u8>)>> = Mutex::new(Vec::with_capacity(shaders.len() + own.len()));
    let (missed, stop, done) = (Mutex::new(Vec::new()), AtomicBool::new(false), AtomicUsize::new(0));
    let trouble: Mutex<Option<Fail>> = Mutex::default();
    let next = AtomicUsize::new(0);
    // long ones first, so the last thread does not work alone at the end
    let mut order: Vec<usize> = (0..shaders.len()).collect();
    order.sort_by_key(|&i| std::cmp::Reverse(shaders[i].code.len()));

    /// The same text is compiled once, whoever comes first.
    fn compiled(same: &Mutex<HashMap<[u8; 32], Slot>>, uam: &mut Option<Server>, tools: &Tools, stage: Stage, registers: u32, glsl: &str) -> Res<Option<Vec<u8>>> {
        let id: [u8; 32] = Sha256::new_with_prefix([stage as u8, registers as u8]).chain_update(glsl).finalize().into();
        let slot = same.lock().unwrap().entry(id).or_default().clone();
        let mut fail = None;
        let m = slot
            .get_or_init(|| {
                for _ in 0..2 {
                    if uam.is_none() {
                        match Server::start(&tools.uam, &["--serve"]) {
                            Ok(s) => *uam = Some(s),
                            Err(e) => {
                                fail = Some(e);
                                return None;
                            }
                        }
                    }
                    match uam.as_mut().unwrap().compile(stage, registers, glsl.as_bytes()) {
                        Ok(m) => return m,
                        // it fell over: a new one, once more
                        Err(_) => *uam = None,
                    }
                }
                None
            })
            .clone();
        fail.map_or(Ok(m), Err)
    }

    // a piece of work says how much it was; None: there is no more
    let run = |work: &(dyn Fn(&mut Option<Server>, &mut Option<Server>) -> Res<Option<u64>> + Sync)| {
        std::thread::scope(|s| {
            for _ in 0..threads {
                s.spawn(|| {
                    let (mut translate, mut uam) = (None, None);
                    while !stop.load(Ordering::Relaxed) {
                        match work(&mut translate, &mut uam) {
                            Ok(Some(w)) => {
                                let n = done.fetch_add(1, Ordering::Relaxed) + 1;
                                let part = (worked.fetch_add(w, Ordering::Relaxed) + w) as f64 / whole as f64;
                                if !tell(n, part.min(1.0)) {
                                    stop.store(true, Ordering::Relaxed);
                                    trouble.lock().unwrap().get_or_insert(Fail::new(Kind::Stopped, "while the shaders were made"));
                                }
                            }
                            Ok(None) => break,
                            Err(e) => {
                                stop.store(true, Ordering::Relaxed);
                                trouble.lock().unwrap().get_or_insert(e);
                            }
                        }
                    }
                });
            }
        });
        trouble.lock().unwrap().take().map_or(Ok(()), Err)
    };

    run(&|translate, uam| {
        let Some(&i) = order.get(next.fetch_add(1, Ordering::Relaxed)) else { return Ok(None) };
        let s = &shaders[i];
        let took = Ok(Some(work_of(s)));
        let mut answer = None;
        for _ in 0..2 {
            if translate.is_none() {
                *translate = Some(Server::start(&tools.translate, &[])?);
            }
            match translate.as_mut().unwrap().translate(s) {
                Ok(a) => {
                    answer = Some(a);
                    break;
                }
                Err(_) => *translate = None,
            }
        }
        let Some(Ok((glsl, meta))) = answer else {
            if !replaced.contains(&s.key) {
                missed.lock().unwrap().push(s.key);
            }
            return took;
        };
        if !replaced.contains(&s.key) {
            match compiled(&same, uam, tools, s.stage, 0, &glsl)? {
                Some(m) => entries.lock().unwrap().push((s.key, [head(s.stage, &meta), m].concat())),
                None => missed.lock().unwrap().push(s.key),
            }
        }
        if bases.contains(&s.key) {
            texts.lock().unwrap().insert(s.key, Arc::new(glsl));
        }
        took
    })?;

    next.store(0, Ordering::Relaxed);
    run(&|_, uam| {
        let Some(r) = own.get(next.fetch_add(1, Ordering::Relaxed)) else { return Ok(None) };
        let base = match r.base {
            Some(k) => Some(texts.lock().unwrap().get(&k).cloned().ok_or_else(|| tools_fail(format!("the base of the recipe {:016x} was not made", r.key)))?),
            None => None,
        };
        let glsl = r.text(base.as_deref().map(|s| s.as_str()))?;
        let m = compiled(&same, uam, tools, r.stage, r.registers, &glsl)?.ok_or_else(|| tools_fail(format!("the recipe {:016x} does not compile", r.key)))?;
        match &r.file {
            Some(n) => files.lock().unwrap().push((n.clone(), m)),
            None => entries.lock().unwrap().push((r.key, [&r.head[..], &m].concat())),
        }
        Ok(Some(each))
    })?;

    let left_out = missed.into_inner().unwrap();
    if left_out.len() > LEFT_OUT {
        return Err(tools_fail(format!("{} shaders could not be made, the first {:016x}", left_out.len(), left_out[0])));
    }
    let mut e = entries.into_inner().unwrap();
    e.sort_unstable_by_key(|e| e.0);
    Ok(Pack { files: files.into_inner().unwrap(), shaders: e.len(), left_out, bytes: file(&e) })
}

/// Offset of the module behind what it is bound to.
fn module_at(e: &[u8]) -> usize {
    (8 + 2 * (e[1] as usize + e[2] as usize + e[3] as usize + e[4] as usize) + 6 * e[6] as usize).next_multiple_of(8)
}

/// The pack: a head, an index sorted by mark, the entries.
fn file(entries: &[(u64, Vec<u8>)]) -> Vec<u8> {
    // the most working memory a graphics shader of the pack asks for: the runtime sets the card up with it
    let scratch = entries
        .iter()
        .filter(|e| e.1[0] != Stage::Compute as u8)
        .map(|e| {
            let m = &e.1[module_at(&e.1)..];
            u32_at(m, u32_at(m, 16) as usize + 20)
        })
        .max()
        .unwrap_or(0);
    let mut out = b"O2NSHPK1".to_vec();
    out.extend((entries.len() as u32).to_le_bytes());
    out.extend((0x8000_0000 | scratch).to_le_bytes());
    let mut at = 16 + 16 * entries.len();
    for (k, b) in entries {
        at = at.next_multiple_of(8);
        out.extend(k.to_le_bytes());
        out.extend((at as u32).to_le_bytes());
        out.extend((b.len() as u32).to_le_bytes());
        at += b.len();
    }
    for (_, b) in entries {
        out.resize(out.len().next_multiple_of(8), 0);
        out.extend(b);
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A tool that ends at once, whatever it is asked: not the dump's fault.
    #[cfg(unix)]
    #[test]
    fn a_tool_that_falls_over() {
        let tools = Tools { translate: "/usr/bin/true".into(), uam: "/usr/bin/true".into() };
        let own = recipes("= 00000000000000aa frag own -\n+x\n").unwrap();
        assert_eq!(build(&tools, &[], &own, 2, &|_, _| true).err().unwrap().kind, Kind::System);
        let shader = |key| Shader { key, stage: Stage::Pixel, control: vec![0; 0xC9], code: vec![0; 64] };
        let some: Vec<Shader> = (0..65).map(shader).collect();
        assert_eq!(build(&tools, &some, &[], 2, &|_, _| true).err().unwrap().kind, Kind::System);
        // as few as that are passed over: what lacks them is told by its checksum
        assert_eq!(build(&tools, &some[..64], &[], 2, &|_, _| true).unwrap().left_out.len(), 64);
    }

    /// Where both tools are built (GitHub, before a release): a pack of shaders put together at random, by several threads, is the same on every computer.
    #[test]
    fn the_same_on_every_computer() {
        let top = Path::new(env!("CARGO_MANIFEST_DIR")).join("..");
        let tool = |n: &str| top.join("bin").join(format!("{n}{}", std::env::consts::EXE_SUFFIX));
        let tools = Tools { translate: tool("translate"), uam: tool("uam") };
        if !tools.translate.is_file() || !tools.uam.is_file() {
            return;
        }
        let words: Vec<u8> = std::fs::read_to_string(top.join("tests/shaders.txt")).unwrap().lines().flat_map(|l| u128::from_str_radix(l, 16).unwrap().to_le_bytes()).collect();
        // the head of a pixel shader with eight colours, and the word it ends with
        let head: Vec<u8> = [2 | 3 << 5 | 5 << 10, 0, 0, 0, 0, 0].into_iter().chain([0xAAAA_AAAA; 8]).chain([0, 0, 0, 0, u32::MAX]).chain([0; 13]).flat_map(u32::to_le_bytes).collect();
        let some: Vec<Shader> = (0..200)
            .map(|k| {
                let code = [&head[..], &words[k * 256..(k + 1) * 256], &(0x794Du128 | 7 << 87).to_le_bytes()].concat();
                let mut control = vec![0; 0xC9];
                control[0x38..0x3C].copy_from_slice(&(code.len() as u32).to_le_bytes());
                Shader { key: k as u64, stage: Stage::Pixel, control, code }
            })
            .collect();
        let p = build(&tools, &some, &[], 4, &|_, _| true).unwrap();
        assert_eq!((p.shaders, format!("{:x?}", &Sha256::digest(&p.bytes)[..8])), (197, "[30, 39, fa, d2, e9, 5a, 15, 1c]".into()));
    }

    #[test]
    fn a_recipe_says_what_is_new() {
        let r = recipes("= 00000000000000aa frag from 00000000000000bb registers 56\n: 0401\n~ out_attr0 mine\n0 1\n+new;\n1 2 ~\n\n= file:a/b.dksh vert from -\n+x\n").unwrap();
        assert_eq!((r[0].key, r[0].base, r[0].registers, &r[0].head[..]), (0xaa, Some(0xbb), 56, &[4u8, 1][..]));
        assert_eq!(r[0].text(Some("out_attr0\nout_attr0.x = out_attr01 + (out_attr0.y);\n\nrest")).unwrap(), "out_attr0\nnew;\nmine.x = out_attr01 + (mine.y);\n");
        assert!(r[0].text(Some("one line")).is_err());
        assert_eq!((r[1].file.as_deref(), r[1].base, r[1].text(None).unwrap().as_str()), (Some("a/b.dksh"), None, "x"));
        assert!(recipes("1 2").is_err() && recipes("= x").is_err() && recipes("= 1 blue from 2").is_err());
    }
}
