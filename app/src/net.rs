//! The way to the net, by Windows' own means (winhttp.dll) and always encrypted. It is there for the list of mods alone, and to gamebanana.com alone, or to a
//! release at github.com where a mod's page there says that its files are kept there: no other address is asked, neither at first nor where an answer points on to.

use std::ffi::c_void;
use std::fs::File;
use std::os::windows::fs::FileExt;
use std::os::windows::io::AsRawHandle;
use std::sync::Mutex;
use std::sync::atomic::{AtomicBool, AtomicU32, AtomicU64, Ordering::Relaxed};
use std::time::{Duration, Instant};

use windows::Win32::Foundation::HANDLE;
use windows::Win32::Networking::WinHttp::*;
use windows::Win32::System::IO::DeviceIoControl;
use windows::core::{HSTRING, PCWSTR, w};

const HOST: &str = "gamebanana.com";
/// Where GitHub has the files of its releases: it points on to them.
const RELEASES: [&str; 2] = ["release-assets.githubusercontent.com", "objects.githubusercontent.com"];
/// So many lines side by side bring a file at first, and so many at most: where each of them is held slow more of them bring more.
const LINES: usize = 8;
const MOST: usize = 20;
/// What a line leaves to another that has nothing left: half of its own rest, if that is worth a request.
const WORTH: u64 = 384 << 10;
/// The site has its files on several machines of these names, each of which gives any of them. Only where the one it points to gives next to nothing the others are asked.
const OTHERS: [u32; 11] = [45, 40, 39, 36, 44, 38, 43, 31, 37, 41, 42];

/// How something is asked for.
#[derive(Clone, Copy, PartialEq)]
enum How {
    /// It may come packed, and nobody asks how large it is.
    Small,
    Whole,
    /// These bytes of it, the last one left out.
    Part(u64, u64),
}

struct Handle(*mut c_void);

impl Handle {
    fn of(h: *mut c_void) -> Option<Self> {
        (!h.is_null()).then_some(Self(h))
    }
}

impl Drop for Handle {
    fn drop(&mut self) {
        let _ = unsafe { WinHttpCloseHandle(self.0) };
    }
}

pub struct Net(Handle);

// SAFETY: a session of WinHTTP may be used by several threads at once
unsafe impl Send for Net {}
unsafe impl Sync for Net {}

/// The name of the place and the way in it, if it is one of ours to ask.
fn ours(url: &str) -> Option<(&str, &str)> {
    let rest = url.strip_prefix("https://")?;
    let (host, _) = rest.split_once('/')?;
    let known = host == HOST || host.strip_suffix(HOST).is_some_and(|h| h.ends_with('.')) || RELEASES.contains(&host) || released(url).is_some();
    (known && host.bytes().all(|c| c.is_ascii_alphanumeric() || b"-.".contains(&c))).then(|| (host, &rest[host.len()..]))
}

/// The file's name, if the address is that of a file of a release at GitHub.
pub fn released(url: &str) -> Option<&str> {
    let p: Vec<&str> = url.strip_prefix("https://github.com/")?.split('/').collect();
    let plain = |s: &&str| !s.is_empty() && *s != ".." && s.bytes().all(|c| c.is_ascii_alphanumeric() || b"-._+%~()".contains(&c));
    (p.len() == 6 && p[2..4] == ["releases", "download"] && p.iter().all(plain)).then(|| p[5])
}

impl Net {
    pub fn new() -> Option<Self> {
        unsafe {
            let s = Handle::of(WinHttpOpen(&HSTRING::from(concat!("0x1A-P3R/", env!("CARGO_PKG_VERSION"))), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, PCWSTR::null(), PCWSTR::null(), 0))?;
            WinHttpSetTimeouts(s.0, 10_000, 15_000, 20_000, 30_000).ok()?;
            // where the newer kind of address leads nowhere the older one is taken at once
            let _ = WinHttpSetOption(Some(s.0), WINHTTP_OPTION_IPV6_FAST_FALLBACK, Some(&1u32.to_ne_bytes()));
            Some(Self(s))
        }
    }

    /// What lies at an address, piece by piece: `take` hears how large all of it is (0: nobody says) and gets the piece; false from it is enough.
    /// True: all of it has come. `small`: it may come packed, and nobody asks how large it is.
    pub fn get(&self, url: &str, small: bool, take: &mut dyn FnMut(u64, &[u8]) -> bool) -> bool {
        let mut url = url.to_string();
        for _ in 0..6 {
            match self.once(&url, if small { How::Small } else { How::Whole }, take) {
                Answer::All => return true,
                Answer::Elsewhere(to) => url = to,
                Answer::Nothing | Answer::NoParts => return false,
            }
        }
        false
    }

    /// Asks for one byte of a file, so that its place looks for it before it is wanted.
    pub fn wake(&self, url: &str) {
        let mut url = url.to_string();
        for _ in 0..6 {
            match self.once(&url, How::Part(0, 1), &mut |_, _| true) {
                Answer::Elsewhere(to) => url = to,
                _ => return,
            }
        }
    }

    /// Something small, whole.
    pub fn whole(&self, url: &str, most: usize) -> Option<Vec<u8>> {
        let mut out = Vec::new();
        for _ in 0..2 {
            out.clear();
            if self.get(url, true, &mut |_, b| {
                out.extend_from_slice(b);
                out.len() <= most
            }) {
                return Some(out);
            }
        }
        None
    }

    /// How long a file is, its first 32 bytes and its last ones, no more than `most` of them.
    pub fn ends(&self, url: &str, most: u64) -> Option<(u64, Vec<u8>, Vec<u8>)> {
        let mut url = url.to_string();
        let mut part = |from: u64, to: u64| {
            for _ in 0..8 {
                let (mut all, mut b) = (0, Vec::new());
                match self.once(&url, How::Part(from, to), &mut |n, d| {
                    all = n;
                    b.extend_from_slice(d);
                    b.len() as u64 <= to - from
                }) {
                    Answer::Elsewhere(on) => url = on,
                    Answer::All => return Some((all, b)),
                    _ => {}
                }
            }
            None
        };
        let (all, first) = part(0, 32)?;
        let last = part(all.saturating_sub(most).max(32.min(all)), all.max(33))?.1;
        Some((all, first, last))
    }

    /// `take` hears how long the whole file is, also when a part of it was asked for.
    fn once(&self, url: &str, how: How, take: &mut dyn FnMut(u64, &[u8]) -> bool) -> Answer {
        let small = how == How::Small;
        let mut run = || -> Option<Answer> {
            let (host, path) = ours(url)?;
            unsafe {
                let c = Handle::of(WinHttpConnect(self.0.0, &HSTRING::from(host), 443, 0))?;
                let r = Handle::of(WinHttpOpenRequest(c.0, w!("GET"), &HSTRING::from(path), PCWSTR::null(), PCWSTR::null(), std::ptr::null(), WINHTTP_FLAG_SECURE))?;
                // where an answer points on to is looked at here first
                WinHttpSetOption(Some(r.0), WINHTTP_OPTION_REDIRECT_POLICY, Some(&WINHTTP_OPTION_REDIRECT_POLICY_NEVER.to_ne_bytes())).ok()?;
                if small {
                    let _ = WinHttpSetOption(Some(r.0), WINHTTP_OPTION_DECOMPRESSION, Some(&(WINHTTP_DECOMPRESSION_FLAG_GZIP | WINHTTP_DECOMPRESSION_FLAG_DEFLATE).to_ne_bytes()));
                }
                let part = match how {
                    How::Part(from, to) => format!("Range: bytes={from}-{}", to - 1).encode_utf16().collect::<Vec<_>>(),
                    _ => Vec::new(),
                };
                if !part.is_empty() {
                    // (a line that says nothing any more is not waited for long: the others go on)
                    WinHttpSetTimeouts(r.0, 10_000, 8_000, 10_000, 14_000).ok()?;
                }
                WinHttpSendRequest(r.0, (!part.is_empty()).then_some(&part[..]), None, 0, 0, 0).ok()?;
                WinHttpReceiveResponse(r.0, std::ptr::null_mut()).ok()?;
                match number(&r, WINHTTP_QUERY_STATUS_CODE)? {
                    200 if part.is_empty() => {}
                    206 if !part.is_empty() => {}
                    200 => return Some(Answer::NoParts),
                    301 | 302 | 303 | 307 | 308 => return words(&r, WINHTTP_QUERY_LOCATION).map(Answer::Elsewhere),
                    _ => return None,
                }
                // (of what came packed the length is that of the packed bytes)
                let all = if small { 0 } else { words(&r, WINHTTP_QUERY_CONTENT_LENGTH).and_then(|v| v.parse().ok()).unwrap_or(0u64) };
                let whole = match how {
                    How::Part(..) => words(&r, WINHTTP_QUERY_CONTENT_RANGE).and_then(|v| v.rsplit('/').next().and_then(|n| n.parse().ok())).unwrap_or(0),
                    _ => all,
                };
                let (mut b, mut got) = (vec![0u8; 1 << 17], 0u64);
                loop {
                    let mut n = 0;
                    WinHttpReadData(r.0, b.as_mut_ptr().cast(), b.len() as u32, &mut n).ok()?;
                    if n == 0 {
                        return (all == 0 || got == all).then_some(Answer::All);
                    }
                    got += n as u64;
                    if !take(whole, &b[..n as usize]) {
                        return None;
                    }
                }
            }
        };
        run().unwrap_or(Answer::Nothing)
    }
}

/// A piece of a file that is still to come, and whether a line is on it.
struct Piece {
    from: u64,
    to: u64,
    taken: bool,
}

/// A file on its way, as far as it has come. It can be laid aside and taken up again.
pub struct Load {
    /// Whose it is.
    pub of: u32,
    url: String,
    pub all: u64,
    to: File,
    rest: Mutex<Vec<Piece>>,
    got: AtomicU64,
    /// Where the place points on to, asked for once.
    at: Mutex<String>,
    /// Lines that brought nothing, one after the other, whichever they were.
    vain: AtomicU32,
    turn: AtomicU32,
    /// How often it was begun or gone on with. A line of an older time may still hang in the net when it goes on: what that one brings then is nobody's.
    run: AtomicU32,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum End {
    There,
    /// Laid aside.
    Stands,
    Lost,
}

/// The lines begin all over the file: what has not come yet is a hole in it, or Windows would first fill everything in front of each of them with zeros.
fn hollow(f: &File) {
    const FSCTL_SET_SPARSE: u32 = 0x000900C4;
    let mut n = 0;
    let _ = unsafe { DeviceIoControl(HANDLE(f.as_raw_handle()), FSCTL_SET_SPARSE, None, 0, None, 0, Some(&mut n), None) };
}

impl Load {
    pub fn new(of: u32, url: String, all: u64, to: File) -> Self {
        hollow(&to);
        let n = (all.div_ceil(WORTH) as usize).clamp(1, LINES) as u64;
        let edge = |i: u64| all * i / n;
        let rest = (0..n).map(|i| Piece { from: edge(i), to: edge(i + 1), taken: false }).collect();
        Self { of, at: Mutex::new(url.clone()), url, all, to, rest: Mutex::new(rest), got: AtomicU64::new(0), vain: AtomicU32::new(0), turn: AtomicU32::new(0), run: AtomicU32::new(0) }
    }

    pub fn got(&self) -> u64 {
        self.got.load(Relaxed)
    }

    #[cfg(feature = "pictures")]
    pub fn story(&self) -> String {
        format!("{} pieces, {} in vain, at {}", self.pieces().len(), self.vain.load(Relaxed), self.at.lock().unwrap())
    }

    pub fn sum(&self) -> Option<[u8; 16]> {
        md5(&self.to)
    }

    fn pieces(&self) -> std::sync::MutexGuard<'_, Vec<Piece>> {
        self.rest.lock().unwrap_or_else(|e| e.into_inner())
    }

    /// The next piece for a line that has none: one nobody is on, or the second half of the largest.
    fn next(&self) -> Option<usize> {
        let mut all = self.pieces();
        if let Some(i) = all.iter().position(|p| !p.taken && p.from < p.to) {
            all[i].taken = true;
            return Some(i);
        }
        let i = (0..all.len()).filter(|&i| all[i].from < all[i].to).max_by_key(|&i| all[i].to - all[i].from)?;
        let (from, to) = (all[i].from, all[i].to);
        if to - from < 2 * WORTH {
            return None;
        }
        let half = from + (to - from) / 2;
        all[i].to = half;
        all.push(Piece { from: half, to, taken: true });
        Some(all.len() - 1)
    }

    /// Where a line asks: at the machine the site points to; when that gives nothing any more, at one of the others.
    fn way(&self, mine: &mut Option<String>) -> String {
        if let Some(w) = mine {
            return w.clone();
        }
        let at = self.at.lock().unwrap_or_else(|e| e.into_inner()).clone();
        if self.vain.load(Relaxed) >= 6
            && let Some((head, rest)) = at.split_once("//filecache")
            && let Some((n, tail)) = rest.split_once('.')
        {
            let all: Vec<u32> = OTHERS.into_iter().filter(|o| o.to_string() != n).collect();
            let k = self.turn.fetch_add(1, Relaxed) as usize % (all.len() + 1);
            if let Some(o) = all.get(k) {
                return format!("{head}//filecache{o}.{tail}");
            }
        }
        at
    }

    /// One line: piece after piece, until nothing is left to take.
    fn line(&self, net: &Net, stop: &AtomicBool, pace: &[AtomicU64], me: usize, run: u32) {
        let (mut mine, mut late) = (None::<String>, 0u32);
        while !stop.load(Relaxed) {
            let Some(i) = self.next() else { break };
            let (from, to) = {
                let p = &self.pieces()[i];
                (p.from, p.to)
            };
            let (mut here, mut whole, mut looked) = (from, false, None::<(Instant, u64)>);
            let mut way = self.way(&mut mine);
            for _ in 0..6 {
                let mut take = |_: u64, b: &[u8]| {
                    // what is written is this line's from here on: another may have taken the end of its piece meanwhile, or is about to
                    let (mut b, mut at, end) = {
                        let p = &mut self.pieces()[i];
                        // (asked under the same lock that begins another time)
                        if self.run.load(Relaxed) != run || p.from != here {
                            return false;
                        }
                        let n = (b.len() as u64).min(p.to.saturating_sub(p.from));
                        let at = p.from;
                        p.from += n;
                        (&b[..n as usize], at, p.to)
                    };
                    while !b.is_empty() {
                        match self.to.seek_write(b, at) {
                            Ok(n) if n > 0 => {
                                b = &b[n..];
                                at += n as u64;
                                self.got.fetch_add(n as u64, Relaxed);
                            }
                            _ => {
                                stop.store(true, Relaxed);
                                return false;
                            }
                        }
                    }
                    here = at;
                    self.vain.store(0, Relaxed);
                    if here >= end {
                        whole = true;
                        return false;
                    }
                    // from the first byte on: some places think for five seconds before they give one
                    let (since, then) = *looked.get_or_insert((Instant::now(), here));
                    let t = since.elapsed().as_secs_f32();
                    if t > 3.0 {
                        let v = ((here - then) as f32 / t) as u64;
                        pace[me].store(v, Relaxed);
                        looked = Some((Instant::now(), here));
                        // far slower than the others do right now, and with a long way to go: another line may do better
                        let best = pace.iter().map(|p| p.load(Relaxed)).max().unwrap_or(0);
                        if v * 8 < best && (end - here) > v * 10 && late < 6 {
                            late += 1;
                            return false;
                        }
                    }
                    !stop.load(Relaxed)
                };
                match net.once(&way, How::Part(from, to), &mut take) {
                    Answer::Elsewhere(on) => way = on,
                    a => {
                        let good = here > from || matches!(a, Answer::All);
                        if good {
                            if *self.at.lock().unwrap_or_else(|e| e.into_inner()) == self.url && self.vain.load(Relaxed) == 0 {
                                *self.at.lock().unwrap_or_else(|e| e.into_inner()) = way.clone();
                            }
                            mine = Some(way);
                        } else {
                            mine = None;
                            if self.vain.fetch_add(1, Relaxed) == 3 {
                                // from the beginning: it may point to another of its machines by now
                                *self.at.lock().unwrap_or_else(|e| e.into_inner()) = self.url.clone();
                            }
                        }
                        whole |= matches!(a, Answer::All);
                        break;
                    }
                }
            }
            {
                let mut all = self.pieces();
                if self.run.load(Relaxed) != run {
                    break;
                }
                all[i].taken = false;
            }
            if !whole && here == from && !stop.load(Relaxed) {
                std::thread::sleep(Duration::from_millis(200 + 150 * self.vain.load(Relaxed).min(12) as u64));
            }
        }
        pace[me].store(0, Relaxed);
    }

    /// Brings what is still missing. `tell` hears how much has come and how many bytes a second do; false from it lays the file aside.
    pub fn bring(&self, net: &Net, tell: &mut dyn FnMut(u64, f32) -> bool) -> End {
        let (stop, aside) = (AtomicBool::new(false), AtomicBool::new(false));
        let pace: Vec<AtomicU64> = (0..MOST).map(|_| AtomicU64::new(0)).collect();
        let run = {
            let mut all = self.pieces();
            all.iter_mut().for_each(|p| p.taken = false);
            self.run.fetch_add(1, Relaxed) + 1
        };
        self.vain.store(0, Relaxed);
        std::thread::scope(|s| {
            let line = |me: usize| s.spawn({
                let (stop, pace) = (&stop, &pace);
                move || self.line(net, stop, pace, me, run)
            });
            let first = (self.all.div_ceil(WORTH) as usize).clamp(1, LINES);
            let mut lines: Vec<_> = (0..first).map(line).collect();
            // how much had come a while ago, for the speed; and the speed when there were fewer lines
            let mut marks = std::collections::VecDeque::from([(Instant::now(), self.got())]);
            let (mut grown, mut before, mut idle) = (Instant::now(), 0.0f32, 0u32);
            loop {
                std::thread::sleep(Duration::from_millis(50));
                let (now, got) = (Instant::now(), self.got());
                while marks.len() > 1 && now.duration_since(marks[0].0).as_secs_f32() > 4.0 {
                    marks.pop_front();
                }
                let v = (got - marks[0].1) as f32 / now.duration_since(marks[0].0).as_secs_f32().max(0.5);
                marks.push_back((now, got));
                if !tell(got, v) {
                    aside.store(true, Relaxed);
                    stop.store(true, Relaxed);
                }
                if lines.iter().all(|l| l.is_finished()) {
                    break;
                }
                // nothing at all for a long time, on any line: the net is gone
                if self.vain.load(Relaxed) > 60 {
                    stop.store(true, Relaxed);
                }
                // more lines, as long as more of them bring more
                let far = (self.all - got) as f32 > 3.0 * v.max(400_000.0);
                if !stop.load(Relaxed) && far && lines.len() < MOST && idle < 2 && now.duration_since(grown).as_secs_f32() > 3.5 {
                    idle = if before > 0.0 && v < before * 1.15 { idle + 1 } else { 0 };
                    (before, grown) = (v, now);
                    for _ in 0..4.min(MOST - lines.len()) {
                        lines.push(line(lines.len()));
                    }
                }
            }
        });
        let whole = self.pieces().iter().all(|p| p.from >= p.to);
        // (the last of it may be on its way to the disk, from a line of the time before)
        for _ in 0..100 {
            if !whole || self.got() >= self.all {
                break;
            }
            std::thread::sleep(Duration::from_millis(20));
        }
        match () {
            _ if whole && self.got() == self.all => End::There,
            _ if aside.load(Relaxed) => End::Stands,
            _ => End::Lost,
        }
    }
}

/// MD5 (RFC 1321) of a file: the site tells it of every one of its own.
fn md5(f: &File) -> Option<[u8; 16]> {
    const S: [[u32; 4]; 4] = [[7, 12, 17, 22], [5, 9, 14, 20], [4, 11, 16, 23], [6, 10, 15, 21]];
    let k: Vec<u32> = (1..=64).map(|i| ((i as f64).sin().abs() * 4294967296.0) as u32).collect();
    let mut s = [0x67452301u32, 0xefcdab89, 0x98badcfe, 0x10325476];
    let mut block = |b: &[u8]| {
        let m: [u32; 16] = std::array::from_fn(|i| u32::from_le_bytes([b[4 * i], b[4 * i + 1], b[4 * i + 2], b[4 * i + 3]]));
        let [mut a, mut b, mut c, mut d] = s;
        for i in 0..64 {
            let (f, g) = match i / 16 {
                0 => (b & c | !b & d, i),
                1 => (d & b | !d & c, (5 * i + 1) % 16),
                2 => (b ^ c ^ d, (3 * i + 5) % 16),
                _ => (c ^ (b | !d), 7 * i % 16),
            };
            let r = a.wrapping_add(f).wrapping_add(k[i]).wrapping_add(m[g]).rotate_left(S[i / 16][i % 4]);
            (a, d, c, b) = (d, c, b, b.wrapping_add(r));
        }
        s = [s[0].wrapping_add(a), s[1].wrapping_add(b), s[2].wrapping_add(c), s[3].wrapping_add(d)];
    };
    let (mut at, mut buf) = (0u64, vec![0u8; 1 << 20]);
    loop {
        let mut n = 0;
        while n < buf.len() {
            match f.seek_read(&mut buf[n..], at + n as u64).ok()? {
                0 => break,
                r => n += r,
            }
        }
        at += n as u64;
        if n == buf.len() {
            buf.chunks_exact(64).for_each(&mut block);
            continue;
        }
        let mut last = buf[..n].to_vec();
        last.push(0x80);
        last.resize(last.len().next_multiple_of(64) + if last.len().next_multiple_of(64) - last.len() < 8 { 64 } else { 0 } - 8, 0);
        last.extend((at * 8).to_le_bytes());
        last.chunks_exact(64).for_each(&mut block);
        break;
    }
    let mut out = [0; 16];
    s.iter().enumerate().for_each(|(i, w)| out[4 * i..4 * i + 4].copy_from_slice(&w.to_le_bytes()));
    Some(out)
}

enum Answer {
    All,
    Elsewhere(String),
    /// The whole of it comes, or nothing.
    NoParts,
    Nothing,
}

fn number(r: &Handle, what: u32) -> Option<u32> {
    let (mut v, mut n) = (0u32, 4u32);
    unsafe { WinHttpQueryHeaders(r.0, what | WINHTTP_QUERY_FLAG_NUMBER, PCWSTR::null(), Some((&raw mut v).cast()), &mut n, std::ptr::null_mut()).ok()? };
    Some(v)
}

fn words(r: &Handle, what: u32) -> Option<String> {
    let mut v = [0u16; 4096];
    let mut n = size_of_val(&v) as u32;
    unsafe { WinHttpQueryHeaders(r.0, what, PCWSTR::null(), Some(v.as_mut_ptr().cast()), &mut n, std::ptr::null_mut()).ok()? };
    String::from_utf16(&v[..n as usize / 2]).ok()
}

/// A picture's or a file's name as it may stand in an address.
pub fn part(s: &str) -> String {
    s.bytes().map(|c| if c.is_ascii_alphanumeric() || b"-._~".contains(&c) { (c as char).to_string() } else { format!("%{c:02X}") }).collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn asks_one_place_alone() {
        for s in ["https://gamebanana.com/dl/1", "https://files.gamebanana.com/mods/a.7z", "https://images.gamebanana.com/img/a.jpg", "https://github.com/a/b/releases/download/1.0/a_b.7z", "https://release-assets.githubusercontent.com/a/b?c=d"] {
            assert!(ours(s).is_some(), "{s}");
        }
        for s in ["http://gamebanana.com/dl/1", "https://example.com/gamebanana.com/", "https://evilgamebanana.com/a", "https://gamebanana.com.example.com/", "https://gamebanana.com@example.com/", "https://gamebanana.com:80/", "ftp://x", ""] {
            assert!(ours(s).is_none(), "{s}");
        }
        for s in ["https://github.com/a/b", "https://github.com/a/b/releases/tag/1.0", "https://github.com/a/b/releases/download/1.0/", "https://github.com/a/b/releases/download/../x.7z", "https://github.com/a/b/releases/download/1.0/a?b=c", "https://raw.githubusercontent.com/a/b"] {
            assert!(ours(s).is_none(), "{s}");
        }
        assert_eq!(released("https://github.com/a/b/releases/download/1.0/a_b.7z"), Some("a_b.7z"));
        assert_eq!(part("a b&c.7z"), "a%20b%26c.7z");
    }

    fn file(b: &[u8]) -> (File, std::path::PathBuf) {
        let p = std::env::temp_dir().join(format!("0x1A-test-{}-{}", std::process::id(), b.len()));
        std::fs::write(&p, b).unwrap();
        (std::fs::OpenOptions::new().read(true).write(true).open(&p).unwrap(), p)
    }

    #[test]
    fn a_file_has_the_number_everybody_gives_it() {
        let hex = |b: &[u8]| {
            let (f, p) = file(b);
            let d = md5(&f).unwrap();
            drop(f);
            let _ = std::fs::remove_file(p);
            d.iter().map(|v| format!("{v:02x}")).collect::<String>()
        };
        assert_eq!(hex(b""), "d41d8cd98f00b204e9800998ecf8427e");
        assert_eq!(hex(b"12345678901234567890123456789012345678901234567890123456789012345678901234567890"), "57edf4a22be3c955ac49da2e2107b67a");
        assert_eq!(hex(&[b'a'; 55]), "ef1772b6dff9a122358552954ad0df65");
        assert_eq!(hex(&[b'a'; 56]), "3b0c8ac703f828b04c6c197006d17218");
    }

    #[test]
    fn a_line_without_work_takes_half_of_the_largest_rest() {
        let (f, p) = file(&[0; 9]);
        let l = Load::new(1, String::new(), 64 << 20, f);
        let first: Vec<usize> = (0..LINES).map(|_| l.next().unwrap()).collect();
        assert_eq!(first, (0..LINES).collect::<Vec<_>>());
        {
            let p = &mut l.pieces()[3];
            p.from = p.to - 10;
        }
        let i = l.next().unwrap();
        assert_eq!(i, LINES);
        let all = l.pieces();
        // nothing twice and nothing left out
        let mut s: Vec<(u64, u64)> = all.iter().map(|p| (p.from, p.to)).collect();
        s.sort_unstable();
        assert!(s.windows(2).all(|w| w[0].1 <= w[1].0) && s.last().unwrap().1 == 64 << 20);
        assert_eq!(s.iter().map(|p| p.1 - p.0).sum::<u64>(), (64 << 20) - (8 << 20) + 10);
        drop(all);
        drop(l);
        let _ = std::fs::remove_file(p);
    }
}
