//! The work, on a thread of its own. The window hears of it through a queue and a message.

use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{Receiver, Sender, channel};
use std::sync::{Arc, LazyLock, Mutex};
use std::time::{Duration, Instant};

use crate::WM_NEWS;
use crate::scene::{Model, Moving, State};
use crate::text::Lang;
use sha2::{Digest, Sha256};
use windows::Win32::Foundation::{HWND, LPARAM, WPARAM};
use windows::Win32::Storage::FileSystem::{GetDiskFreeSpaceExW, GetDriveTypeW, GetLogicalDrives};
use windows::Win32::System::Com::CoTaskMemFree;
use windows::Win32::System::Power::{ES_CONTINUOUS, ES_SYSTEM_REQUIRED, SetThreadExecutionState};
use windows::Win32::System::Threading::{BELOW_NORMAL_PRIORITY_CLASS, GetCurrentProcess, NORMAL_PRIORITY_CLASS, SetPriorityClass};
use windows::Win32::UI::Shell::{FOLDERID_Downloads, KF_FLAG_DEFAULT, SHGetKnownFolderPath};
use windows::Win32::UI::WindowsAndMessaging::PostMessageW;
use windows::core::HSTRING;

#[cfg(feature = "pictures")]
#[path = "pictures.rs"]
pub mod pictures;

pub enum News {
    Opened { addons: u32, usual: bool, sealed: bool, need: [u64; 2], packed: u64 },
    Step { at: usize, progress: f32, left: Option<f64> },
    Done { file: String, size: u64, matched: bool },
    Trouble(engine::Fail),
    /// The saves are where the port looks for them, or there was no such place.
    Sent(bool),
}

pub struct Job {
    news: Receiver<News>,
    stop: Arc<AtomicBool>,
}

impl Drop for Job {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Relaxed);
    }
}

impl Job {
    /// Takes in what has come; true when the work is over.
    pub fn apply(&mut self, m: &mut Model) -> bool {
        let mut over = false;
        while let Ok(n) = self.news.try_recv() {
            if matches!(n, News::Done { .. } | News::Trouble(_)) {
                m.leaving = false;
            }
            match n {
                News::Opened { addons, usual, sealed, need, packed } => {
                    (m.addons, m.usual, m.sealed, m.need, m.packed, m.opened, m.state) = (addons, usual, sealed, need, packed, true, State::Ready);
                    m.look_for_keys();
                    if !m.out_chosen {
                        m.out = place(&m.path);
                    }
                    m.free = free_space(&m.out);
                    over = true;
                }
                News::Step { at, progress, left } => (m.step, m.progress, m.left) = (at, progress, left.or(m.left)),
                News::Done { file, size, matched } => {
                    (m.result, m.size, m.state, m.progress, m.matched) = (file, size, State::Done, 1.0, matched);
                    over = true;
                }
                News::Sent(there) => {
                    m.moving = if there { Moving::There } else { Moving::NoSwitch };
                    over = true;
                }
                News::Trouble(f) => {
                    (m.trouble, m.state) = (Some(f), State::Failed);
                    over = true;
                }
            }
        }
        over
    }
}

#[derive(Clone)]
struct Post {
    to: Sender<News>,
    hwnd: isize,
    stop: Arc<AtomicBool>,
}

impl Post {
    fn send(&self, n: News) {
        let _ = self.to.send(n);
        let _ = unsafe { PostMessageW(Some(HWND(self.hwnd as _)), WM_NEWS, WPARAM(0), LPARAM(0)) };
    }
}

fn start(hwnd: HWND, work: impl FnOnce(Post) + Send + 'static) -> Job {
    let (to, news) = channel();
    let stop = Arc::new(AtomicBool::new(false));
    let post = Post { to, hwnd: hwnd.0 as isize, stop: stop.clone() };
    std::thread::spawn(move || work(post));
    Job { news, stop }
}

impl Model {
    /// Keys are looked for when they are needed, and otherwise not at all.
    pub fn look_for_keys(&mut self) {
        if self.needs_keys() && self.keys.is_none() {
            self.keys = engine::keys::find(Some(&self.path));
            self.asked = self.keys.is_none();
        }
    }

    pub fn take_icon(&mut self, o: Own) {
        self.own = Some(o);
        self.look_for_keys();
    }

    /// A key file the player chose; one without the two keys is not taken.
    pub fn take_keys(&mut self, p: PathBuf) {
        if engine::keys::read(&p).is_ok() {
            self.keys = Some(p);
        }
    }

    pub fn begin(&mut self) {
        (self.state, self.step, self.progress, self.left) = (State::Building, 0, 0.0, None);
    }
}

pub fn fresh(lang: Lang) -> Model {
    Model {
        state: State::Empty,
        lang,
        path: PathBuf::new(),
        matched: true,
        addons: 14,
        usual: true,
        sealed: true,
        need: [900_000_000, engine::build::SPACE],
        packed: 0,
        keys: None,
        asked: false,
        free: 0,
        leaving: false,
        whole: true,
        out: PathBuf::new(),
        out_chosen: false,
        opened: false,
        own: None,
        step: 0,
        progress: 0.0,
        left: None,
        result: "Persona 3 Reload.nsp".into(),
        size: 0,
        trouble: Default::default(),
        saves: Vec::new(),
        moving: Moving::List,
    }
}

pub fn free_space(p: &Path) -> u64 {
    let mut free = 0u64;
    // a folder that is not there yet lies on the drive of the one above it
    for a in p.ancestors() {
        if unsafe { GetDiskFreeSpaceExW(&HSTRING::from(a), Some(&mut free), None, None) }.is_ok() {
            return free;
        }
    }
    0
}

/// The player's folder for such files, wherever they keep it.
fn downloads() -> Option<PathBuf> {
    unsafe {
        let p = SHGetKnownFolderPath(&FOLDERID_Downloads, KF_FLAG_DEFAULT, None).ok()?;
        let s = p.to_string().ok();
        CoTaskMemFree(Some(p.0 as _));
        s.map(PathBuf::from)
    }
}

/// Where the finished file goes if the player says nothing: beside the dump, or, without the room there, where there is the most of it.
pub fn place(dump: &Path) -> PathBuf {
    let beside = dump.parent().unwrap_or(dump).to_path_buf();
    let mut best = (free_space(&beside), beside);
    if best.0 >= engine::build::SPACE {
        return best.1;
    }
    let system = std::env::var("SystemDrive").unwrap_or_else(|_| "C:".into());
    let mask = unsafe { GetLogicalDrives() };
    for c in (0..26u8).filter(|i| mask >> i & 1 == 1).map(|i| (b'A' + i) as char) {
        let root = PathBuf::from(format!("{c}:\\"));
        // 3: a disk that is built in
        if unsafe { GetDriveTypeW(&HSTRING::from(root.as_path())) } != 3 {
            continue;
        }
        // nobody writes to the root of the system's drive without being asked for rights
        let dir = if system.eq_ignore_ascii_case(&format!("{c}:")) { downloads().unwrap_or(root) } else { root };
        let free = free_space(&dir);
        if free > best.0 {
            best = (free, dir);
        }
    }
    best.1
}

/// The checksum of this very file, for a report.
fn own_hash() -> String {
    let b = std::env::current_exe().and_then(std::fs::read).unwrap_or_default();
    Sha256::digest(&b).iter().map(|v| format!("{v:02x}")).collect()
}

/// What a report says: the trouble, this program, nothing of the player's: no name, no folders.
pub fn report(m: &Model) -> String {
    let f = m.trouble.as_ref().map(|f| f.to_string()).unwrap_or_default();
    let clean = std::env::var("USERPROFILE").map(|h| f.replace(&h, "~")).unwrap_or(f);
    format!("0x1A {}\r\n{}\r\nstep {}, {:.0} %\r\nsha256 {}", env!("CARGO_PKG_VERSION"), clean, m.step + 1, m.progress * 100.0, own_hash())
}

/// An icon of the player's own: its name, and the file for the console.
pub struct Own {
    pub name: String,
    pub jpeg: Vec<u8>,
}

pub fn own(file: &Path) -> Option<Own> {
    let image = crate::fog::square(file, 1024).ok()?;
    let rgb: Vec<u8> = image.bgra.chunks_exact(4).flat_map(|p| [p[2], p[1], p[0]]).collect();
    let jpeg = engine::icon::Pic::from_rgb(image.w as usize, image.h as usize, &rgb).jpeg().ok()?;
    Some(Own { name: file.file_name()?.to_string_lossy().into_owned(), jpeg })
}

/// The program's own folder: the port and the tools lie in it.
fn home() -> PathBuf {
    std::env::current_exe().ok().and_then(|p| p.parent().map(Path::to_path_buf)).unwrap_or_default()
}

/// The dump opened and checked as far as can be done at once.
pub fn look(hwnd: HWND, path: PathBuf) -> Job {
    start(hwnd, move |p| {
        let t = Instant::now();
        let seen = (|| {
            let d = engine::dump::Dump::open(&path)?;
            let need = [false, true].map(|w| engine::build::room_for(&d, w));
            let main = engine::nso::read(&d.whole("exefs/main")?)?;
            engine::paks::Paks::open(&d, &main)?;
            let sealed = engine::build::knows_game(&std::fs::read_to_string(home().join("port/seals.txt")).unwrap_or_default());
            Ok((d.addons.len() as u32, !engine::build::needs_keys(&d.addons, false), sealed, need, d.packed()))
        })();
        // so short that nobody could read it is worse than a moment more
        std::thread::sleep(Duration::from_millis(700).saturating_sub(t.elapsed()));
        p.send(match seen {
            Ok((addons, usual, sealed, need, packed)) => News::Opened { addons, usual, sealed, need, packed },
            Err(f) => News::Trouble(f),
        });
    })
}

/// The chosen saves to the Switch: onto its card, if that is in this computer, or through the cable; or into a folder, to be carried over by hand.
pub fn send(hwnd: HWND, m: &Model, folder: Option<PathBuf>) -> Job {
    let all: Vec<_> = m.saves.iter().filter(|s| s.1).map(|s| s.0.clone()).collect();
    start(hwnd, move |p| {
        let t = Instant::now();
        let files: Vec<_> = all.iter().filter_map(engine::saves::console).collect();
        let there = !files.is_empty()
            && match folder {
                Some(d) => crate::switch::folder(&d, &files),
                None => crate::switch::card(&files, crate::switch::CARD) || crate::switch::cable(&files) || crate::switch::card(&files, crate::switch::DISK),
            };
        std::thread::sleep(Duration::from_millis(700).saturating_sub(t.elapsed()));
        p.send(News::Sent(there));
    })
}

/// The real work, step by step. What each step takes of the whole was measured; the time left follows from the pace so far.
pub fn build(hwnd: HWND, m: &Model) -> Job {
    let home = home();
    let order = engine::build::Order {
        dump: m.path.clone(),
        keys: m.keys.clone().filter(|_| m.needs_keys()),
        out: m.out.clone(),
        port: home.join("port"),
        tools: home.join("bin"),
        icon: m.own.as_ref().map(|o| o.jpeg.clone()),
        whole: m.whole,
        title: None,
        parts: None,
        seals: None,
    };
    let secs = seconds(m.whole, m.packed);
    start(hwnd, move |p| {
        struct Clock {
            at: usize,
            since: Instant,
            said: Instant,
            /// The last estimate, and when it was made.
            left: Option<(f64, Instant)>,
        }
        let clock = Mutex::new(Clock { at: 0, since: Instant::now(), said: Instant::now(), left: None });
        let total: f64 = secs.iter().sum();
        let tell = |g: engine::build::Progress| {
            let mut c = clock.lock().unwrap();
            if g.step != c.at {
                (c.at, c.since) = (g.step, Instant::now());
            } else if g.of > 0 && c.said.elapsed().as_millis() < 40 {
                return;
            }
            c.said = Instant::now();
            let part = g.part;
            let here = c.since.elapsed().as_secs_f64();
            // Only the pace of the step at hand is known. The steps behind it: as planned, slower by as much as this one is, if they lean on
            // the same thing (the processor before the packing, the disk from there on).
            if part > 0.02 && here > 2.5 {
                let slow = here / part / secs[g.step];
                let rest: f64 = (g.step + 1..6).map(|s| secs[s] * if (s >= 4) == (g.step >= 4) { slow } else { 1.0 }).sum();
                c.left = Some((here / part * (1.0 - part) + rest, Instant::now()));
            }
            let left = c.left.map(|(v, t)| (v - t.elapsed().as_secs_f64()).max(1.0));
            let progress = (secs[..g.step].iter().sum::<f64>() + secs[g.step] * part) / total;
            p.send(News::Step { at: g.step, progress: progress as f32, left });
        };
        // a stopped build lets go of the finished steps a moment later: the next one waits for them here
        let mut kept = KEPT.lock().unwrap_or_else(|e| e.into_inner());
        let _busy = Busy::new();
        match engine::build::run(&order, &mut kept, &p.stop, &tell) {
            Ok(m) => p.send(News::Done { file: m.file.file_name().unwrap_or_default().to_string_lossy().into_owned(), size: m.size, matched: m.other.is_empty() && m.known > 0 }),
            Err(f) if f.kind == engine::Kind::Stopped => {}
            Err(f) => p.send(News::Trouble(f)),
        }
    })
}

/// The long steps' results, for a second try in the same sitting.
static KEPT: LazyLock<Mutex<engine::build::Kept>> = LazyLock::new(Default::default);

/// Waits until a build that was told to stop has put its unfinished file away.
pub fn settle() {
    drop(KEPT.lock());
}

/// While it lives the computer does not go to sleep, and everything else on it comes first.
struct Busy;

impl Busy {
    fn new() -> Self {
        unsafe {
            SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
            let _ = SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
        }
        Self
    }
}

impl Drop for Busy {
    fn drop(&mut self) {
        unsafe {
            SetThreadExecutionState(ES_CONTINUOUS);
            let _ = SetPriorityClass(GetCurrentProcess(), NORMAL_PRIORITY_CLASS);
        }
    }
}

/// What each step takes on a computer of the middle sort: the dump, the game's code, the shaders, the models, the packing, the final check.
const SECONDS: [f64; 6] = [1.0, 3.0, 165.0, 36.0, 90.0, 45.0];

fn seconds(whole: bool, packed: u64) -> [f64; 6] {
    let mut s = SECONDS;
    s[0] += packed as f64 / 8e8;
    if !whole {
        (s[4], s[5]) = (3.0, 1.0);
    }
    s
}
