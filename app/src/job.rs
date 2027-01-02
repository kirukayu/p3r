//! The work, on a thread of its own. The window hears of it through a queue and a message.

use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{Receiver, Sender, channel};
use std::sync::{Arc, LazyLock, Mutex};
use std::time::{Duration, Instant};

use crate::WM_NEWS;
use crate::scene::{Model, Moving, State};
use crate::switch::Way;
use crate::text::Lang;
use engine::mods::{Mod, Wrong};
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
    /// What was given on the page of mods.
    Mods(Vec<Result<Vec<Mod>, Wrong>>),
    /// So much of what goes to the Switch is there, 0 to 1.
    Moved(f32),
    /// The saves or the mods are where the port looks for them, or there was no such place.
    Sent(bool),
    /// A mod could not be made ready after all.
    Unfit(Wrong),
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
                News::Mods(all) => {
                    (m.moving, m.wrong) = (Moving::List, None);
                    for new in all {
                        match new {
                            Ok(new) => new.into_iter().for_each(|n| m.add_mod(n)),
                            Err(w) => m.wrong = Some(w),
                        }
                    }
                    over = true;
                }
                News::Moved(v) => m.moved = v,
                News::Sent(there) => {
                    m.moving = if there { Moving::There } else { Moving::NoSwitch };
                    over = true;
                }
                News::Unfit(w) => {
                    (m.moving, m.wrong) = (Moving::List, Some(w));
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

    /// The same mod again takes the place of the one before. Of several clothes for one person the first are meant to go, until the player says otherwise.
    fn add_mod(&mut self, new: Mod) {
        let who = |m: &Mod| m.clothes.as_ref().map(|c| c.0);
        let on = who(&new).is_none_or(|w| !self.mods.iter().any(|o| o.1 && who(&o.0) == Some(w)));
        match self.mods.iter().position(|o| o.0.folder.eq_ignore_ascii_case(&new.folder)) {
            Some(i) => self.mods[i].0 = new,
            // (a button's number is one byte)
            None if self.mods.len() < 255 => self.mods.push((new, on)),
            None => {}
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
        small: Default::default(),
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
        mods: Vec::new(),
        wrong: None,
        moving: Moving::List,
        moved: 0.0,
        shelf: Default::default(),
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
            let need = [false, true].map(|w| engine::build::room_for(&d, w, engine::small::Choice { films: false, loose: true, ..Default::default() }));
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
        let files: Vec<_> = all.iter().filter_map(engine::saves::console).map(|(n, b)| (n, b.into())).collect();
        let ways = folder.map_or_else(crate::switch::ways, |d| vec![Way::Folder(d)]);
        let there = !files.is_empty() && ways.iter().any(|w| w.put(engine::saves::PLACE, &files, &|_| ()));
        std::thread::sleep(Duration::from_millis(700).saturating_sub(t.elapsed()));
        p.send(News::Sent(there));
    })
}

/// Looks into what was given on the page of mods.
pub fn look_mods(hwnd: HWND, all: Vec<PathBuf>) -> Job {
    start(hwnd, move |p| {
        let t = Instant::now();
        // the three files of one archive are one mod
        let mut seen: Vec<PathBuf> = Vec::new();
        for a in all {
            let one = if a.is_file() && ["pak", "utoc", "ucas"].iter().any(|e| a.extension().is_some_and(|x| x.eq_ignore_ascii_case(e))) { a.with_extension("pak") } else { a };
            if !seen.contains(&one) {
                seen.push(one);
            }
        }
        let found = seen.iter().map(|a| crate::shop::opened(a).and_then(|p| engine::mods::look(&p))).collect();
        std::thread::sleep(Duration::from_millis(500).saturating_sub(t.elapsed()));
        p.send(News::Mods(found));
    })
}

/// The chosen mods, made ready one after the other, to where the port looks for them.
pub fn send_mods(hwnd: HWND, m: &Model, folder: Option<PathBuf>) -> Job {
    let all: Vec<_> = m.mods.iter().filter(|s| s.1).map(|s| s.0.clone()).collect();
    start(hwnd, move |p| {
        let t = Instant::now();
        let _busy = Busy::new();
        let mut ways = folder.map_or_else(crate::switch::ways, |d| vec![Way::Folder(d)]);
        let whole = all.iter().map(|m| m.bytes).sum::<u64>().max(1) as f32;
        let mut before = 0.0;
        // everything out of one and the same mod is made ready in one go: that is the first half of its way, the card the second
        let mut each: Vec<Vec<&Mod>> = Vec::new();
        for m in &all {
            match each.iter_mut().find(|e| e[0].from == m.from) {
                Some(e) => e.push(m),
                None => each.push(vec![m]),
            }
        }
        let room = crate::shop::room().join("dropped");
        for sets in each {
            if ways.is_empty() {
                break;
            }
            let mine = sets.iter().map(|m| m.bytes).sum::<u64>() as f32 / whole;
            let part = |v: f32| p.send(News::Moved((before + mine * v).min(1.0)));
            let made = engine::mods::make_all(&sets, &room, &|n, of| part(n as f32 / of as f32 * 0.5));
            let files: Vec<_> = match made {
                Ok(all) => all.into_iter().flat_map(|m| m.files.into_iter().map(move |(n, b)| (format!("{}/{n}", m.folder), b))).collect(),
                Err(w) => {
                    let _ = std::fs::remove_dir_all(&room);
                    return p.send(News::Unfit(w));
                }
            };
            let size = files.iter().map(|f| f.1.size()).sum::<u64>().max(1) as f32;
            // the way that worked for the first is the one for the rest
            while let Some(w) = ways.first() {
                let done = std::cell::Cell::new(0);
                let tell = |n: u64| {
                    done.set(done.get() + n);
                    part(0.5 + done.get() as f32 / size * 0.5);
                };
                if w.put(engine::mods::PLACE, &files, &tell) {
                    break;
                }
                ways.remove(0);
            }
            let _ = std::fs::remove_dir_all(&room);
            before += mine;
        }
        std::thread::sleep(Duration::from_millis(700).saturating_sub(t.elapsed()));
        p.send(News::Sent(!ways.is_empty()));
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
        small: m.small,
        title: None,
        parts: None,
        seals: None,
    };
    let secs = seconds(m.whole, m.small, m.packed);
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
/// And the films, packed anew: each is there in both voices.
const FILMS: f64 = 520.0;
/// The newer archives and the sounds, packed anew.
const PACKS: f64 = 950.0;

fn seconds(whole: bool, small: engine::small::Choice, packed: u64) -> [f64; 6] {
    let mut s = SECONDS;
    s[0] += packed as f64 / 8e8;
    if small.films {
        // (the films are four fifths of that step, as the engine counts it)
        s[4] = if small.voices == engine::small::Voices::Both { FILMS } else { FILMS * 0.6 } / 0.8;
    }
    if !small.loose {
        s[4] += PACKS;
    }
    if !whole {
        (s[4], s[5]) = (3.0, 1.0);
    }
    s
}

#[cfg(test)]
mod tests {
    use super::*;

    fn over(mut j: Job, m: &mut Model) {
        let t = Instant::now();
        while !j.apply(m) {
            assert!(t.elapsed().as_secs() < 20, "it never ends");
            std::thread::sleep(Duration::from_millis(5));
        }
    }

    #[test]
    fn a_mod_goes_all_the_way() {
        let d = std::env::temp_dir().join(format!("p3r-window-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        let from = d.join("Some mod/UnrealEssentials/P3R/Content/CriData");
        std::fs::create_dir_all(&from).unwrap();
        std::fs::write(from.join("a.awb"), vec![5; 9_000_000]).unwrap();
        std::fs::write(d.join("words.txt"), "no mod").unwrap();
        let mut m = fresh(Lang::En);
        over(look_mods(HWND::default(), vec![d.join("Some mod"), d.join("words.txt")]), &mut m);
        assert_eq!((m.mods.len(), m.wrong, m.moving), (1, Some(Wrong::Nothing), Moving::List));
        // what an older version of the mod has left goes, what is not a mod's stays
        let paks = d.join("card").join(engine::mods::PLACE).join("Some mod/paks");
        std::fs::create_dir_all(&paks).unwrap();
        std::fs::write(paks.join("old_P.ucas"), "old").unwrap();
        std::fs::write(paks.join("words.txt"), "mine").unwrap();
        m.moving = Moving::Going;
        over(send_mods(HWND::default(), &m, Some(d.join("card"))), &mut m);
        assert_eq!((m.moving, m.moved), (Moving::There, 1.0));
        assert!(!paks.join("old_P.ucas").exists() && paks.join("words.txt").exists());
        assert!(paks.join("mod_P.pak").metadata().unwrap().len() > 9_000_000);
        assert_eq!(std::fs::read_to_string(paks.join("../mod.ini")).unwrap(), "name = Some mod\n");
        // the same mod once more takes the place of the one before
        over(look_mods(HWND::default(), vec![d.join("Some mod")]), &mut m);
        assert_eq!((m.mods.len(), m.wrong), (1, None));
        let _ = std::fs::remove_dir_all(&d);
    }
}
