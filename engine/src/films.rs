//! The game's films, packed anew. They are 8.5 of its 23 GB, most of them at 18 Mbit/s whatever there is to see. Scenes that need so much stay as they are, to
//! the byte. The others are unpacked and packed again at one even quality (read by OpenH264, written by x264), smaller and the same to the eye. All stays at its
//! place and time in the film, and the sound goes as it is. The same dump gives the same bytes on every computer: no clock, no count of threads and no kind of processor has a say in them.

use std::collections::BTreeMap;
use std::ffi::{c_int, c_void};
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::ptr::null_mut;
use std::sync::mpsc::sync_channel;
use std::sync::{Condvar, Mutex};

unsafe extern "C" {
    // engine/openh264/films.cpp
    fn films_eye() -> *mut c_void;
    fn films_eye_gone(eye: *mut c_void);
    fn films_see(eye: *mut c_void, b: *const u8, n: c_int, planes: *mut *mut u8, shape: *mut c_int) -> c_int;
    // engine/x264/films.c
    fn films_write(pictures: *const u8, n: c_int, w: c_int, h: c_int, alone: *const u8, quality: c_int, quick: c_int, out: *mut u8, room: c_int, sizes: *mut c_int) -> c_int;
}

/// How close the new pictures stay to the old ones: x264's measure in tenths, less is closer. On the Switch's own screen (1280x720) they are a fifth of one step of 255 apart, on average.
const CLOSE: c_int = 133;
/// Only films that have more than this to a picture are packed anew, in bytes: those that were given 18 Mbit/s whatever there is to see. The others, drawn films of 5 Mbit/s, are tight already.
const WIDE: u64 = 40_000;
/// Pictures that one pair of hands takes at a time, or as many more as it takes to the next one that stands for itself.
const RUN: usize = 24;
/// A film has to become smaller by more than this to be worth it, in hundredths.
const WORTH: u64 = 85;
/// A run that its maker had to write down as coarse as this stays as it is, to the byte: it would hardly get smaller, and it is where a loss would show. H.264's own measure, 0 to 51.
const COARSE: u64 = 16;
/// Any other run stays, too, whose new form is not smaller than this, in hundredths.
const LESS: usize = 90;

/// One part of a film: 32 bytes that say what it is, the thing itself, and zeros up to a multiple of 32.
struct Part {
    head: [u8; 32],
    body: Vec<u8>,
}

fn long(b: &[u8], at: usize) -> u32 {
    b.get(at..at + 4).map_or(0, |v| u32::from_be_bytes(v.try_into().unwrap()))
}

impl Part {
    fn read(r: &mut dyn Read, left: &mut u64) -> io::Result<Option<Self>> {
        let bad = || io::Error::new(io::ErrorKind::InvalidData, "not a film");
        if *left == 0 {
            return Ok(None);
        }
        let mut head = [0; 32];
        r.read_exact(&mut head)?;
        let size = long(&head, 4) as u64 + 8;
        // every part of every film has a head of this length
        if head[9] != 24 || size < 32 || size > *left || size > 64 << 20 {
            return Err(bad());
        }
        let mut body = vec![0; size as usize - 32];
        r.read_exact(&mut body)?;
        *left -= size;
        let pad = u16::from_be_bytes([head[10], head[11]]) as usize;
        body.truncate(body.len().checked_sub(pad).ok_or_else(bad)?);
        Ok(Some(Part { head, body }))
    }

    /// 0 the thing itself, 1 what the film is, 2 an end, 3 where its pictures lie.
    fn kind(&self) -> u8 {
        self.head[15] & 3
    }

    fn picture(&self) -> bool {
        &self.head[..4] == b"@SFV" && self.kind() == 0
    }

    fn write(&self, out: &mut Vec<u8>) {
        let size = (32 + self.body.len()).next_multiple_of(32);
        let mut head = self.head;
        // the last part of a list may end before a multiple of 32, and some have more room than they need: theirs is kept
        let pad = if self.picture() { size - 32 - self.body.len() } else { u16::from_be_bytes([head[10], head[11]]) as usize };
        let size = 32 + self.body.len() + pad;
        head[4..8].copy_from_slice(&(size as u32 - 8).to_be_bytes());
        head[10..12].copy_from_slice(&(pad as u16).to_be_bytes());
        out.extend(head);
        out.extend(&self.body);
        out.resize(out.len() + pad, 0);
    }
}

/// The kinds of the pieces a picture is written down in.
fn kinds(b: &[u8]) -> impl Iterator<Item = u8> + '_ {
    b.windows(4).filter(|w| w[..3] == [0, 0, 1]).map(|w| w[3] & 31)
}

fn alone(b: &[u8]) -> bool {
    kinds(b).any(|k| k == 5)
}

/// The pieces that say how the pictures behind them are written down. Some films have them only once, at their beginning.
fn rules(b: &[u8]) -> Vec<u8> {
    let at: Vec<usize> = b.windows(3).enumerate().filter(|(_, w)| **w == [0, 0, 1]).map(|(i, _)| i).collect();
    let mut out = Vec::new();
    for (k, i) in at.iter().enumerate() {
        if b.get(i + 3).is_some_and(|k| matches!(k & 31, 7 | 8)) {
            out.push(0);
            out.extend(&b[*i..at.get(k + 1).copied().unwrap_or(b.len())]);
        }
    }
    out
}

/// The numbers at the head of a piece, bit by bit.
struct Bits(Vec<u8>, usize);

impl Bits {
    /// As many as a head can have: behind them come the pictures themselves.
    fn new(piece: &[u8]) -> Self {
        let mut b: Vec<u8> = Vec::with_capacity(160);
        for v in piece.iter().skip(1).take(160) {
            // (a 3 behind two noughts is only there so that no piece seems to begin)
            if !(*v == 3 && b.ends_with(&[0, 0])) {
                b.push(*v);
            }
        }
        Bits(b, 0)
    }

    fn take(&mut self, n: u32) -> Option<u32> {
        (0..n).try_fold(0, |v, _| {
            let b = self.0.get(self.1 / 8)? >> (7 - self.1 % 8) & 1;
            self.1 += 1;
            Some(v << 1 | b as u32)
        })
    }

    fn flag(&mut self) -> Option<bool> {
        Some(self.take(1)? == 1)
    }

    /// A number whose length is written before it in noughts.
    fn count(&mut self) -> Option<u32> {
        let mut n = 0;
        while !self.flag()? {
            n += 1;
        }
        if n > 31 { None } else { Some((1 << n) - 1 + self.take(n)?) }
    }

    fn signed(&mut self) -> Option<i32> {
        let n = self.count()?;
        Some(if n % 2 == 1 { (n / 2 + 1) as i32 } else { -((n / 2) as i32) })
    }
}

/// A picture with its rules as OpenH264 reads them: without what they say at their end of colours, time and buffers. It refuses a film that tells of its buffers, and no
/// picture looks otherwise for any of that. As it is if it has no rules, or others than these films have.
fn plain(b: &[u8]) -> Option<Vec<u8>> {
    let at = b.windows(4).position(|w| w[..3] == [0, 0, 1] && w[3] & 31 == 7)? + 3;
    let end = b[at..].windows(3).position(|w| w[..2] == [0, 0] && w[2] < 2).map_or(b.len(), |n| at + n);
    let mut h = Bits::new(&b[at..end]);
    let profile = h.take(8)?;
    h.take(16)?;
    h.count()?;
    if profile >= 100 && (h.count()?, h.count()?, h.count()?, h.take(2)?) != (1, 0, 0, 0) {
        return None;
    }
    h.count()?;
    match h.count()? {
        0 => drop(h.count()?),
        2 => {}
        _ => return None,
    }
    h.count()?;
    h.take(1)?;
    h.count()?;
    h.count()?;
    if !h.flag()? {
        return None;
    }
    h.take(1)?;
    if h.flag()? {
        for _ in 0..4 {
            h.count()?;
        }
    }
    let n = h.1;
    if !h.flag()? {
        return None;
    }
    // what stands before it, a 0 for "nothing more", a 1 for the end
    let mut rules = h.0[..n / 8 + 1].to_vec();
    rules[n / 8] &= !(0xFF >> (n % 8));
    if n % 8 == 7 {
        rules.push(0x80);
    } else {
        rules[n / 8] |= 0x40 >> (n % 8);
    }
    let mut out = b[..=at].to_vec();
    let from = out.len();
    for v in rules {
        if v < 4 && out.len() >= from + 2 && out.ends_with(&[0, 0]) {
            out.push(3);
        }
        out.push(v);
    }
    out.extend(&b[end..]);
    Some(out)
}

/// How coarsely a run was written down: its slices' quantisers, each as often as the slice has bytes, and the bytes. Nothing if it is written in a way these films do not use.
fn coarse(all: &[&[u8]]) -> Option<(u64, u64)> {
    /// What the slices' heads need of the rules before them: how long a picture's number is, in which way its time is told and how long that is.
    struct Rules {
        number: u32,
        way: u32,
        time: u32,
    }
    let (mut rules, mut more) = (None, None);
    let (mut sum, mut bytes) = (0, 0);
    for b in all {
        let at: Vec<usize> = b.windows(3).enumerate().filter(|(_, w)| **w == [0, 0, 1]).map(|(i, _)| i + 3).collect();
        for (k, i) in at.iter().enumerate() {
            let piece = &b[*i..at.get(k + 1).map_or(b.len(), |n| n - 3)];
            let first = *piece.first()?;
            let mut h = Bits::new(piece);
            match first & 31 {
                7 => {
                    let profile = h.take(8)?;
                    h.take(16)?;
                    h.count()?;
                    if profile >= 100 {
                        // (4:2:0, 8 bits, no tables of its own)
                        if (h.count()?, h.count()?, h.count()?, h.take(2)?) != (1, 0, 0, 0) {
                            return None;
                        }
                    }
                    let number = h.count()? + 4;
                    let way = h.count()?;
                    let time = if way == 0 { h.count()? + 4 } else { 0 };
                    if way == 1 {
                        return None;
                    }
                    h.count()?;
                    h.take(1)?;
                    h.count()?;
                    h.count()?;
                    // (whole pictures, not every other line)
                    if !h.flag()? {
                        return None;
                    }
                    rules = Some(Rules { number, way, time });
                }
                8 => {
                    h.count()?;
                    h.count()?;
                    let (arithmetic, below) = (h.flag()?, h.flag()?);
                    if h.count()? != 0 {
                        return None;
                    }
                    let others = h.count()? + 1;
                    h.count()?;
                    let weights = h.flag()?;
                    h.take(2)?;
                    let start = 26 + h.signed()?;
                    h.signed()?;
                    h.signed()?;
                    h.take(2)?;
                    more = Some((arithmetic, below, others, weights, start, h.flag()?));
                }
                kind @ (1 | 5) => {
                    let (r, (arithmetic, below, mut others, weights, start, twice)) = (rules.as_ref()?, more?);
                    h.count()?;
                    let moves = match h.count()? % 5 {
                        0 => true,
                        2 => false,
                        _ => return None,
                    };
                    h.count()?;
                    h.take(r.number)?;
                    if kind == 5 {
                        h.count()?;
                    }
                    if r.way == 0 {
                        h.take(r.time)?;
                        if below {
                            h.signed()?;
                        }
                    }
                    if twice {
                        h.count()?;
                    }
                    if moves {
                        if h.flag()? {
                            others = h.count()? + 1;
                        }
                        if h.flag()? {
                            while h.count()? != 3 {
                                h.count()?;
                            }
                        }
                        if weights {
                            h.count()?;
                            h.count()?;
                            for _ in 0..others {
                                for n in [2, 4] {
                                    if h.flag()? {
                                        for _ in 0..n {
                                            h.signed()?;
                                        }
                                    }
                                }
                            }
                        }
                    }
                    if first >> 5 & 3 != 0 {
                        if kind == 5 {
                            h.take(2)?;
                        } else if h.flag()? {
                            loop {
                                match h.count()? {
                                    0 => break,
                                    5 => {}
                                    3 => {
                                        h.count()?;
                                        h.count()?;
                                    }
                                    _ => {
                                        h.count()?;
                                    }
                                }
                            }
                        }
                    }
                    if arithmetic && moves {
                        h.count()?;
                    }
                    let q = u64::try_from(start + h.signed()?).ok().filter(|q| *q < 52)?;
                    sum += q * piece.len() as u64;
                    bytes += piece.len() as u64;
                }
                _ => {}
            }
        }
    }
    (bytes > 0).then_some((sum, bytes))
}

/// What unpacks pictures. It is made anew for every run of them, as the pen is: what came before leaves no trace in the bytes.
struct Eye(*mut c_void);

impl Eye {
    fn new() -> Option<Self> {
        // SAFETY: it gives back what it made, or nothing
        Some(unsafe { films_eye() }).filter(|e| !e.is_null()).map(Eye)
    }

    /// The pictures of a run, unpacked one behind the other, and their size; nothing if one of them is not what was expected.
    fn open(&mut self, all: &[&[u8]], out: &mut Vec<u8>) -> Option<(usize, usize)> {
        out.clear();
        let mut size = None;
        for b in all {
            let bare = plain(b);
            let b = bare.as_deref().unwrap_or(b);
            let (mut planes, mut shape) = ([null_mut(); 3], [0; 4]);
            // SAFETY: the decoder reads no farther than it is told
            if unsafe { films_see(self.0, b.as_ptr(), b.len() as c_int, planes.as_mut_ptr(), shape.as_mut_ptr()) } != 0 {
                return None;
            }
            let [w, h, rows, half] = shape.map(|v| usize::try_from(v).unwrap_or(0));
            if w < 16 || h < 16 || w % 16 != 0 || h % 16 != 0 || w * h > 4096 * 2304 || rows < w || half < w / 2 || *size.get_or_insert((w, h)) != (w, h) {
                return None;
            }
            for (k, w, h, step) in [(0, w, h, rows), (1, w / 2, h / 2, half), (2, w / 2, h / 2, half)] {
                for y in 0..h {
                    // SAFETY: the planes are as large as the decoder says, and stay where they are until the next picture is asked for
                    out.extend_from_slice(unsafe { std::slice::from_raw_parts(planes[k].add(y * step), w) });
                }
            }
        }
        size
    }
}

impl Drop for Eye {
    fn drop(&mut self) {
        // SAFETY: made by films_eye, given back once
        unsafe { films_eye_gone(self.0) }
    }
}

/// Unpacked pictures, each in its new form. `keys`: which of them stand for themselves. `quick`: with the processor's own ways; what comes out is the same.
fn write(raw: &[u8], (w, h): (usize, usize), keys: &[bool], close: c_int, quick: bool) -> Option<Vec<Vec<u8>>> {
    let (n, keys) = (keys.len(), keys.iter().map(|k| *k as u8).collect::<Vec<_>>());
    if raw.len() != n * (w * h * 3 / 2) {
        return None;
    }
    let (mut out, mut sizes) = (vec![0u8; raw.len() / 2 + 65536], vec![0; n]);
    // SAFETY: the pictures are as many and as large as the numbers say, a byte and a size are there for each, and the new ones go no farther than their room
    let all = unsafe { films_write(raw.as_ptr(), n as c_int, w as c_int, h as c_int, keys.as_ptr(), close, quick as c_int, out.as_mut_ptr(), out.len() as c_int, sizes.as_mut_ptr()) };
    let mut rest = out.get(..usize::try_from(all).ok()?)?;
    let mut new = Vec::with_capacity(n);
    for (size, key) in sizes.iter().zip(&keys) {
        let (one, more) = rest.split_at_checked(usize::try_from(*size).ok()?)?;
        if one.len() < 8 || alone(one) != (*key == 1) {
            return None;
        }
        new.push(one.to_vec());
        rest = more;
    }
    rest.is_empty().then_some(new)
}

/// A run of pictures in its new form; nothing if it cannot be done.
fn anew(all: &[&[u8]]) -> Option<Vec<Vec<u8>>> {
    let mut raw = Vec::new();
    let size = Eye::new()?.open(all, &mut raw)?;
    let keys: Vec<bool> = all.iter().map(|b| alone(b)).collect();
    write(&raw, size, &keys, CLOSE, true)
}

/// For trials: a run in its new form, and how much noise that put into its brightness, in dB.
#[doc(hidden)]
pub fn trial(all: &[&[u8]], close: c_int, quick: bool) -> Option<(Vec<Vec<u8>>, f64)> {
    let (mut raw, mut back) = (Vec::new(), Vec::new());
    let (w, h) = Eye::new()?.open(all, &mut raw)?;
    let new = write(&raw, (w, h), &all.iter().map(|b| alone(b)).collect::<Vec<_>>(), close, quick)?;
    Eye::new()?.open(&new.iter().map(|b| &b[..]).collect::<Vec<_>>(), &mut back)?;
    let (one, n) = (w * h * 3 / 2, w * h);
    let wrong: u64 = (0..all.len()).map(|i| raw[i * one..i * one + n].iter().zip(&back[i * one..i * one + n]).map(|(a, b)| a.abs_diff(*b) as u64 * a.abs_diff(*b) as u64).sum::<u64>()).sum();
    Some((new, 10.0 * (65025.0 * (n * all.len()) as f64 / wrong.max(1) as f64).log10()))
}

/// For trials: how coarsely a run was written down, in hundredths of H.264's measure.
#[doc(hidden)]
pub fn hardness(all: &[&[u8]]) -> Option<u64> {
    coarse(all).map(|(sum, bytes)| sum * 100 / bytes)
}

/// For the tests: both ways by themselves.
#[doc(hidden)]
pub fn written(raw: &[u8], size: (usize, usize), keys: &[bool], close: c_int, quick: bool) -> Option<Vec<Vec<u8>>> {
    write(raw, size, keys, close, quick)
}

#[doc(hidden)]
pub fn opened(all: &[&[u8]]) -> Option<((usize, usize), Vec<u8>)> {
    let mut raw = Vec::new();
    Some((Eye::new()?.open(all, &mut raw)?, raw))
}

/// One picture after the other, out of a plain stream.
#[doc(hidden)]
pub fn apart(b: &[u8]) -> Vec<&[u8]> {
    let mut at: Vec<usize> = b.windows(5).enumerate().filter(|(_, w)| w[..4] == [0, 0, 0, 1] && w[4] & 31 == 9).map(|(i, _)| i).collect();
    at.push(b.len());
    at.windows(2).map(|w| &b[w[0]..w[1]]).collect()
}

/// Some parts of a film on their way through the hands.
struct Piece {
    film: usize,
    parts: Vec<Part>,
    /// How its pictures are written down, if they do not say so themselves.
    rules: Vec<u8>,
    last: bool,
}

/// And behind them.
struct Done {
    film: usize,
    last: bool,
    /// What stands before the first picture.
    head: Vec<Part>,
    bytes: Vec<u8>,
    /// Where the pictures lie that stand for themselves, by their number in the piece.
    keys: Vec<(usize, u64)>,
    pictures: usize,
    sum: u64,
    largest: usize,
}

fn work(p: Piece) -> Done {
    let mut d = Done { film: p.film, last: p.last, head: Vec::new(), bytes: Vec::new(), keys: Vec::new(), pictures: 0, sum: 0, largest: 0 };
    let mut parts = p.parts;
    if let Some(f) = parts.iter_mut().find(|p| p.picture()).filter(|f| !kinds(&f.body).any(|k| k == 7)) {
        f.body.splice(..0, p.rules);
    }
    let all: Vec<&[u8]> = parts.iter().filter(|p| p.picture()).map(|p| &p.body[..]).collect();
    let hard = coarse(&all).is_some_and(|(sum, bytes)| sum >= COARSE * bytes);
    let size: usize = all.iter().map(|b| b.len()).sum();
    if let Some(new) = (!all.is_empty() && !hard).then(|| anew(&all)).flatten().filter(|n| n.iter().map(Vec::len).sum::<usize>() * 100 < size * LESS) {
        for (p, b) in parts.iter_mut().filter(|p| p.picture()).zip(new) {
            p.body = b;
        }
    }
    for p in parts {
        if p.kind() != 0 && d.pictures == 0 && d.bytes.is_empty() {
            d.head.push(p);
            continue;
        }
        if p.picture() {
            if alone(&p.body) {
                d.keys.push((d.pictures, d.bytes.len() as u64));
            }
            d.pictures += 1;
            d.sum += p.body.len() as u64;
            d.largest = d.largest.max(p.body.len());
        }
        p.write(&mut d.bytes);
    }
    d
}

/// A table of the films' maker: where each number of it stands, by row and name.
struct Table {
    name: String,
    places: BTreeMap<(usize, String), (usize, usize)>,
}

impl Table {
    fn read(b: &[u8]) -> Option<Self> {
        if b.get(..4)? != b"@UTF" {
            return None;
        }
        let (rows_at, text_at, own, columns) = (long(b, 8) as usize + 8, long(b, 12) as usize + 8, long(b, 20) as usize, u16::from_be_bytes([*b.get(24)?, *b.get(25)?]));
        let (wide, rows) = (u16::from_be_bytes([*b.get(26)?, *b.get(27)?]) as usize, long(b, 28) as usize);
        let text = |at: usize| {
            let t = b.get(text_at + at..)?;
            Some(String::from_utf8_lossy(&t[..t.iter().position(|c| *c == 0)?]).into_owned())
        };
        let mut t = Table { name: text(own)?, places: BTreeMap::new() };
        let (mut at, mut inside) = (32, 0);
        for _ in 0..columns {
            let (flags, name) = (*b.get(at)?, text(long(b, at + 1) as usize)?);
            at += 5;
            let size = [1, 1, 2, 2, 4, 4, 8, 8, 4, 8, 4, 8].get(flags as usize & 15).copied()?;
            match flags >> 4 {
                1 => {}
                3 => {
                    for r in 0..rows {
                        t.places.insert((r, name.clone()), (at, size));
                    }
                    at += size;
                }
                5 => {
                    for r in 0..rows {
                        t.places.insert((r, name.clone()), (rows_at + r * wide + inside, size));
                    }
                    inside += size;
                }
                _ => return None,
            }
        }
        t.places.values().all(|p| p.0 + p.1 <= b.len()).then_some(t)
    }

    fn get(&self, b: &[u8], row: usize, name: &str) -> Option<u64> {
        let &(at, size) = self.places.get(&(row, name.to_string()))?;
        Some(b[at..at + size].iter().fold(0, |v, x| v << 8 | *x as u64))
    }

    fn set(&self, b: &mut [u8], row: usize, name: &str, v: u64) -> Option<()> {
        let &(at, size) = self.places.get(&(row, name.to_string()))?;
        if size < 8 && v >> (size * 8) != 0 {
            return None;
        }
        b[at..at + size].copy_from_slice(&v.to_be_bytes()[8 - size..]);
        Some(())
    }
}

/// The film's first lines, for what it has become. Nothing if it is not built as the others.
fn tell(head: &mut [Part], keys: &BTreeMap<usize, u64>, pictures: usize, sum: u64, largest: usize, size: u64) -> Option<()> {
    let tables: Vec<Option<Table>> = head.iter().map(|p| Table::read(&p.body)).collect();
    let of = |n: &str| tables.iter().position(|t| t.as_ref().is_some_and(|t| t.name == n)).map(|i| (i, tables[i].as_ref().unwrap()));
    let (i, t) = of("VIDEO_HDRINFO")?;
    let b = &mut head[i].body;
    let (n, d) = (t.get(b, 0, "framerate_n")?, t.get(b, 0, "framerate_d")?);
    if t.get(b, 0, "total_frames")? != pictures as u64 || n == 0 || d == 0 {
        return None;
    }
    // the largest part with its head: room that is made for reading
    t.set(b, 0, "ixsize", (largest as u64 + 32).next_multiple_of(32))?;
    let rate = |bytes: u64| (bytes as u128 * 8 * n as u128 / (pictures as u128 * d as u128)) as u64;
    let (i, t) = of("CRIUSF_DIR_STREAM")?;
    let b = &mut head[i].body;
    let was = [(0, "avbps"), (1, "avbps"), (0, "minbuf"), (1, "minbuf")].map(|(r, n)| t.get(b, r, n));
    let [Some(all), Some(own), Some(room), Some(most)] = was else { return None };
    t.set(b, 0, "filesize", size)?;
    t.set(b, 1, "filesize", sum)?;
    t.set(b, 1, "minbuf", largest as u64)?;
    t.set(b, 1, "avbps", rate(sum))?;
    t.set(b, 0, "avbps", all.checked_sub(own)? + rate(sum))?;
    t.set(b, 0, "minbuf", room.max(room.saturating_sub(most) + largest as u64))?;
    let (i, t) = of("VIDEO_SEEKINFO")?;
    let b = &mut head[i].body;
    for r in 0.. {
        let Some(n) = t.get(b, r, "ofs_frmid") else { break };
        t.set(b, r, "ofs_byte", *keys.get(&(n as usize))?)?;
    }
    Some(())
}

/// Whether a film so large, of which this is the beginning, is one to be packed anew.
pub fn wide(mut begin: &[u8], size: u64) -> bool {
    while let Some(head) = begin.get(..32) {
        let (n, pad) = (long(head, 4) as usize + 8, u16::from_be_bytes([head[10], head[11]]) as usize);
        let Some(body) = begin.get(32..n.saturating_sub(pad)) else { return false };
        if let Some(t) = Table::read(body).filter(|t| t.name == "VIDEO_HDRINFO") {
            let get = |n: &str| t.get(body, 0, n).unwrap_or(0);
            // (5: pictures as x264 writes them, too)
            return get("mpeg_codec") == 5 && get("total_frames") > 0 && size / get("total_frames") > WIDE;
        }
        begin = &begin[n..];
    }
    false
}

/// One film in the file they are laid down in: where, how large; none if it stays as it is.
pub type New = Option<(u64, u64)>;

/// Films one after the other, each with its size, and what becomes of them. `tell` hears how many bytes have been read; false ends it, and the answer is then an
/// error of the kind `Interrupted`.
pub fn shrink<'a>(films: impl Iterator<Item = io::Result<(u64, Box<dyn Read + 'a>)>>, out: &mut (impl Write + Seek), threads: usize, heard: &(dyn Fn(u64) -> bool + Sync)) -> io::Result<Vec<New>> {
    let halt = || io::Error::new(io::ErrorKind::Interrupted, "stopped");
    let (send, take) = sync_channel::<(usize, Piece)>(threads);
    let take = Mutex::new(take);
    let ready: (Mutex<(BTreeMap<usize, Done>, bool)>, Condvar) = Default::default();
    let sizes: Mutex<Vec<u64>> = Default::default();
    std::thread::scope(|s| {
        for _ in 0..threads {
            s.spawn(|| {
                loop {
                    let Ok((n, p)) = take.lock().unwrap().recv() else { break };
                    let d = work(p);
                    ready.0.lock().unwrap().0.insert(n, d);
                    ready.1.notify_all();
                }
            });
        }
        // what is done is written in its order, as soon as it is its turn
        let (mut next, mut list, mut start) = (0usize, Vec::<New>::new(), 0u64);
        let mut film: (Vec<Part>, BTreeMap<usize, u64>, usize, u64, usize, u64) = Default::default();
        let mut lay = |upto: usize, out: &mut dyn Out| -> io::Result<()> {
            while next < upto {
                let d = {
                    let mut g = ready.0.lock().unwrap();
                    loop {
                        if let Some(d) = g.0.remove(&next) {
                            break d;
                        }
                        g = ready.1.wait(g).unwrap();
                    }
                };
                next += 1;
                let (head, keys, pictures, sum, largest, at) = &mut film;
                if !d.head.is_empty() && head.is_empty() {
                    *head = d.head;
                    let mut b = Vec::new();
                    head.iter().for_each(|p| p.write(&mut b));
                    *at = b.len() as u64;
                    out.go(start)?;
                    out.write_all(&b)?;
                }
                keys.extend(d.keys.iter().map(|k| (k.0 + *pictures, k.1 + *at)));
                *pictures += d.pictures;
                *sum += d.sum;
                *largest = (*largest).max(d.largest);
                *at += d.bytes.len() as u64;
                out.write_all(&d.bytes)?;
                if d.last {
                    let (mut head, keys, pictures, sum, largest, size) = std::mem::take(&mut film);
                    let old = sizes.lock().unwrap()[d.film];
                    let good = size * 100 < old * WORTH && tell(&mut head, &keys, pictures, sum, largest, size).is_some();
                    if good {
                        let mut b = Vec::new();
                        head.iter().for_each(|p| p.write(&mut b));
                        out.go(start)?;
                        out.write_all(&b)?;
                        list.push(Some((start, size)));
                        start += size;
                    } else {
                        list.push(None);
                    }
                    out.go(start)?;
                }
            }
            Ok(())
        };
        let (mut read, mut n) = (0u64, 0usize);
        let r = (|| {
            for (i, f) in films.enumerate() {
                let (size, mut r) = f?;
                sizes.lock().unwrap().push(size);
                let (mut left, mut parts, mut pictures, mut said) = (size, Vec::<Part>::new(), 0usize, Vec::new());
                loop {
                    let p = Part::read(&mut *r, &mut left)?;
                    // a run ends before a picture that stands for itself, never right behind another such
                    let cut = p.as_ref().is_none_or(|p| p.picture() && pictures >= RUN && alone(&p.body) && !parts.iter().rev().find(|q| q.picture()).is_some_and(|q| alone(&q.body)));
                    if cut {
                        let last = p.is_none();
                        send.send((n, Piece { film: i, parts: std::mem::take(&mut parts), rules: said.clone(), last })).map_err(|_| halt())?;
                        (n, pictures) = (n + 1, 0);
                        lay(n.saturating_sub(threads * 2), out)?;
                        if !heard(read + size - left) {
                            return Err(halt());
                        }
                    }
                    let Some(p) = p else { break };
                    if p.picture() && alone(&p.body) {
                        let r = rules(&p.body);
                        said = if r.is_empty() { said } else { r };
                    }
                    pictures += p.picture() as usize;
                    parts.push(p);
                }
                read += size;
            }
            lay(n, out)
        })();
        drop(send);
        r.map(|_| list)
    })
}

trait Out: Write {
    fn go(&mut self, at: u64) -> io::Result<()>;
}

impl<T: Write + Seek> Out for T {
    fn go(&mut self, at: u64) -> io::Result<()> {
        self.seek(SeekFrom::Start(at)).map(|_| ())
    }
}
