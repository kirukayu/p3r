//! The mods there are, as gamebanana.com lists them, and their way to the Switch: looked at, chosen, fetched, made over, laid on its card; and those that lie
//! there, on or off, in their order. A few threads of its own; the window hears of them as of all other work. Nothing is asked before the page of mods is opened.

use std::collections::{BTreeMap, BTreeSet, HashMap, VecDeque};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{Receiver, Sender, channel};
use std::sync::{Arc, Condvar, Mutex, MutexGuard};
use std::time::{Duration, Instant};

use crate::WM_NEWS;
use crate::fog::{self, Image};
use crate::json::Json;
use crate::net::{self, End, Load, Net};
use crate::switch::{self, Way};
use engine::mods::{Made, Mod, PLACE, Wrong};
use windows::Win32::Foundation::{CloseHandle, HWND, LPARAM, STILL_ACTIVE, WPARAM};
use windows::Win32::System::Com::{COINIT_MULTITHREADED, CoInitializeEx};
use windows::Win32::System::Threading::{GetExitCodeProcess, OpenProcess, PROCESS_QUERY_LIMITED_INFORMATION};
use windows::Win32::UI::WindowsAndMessaging::PostMessageW;

/// The game's number at gamebanana.com.
const GAME: u32 = 18557;
const PAGE: usize = 50;
/// The day the list below was made, and the mods on it that cannot run on a console: programs for Windows, or nothing in them at all.
const NEVER: &str = include_str!("never.txt");
/// A picture as it is drawn: 1/96 inch. In the list, on a mod's own page, and small under that one.
pub const FACE: (f32, f32) = (195.0, 122.0);
pub const SHOT: (f32, f32) = (500.0, 281.0);
pub const SMALL: (f32, f32) = (92.0, 52.0);
/// So many pictures are kept.
const KEPT: usize = 90;
/// Mods that are fetched at the same time.
const AT_ONCE: usize = 3;
/// A picture of a mod's own page, not of the list; and that it is the large one.
const SHOTS: u32 = 1 << 31;
const LARGE: u32 = 1 << 15;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Kind {
    People,
    Look,
    Films,
    Rest,
}

/// Where a mod is on its way.
#[derive(Clone, Copy, PartialEq, Debug)]
pub enum At {
    Shop,
    /// Others are before it.
    Waits,
    /// How much of it has come, and in how many seconds the rest will have; 0: nobody can say.
    Loads(f32, u32),
    /// So much of it has come, and it stands until the player has it go on.
    Stands(f32),
    /// It is ready and goes as soon as there is a Switch.
    Held,
    Goes(f32),
    There,
    /// It is there, but some of it is a program for Windows.
    Partly,
    Failed,
    /// Nothing of it runs on a console.
    Unfit,
}

pub struct Item {
    pub id: u32,
    pub name: String,
    pub by: String,
    pub kind: Kind,
    /// Its picture's address.
    face: String,
    liked: u64,
    seen: u64,
    /// The day it came out, in seconds.
    day: u64,
    pub at: At,
}

/// One archive of a mod.
#[derive(Clone, Debug)]
pub struct Pack {
    pub id: u32,
    /// Where it lies.
    url: String,
    /// Its name; what its maker says of it.
    pub name: String,
    pub about: String,
    pub size: u64,
    pub day: u64,
    sum: Option<[u8; 16]>,
    /// What is in it, by the names of its files: sets of clothes, and what there is to choose from. Nothing: they are not known.
    pub parts: Vec<Mod>,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Line {
    Head,
    Text,
    Item,
}

/// A mod's own page.
pub struct One {
    pub id: u32,
    pub stock: Stock,
    pub text: Vec<(Line, String)>,
    /// Its pictures, by their addresses: small and large. `shot`: the one that is shown.
    shots: Vec<(String, String)>,
    pub shot: usize,
    pub packs: Vec<Pack>,
    /// Which of the archives is meant, and which of its parts are to go.
    pub pack: usize,
    pub want: Vec<bool>,
    /// This page's own number, so that a picture of the last one does not come here.
    visit: u32,
}

impl One {
    pub fn pictures(&self) -> usize {
        self.shots.len()
    }

    /// The number its nth picture goes by.
    pub fn picture(&self, n: usize, large: bool) -> u32 {
        SHOTS | (self.visit & 0x3FFF) << 16 | if large { LARGE } else { 0 } | n as u32
    }

    pub fn parts(&self) -> &[Mod] {
        self.packs.get(self.pack).map_or(&[], |p| &p.parts)
    }

    /// The parts that are to go, by their own names.
    fn wanted(&self) -> Option<BTreeSet<String>> {
        let p = self.parts();
        (p.len() > 1).then(|| p.iter().zip(&self.want).filter(|x| *x.1).map(|x| x.0.part_of()).collect())
    }

    /// One part on or off; of those that stand in each other's way only the last one chosen stays. What lies in the mod itself is seen when no other of its group is taken.
    pub fn turn(&mut self, n: usize) {
        let Some(on) = self.want.get(n).copied() else { return };
        let p = &self.packs[self.pack].parts;
        let same: Vec<usize> = (0..p.len()).filter(|&i| i != n && p[i].against(&p[n])).collect();
        if !on {
            same.iter().for_each(|&i| self.want[i] = false);
        } else if p[n].within() {
            return;
        } else if let Some(&i) = same.iter().find(|&&i| p[i].within()) {
            self.want[i] = true;
        }
        self.want[n] = !on;
    }
}

/// How far the list is, or a mod's own page.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Stock {
    Asked,
    Here,
    /// The net or the place does not answer.
    Nowhere,
}

/// The folders of mods on the Switch, in the order in which one wins over the next, and whether each is on.
pub type There = Vec<(String, bool)>;

/// What the window knows of it.
pub struct Shelf {
    pub stock: Stock,
    pub all: Vec<Item>,
    /// Pictures, and when each was last wanted.
    pub faces: HashMap<u32, (Image, u64)>,
    asked: BTreeSet<u32>,
    turn: u64,
    /// A Switch is there.
    pub switch: bool,
    pub there: There,
    pub one: Option<One>,
    visits: u32,
    /// What was asked for of a mod, for when it goes on: which archive, which parts.
    asks: HashMap<u32, (Option<u32>, Option<BTreeSet<String>>)>,
    /// Saves that came out of an archive: they belong on a page of their own.
    pub saves: Vec<engine::saves::Save>,
    /// Out of which archive each mod on the Switch came; those of which there is a newer one; and which have been asked after.
    came: Came,
    newer: BTreeSet<(u32, u32)>,
    looked: BTreeSet<(u32, u32)>,
}

impl Default for Shelf {
    fn default() -> Self {
        Self {
            stock: Stock::Asked,
            all: Vec::new(),
            faces: HashMap::new(),
            asked: BTreeSet::new(),
            turn: 0,
            switch: false,
            there: Vec::new(),
            one: None,
            visits: 0,
            asks: HashMap::new(),
            saves: Vec::new(),
            came: Came::new(),
            newer: BTreeSet::new(),
            looked: BTreeSet::new(),
        }
    }
}

/// A mod on the Switch as the window lists it: its number if it is one of the list's, its folders by their places in `there`.
pub struct Row {
    pub id: Option<u32>,
    pub folders: Vec<usize>,
}

impl Row {
    /// The folder that says whether the mod is on: the mod itself, for its parts go with it ("X, Kotone's room"). One that is nothing but parts has no such folder: all of them.
    fn main(&self, there: &There) -> Vec<usize> {
        let own: Vec<usize> = self.folders.iter().copied().filter(|&i| !there[i].0.contains(", ")).collect();
        if own.is_empty() { self.folders.clone() } else { own }
    }

    pub fn on(&self, there: &There) -> bool {
        self.main(there).iter().any(|&i| there[i].1)
    }
}

impl Shelf {
    /// Every mod says whether it lies on the Switch.
    fn known(&mut self) {
        let there: BTreeSet<u32> = self.there.iter().filter_map(|f| number_of(&f.0)).collect();
        for i in &mut self.all {
            match i.at {
                At::Shop if there.contains(&i.id) => i.at = At::There,
                At::There | At::Partly if !there.contains(&i.id) => i.at = At::Shop,
                _ => {}
            }
        }
    }

    /// It lies on the Switch, and its maker has put out a newer one since.
    pub fn newer(&self, id: u32) -> bool {
        self.came.get(&id).is_some_and(|f| self.newer.contains(&(id, *f)))
    }

    pub fn item(&mut self, id: u32) -> Option<&mut Item> {
        self.all.iter_mut().find(|i| i.id == id)
    }

    pub fn of(&self, id: u32) -> Option<&Item> {
        self.all.iter().find(|i| i.id == id)
    }

    /// The mods that count as asked for: the best liked first, or the newest.
    pub fn sorted(&self, fresh: bool, keep: impl Fn(&Item) -> bool) -> Vec<usize> {
        let mut v: Vec<usize> = (0..self.all.len()).filter(|&i| keep(&self.all[i])).collect();
        let a = &self.all;
        v.sort_by_key(|&i| std::cmp::Reverse(if fresh { (a[i].day, 0) } else { (a[i].liked, a[i].seen) }));
        v
    }

    /// How far all that is under way has come, for the taskbar.
    pub fn progress(&self) -> Option<f32> {
        let (mut n, mut sum) = (0, 0.0);
        for i in &self.all {
            let v = match i.at {
                At::Waits => 0.0,
                At::Loads(v, _) => v * 0.5,
                At::Held => 0.5,
                At::Goes(v) => 0.5 + v * 0.5,
                _ => continue,
            };
            (n, sum) = (n + 1, sum + v);
        }
        (n > 0).then(|| sum / n as f32)
    }

    /// The mods on the Switch, one that is several folders once.
    pub fn rows(&self) -> Vec<Row> {
        let mut out: Vec<Row> = Vec::new();
        for (i, (f, _)) in self.there.iter().enumerate() {
            let id = number_of(f);
            match out.iter_mut().find(|r| id.is_some() && r.id == id) {
                Some(r) => r.folders.push(i),
                None => out.push(Row { id, folders: vec![i] }),
            }
        }
        out
    }

    /// Which parts of the page's mod lie on the Switch and are on. None: nothing of it is there.
    fn laid(&self, one: &One) -> Option<Vec<bool>> {
        let tail = tail(one.id);
        self.there.iter().any(|f| f.0.ends_with(&tail)).then(|| {
            let on = |m: &Mod| !m.within() && self.there.iter().any(|f| f.1 && f.0.eq_ignore_ascii_case(&format!("{}{tail}", m.folder)));
            let main = one.parts().iter().any(|m| m.choice.is_none() && m.clothes.is_none() && on(m));
            one.parts().iter().map(|m| if m.within() { main && !one.parts().iter().any(|o| o.against(m) && on(o)) } else { on(m) }).collect()
        })
    }

    /// The page's mod is on the Switch, but not as the page says it now.
    pub fn changed(&self) -> bool {
        self.one.as_ref().is_some_and(|o| o.parts().len() > 1 && self.laid(o).is_some_and(|l| l != o.want))
    }

    /// The parts as they are at first: as they lie on the Switch, or as they go along unasked.
    fn as_it_is(&mut self) {
        let Some(o) = &self.one else { return };
        let want = self.laid(o).unwrap_or_else(|| o.parts().iter().map(|m| m.on).collect());
        if let Some(o) = &mut self.one {
            o.want = want;
        }
    }

    /// Another of its archives.
    pub fn choose(&mut self, n: usize) {
        if let Some(o) = &mut self.one {
            o.pack = n.min(o.packs.len().saturating_sub(1));
        }
        self.as_it_is();
    }
}

struct Want {
    id: u32,
    title: String,
    pack: Option<u32>,
    parts: Option<BTreeSet<String>>,
    /// The folders on the Switch when it was asked for: what is there already need not come again.
    there: Vec<String>,
    turn: u32,
}

enum Ask {
    /// A mod to the Switch.
    Take(Want),
    /// It has come: on to the card. Its folders that are there already and stay.
    Lay(Want, Vec<Mod>, Vec<String>),
    /// Away from the Switch.
    Drop(Vec<String>),
    /// The list as the player wants it.
    List(There),
}

pub struct Page {
    text: Vec<(Line, String)>,
    shots: Vec<(String, String)>,
}

pub enum News {
    Stock(Vec<Item>),
    Nowhere,
    More(Vec<Item>),
    Face(u32, Option<Image>),
    At(u32, At),
    /// A mod's own page, and its archives.
    Page(u32, Option<Page>),
    Packs(u32, Option<Vec<Pack>>),
    /// A mod that is no mod: saves of the game.
    Saves(Vec<engine::saves::Save>),
    /// The Switch is there, with these on it, or not.
    Switch(Option<(There, Came)>),
    /// Of this mod there is a newer archive than this one.
    Newer(u32, u32),
}

type Faces = (Mutex<VecDeque<(u32, String, (u32, u32))>>, Condvar);

pub struct Shop {
    ask: Sender<Ask>,
    faces: Arc<Faces>,
    news: Receiver<News>,
    post: Post,
    net: Option<Arc<Net>>,
    scale: f32,
}

impl Drop for Shop {
    fn drop(&mut self) {
        self.post.stop.store(true, Ordering::Relaxed);
        self.faces.1.notify_all();
        lock(&self.post.loads).clear();
        let _ = std::fs::remove_dir_all(room());
    }
}

/// What a thread knows of the window.
#[derive(Clone)]
struct Post {
    to: Sender<News>,
    hwnd: isize,
    stop: Arc<AtomicBool>,
    /// How often each mod was asked for or called off: what an older asking has to say does not count any more.
    turns: Arc<Mutex<HashMap<u32, u32>>>,
    /// Archives on their way, by their numbers, and those that have come: until the window goes nothing is fetched twice.
    loads: Arc<Mutex<HashMap<u32, Arc<Load>>>>,
    come: Arc<Mutex<Vec<(u32, PathBuf, u64)>>>,
}

fn lock<T>(m: &Mutex<T>) -> MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

impl Post {
    fn send(&self, n: News) {
        let _ = self.to.send(n);
        let _ = unsafe { PostMessageW(Some(HWND(self.hwnd as _)), WM_NEWS, WPARAM(0), LPARAM(0)) };
    }

    fn over(&self) -> bool {
        self.stop.load(Ordering::Relaxed)
    }

    /// It is still this asking that counts.
    fn still(&self, w: &Want) -> bool {
        !self.over() && lock(&self.turns).get(&w.id) == Some(&w.turn)
    }

    fn next(&self, id: u32) -> u32 {
        let mut t = lock(&self.turns);
        let n = t.entry(id).or_insert(0);
        *n += 1;
        *n
    }

    fn at(&self, w: &Want, at: At) {
        if self.still(w) {
            self.send(News::At(w.id, at));
        }
    }
}

/// Where a mod lies while it is made over.
const ROOM: &str = "0x1A-mods-";
pub fn room() -> PathBuf {
    std::env::temp_dir().join(format!("{ROOM}{}", std::process::id()))
}

/// What a window that was ended from outside has left there, a file may be a gigabyte, goes when the next one opens.
fn sweep() {
    for e in std::fs::read_dir(std::env::temp_dir()).into_iter().flatten().flatten() {
        let name = e.file_name().to_string_lossy().into_owned();
        let Some(id) = name.strip_prefix(ROOM).and_then(|n| n.parse::<u32>().ok()) else { continue };
        let there = unsafe {
            OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, id).is_ok_and(|h| {
                let mut code = 0;
                let runs = GetExitCodeProcess(h, &mut code).is_ok() && code == STILL_ACTIVE.0 as u32;
                let _ = CloseHandle(h);
                runs
            })
        };
        if !there && id != std::process::id() {
            let _ = std::fs::remove_dir_all(e.path());
        }
    }
}

impl Shop {
    /// `scale`: how large 1/96 inch is on this screen, in pixels.
    pub fn open(hwnd: HWND, scale: f32) -> Self {
        let (to, news) = channel();
        let (ask, asked) = channel();
        let post = Post { to, hwnd: hwnd.0 as isize, stop: Default::default(), turns: Default::default(), loads: Default::default(), come: Default::default() };
        let faces: Arc<Faces> = Default::default();
        // one at the cable at a time
        let cable = Arc::new(Mutex::new(()));
        let net = Net::new().map(Arc::new);
        match &net {
            Some(net) => {
                for _ in 0..5 {
                    let (n, p, f) = (net.clone(), post.clone(), faces.clone());
                    std::thread::spawn(move || pictures(&n, &p, &f));
                }
                let (n, p) = (net.clone(), post.clone());
                std::thread::spawn(move || list(&n, &p));
                let (ready, made) = channel();
                let asked = Arc::new(Mutex::new(asked));
                for _ in 0..AT_ONCE {
                    let (n, p, a, r) = (net.clone(), post.clone(), asked.clone(), ready.clone());
                    std::thread::spawn(move || bring(&n, &p, &a, &r));
                }
                let (p, c) = (post.clone(), cable.clone());
                std::thread::spawn(move || carry(&p, &made, &c));
            }
            None => post.send(News::Nowhere),
        }
        let p = post.clone();
        std::thread::spawn(move || watch(&p, &cable));
        std::thread::spawn(sweep);
        Self { ask, faces, news, post, net, scale }
    }

    fn ask(&self, s: &mut Shelf, id: u32, pack: Option<u32>, parts: Option<BTreeSet<String>>) {
        // (of a newer one nothing is there yet)
        let there = s.there.iter().map(|f| f.0.clone()).filter(|f| number_of(f) == Some(id) && !s.newer(id)).collect();
        s.asks.insert(id, (pack, parts.clone()));
        let Some(i) = s.item(id) else { return };
        // (what stood goes on from where it stood)
        i.at = if let At::Stands(v) = i.at { At::Loads(v, 0) } else { At::Waits };
        let _ = self.ask.send(Ask::Take(Want { id, title: i.name.clone(), pack, parts, there, turn: self.post.next(id) }));
    }

    /// A mod to the Switch: as its page has it, if that is open, else as it goes unasked.
    pub fn take(&self, s: &mut Shelf, id: u32) {
        let as_said = s.one.as_ref().filter(|o| o.id == id).map(|o| (o.packs.get(o.pack).map(|p| p.id), o.wanted()));
        let (pack, parts) = as_said.unwrap_or_default();
        self.ask(s, id, pack, parts);
    }

    /// Its loading stands where it is.
    pub fn stand(&self, s: &mut Shelf, id: u32) {
        if let Some(i) = s.item(id)
            && let At::Loads(..) | At::Waits = i.at
        {
            i.at = At::Stands(if let At::Loads(v, _) = i.at { v } else { 0.0 });
            self.post.next(id);
        }
    }

    pub fn go_on(&self, s: &mut Shelf, id: u32) {
        let (pack, parts) = s.asks.get(&id).cloned().unwrap_or_default();
        self.ask(s, id, pack, parts);
    }

    /// It is not wanted any more: what has come of it goes, too.
    pub fn call_off(&self, s: &mut Shelf, id: u32) {
        if let Some(i) = s.item(id) {
            i.at = At::Shop;
        }
        self.post.next(id);
        // (a thread that is still at it lays its file aside in a moment and finds that it is nobody's)
        let mine: Vec<u32> = lock(&self.post.loads).iter().filter(|l| l.1.of == id).map(|l| *l.0).collect();
        for p in mine {
            lock(&self.post.loads).remove(&p);
            let _ = std::fs::remove_dir_all(room().join(p.to_string()));
        }
        s.known();
    }

    /// Off the Switch, with all its folders.
    pub fn away(&self, s: &mut Shelf, folders: Vec<String>) {
        s.there.retain(|f| !folders.contains(&f.0));
        s.known();
        s.as_it_is();
        let _ = self.ask.send(Ask::Drop(folders));
    }

    pub fn away_one(&self, s: &mut Shelf, id: u32) {
        let all = s.there.iter().map(|f| f.0.clone()).filter(|f| number_of(f) == Some(id)).collect();
        self.away(s, all);
    }

    /// The nth mod on the Switch on or off. What of its parts is chosen stays as it is.
    pub fn switch(&self, s: &mut Shelf, n: usize) {
        let Some(r) = s.rows().into_iter().nth(n) else { return };
        let on = r.on(&s.there);
        r.main(&s.there).into_iter().for_each(|i| s.there[i].1 = !on);
        s.as_it_is();
        let _ = self.ask.send(Ask::List(s.there.clone()));
    }

    /// The nth mod one place up or down in the order.
    pub fn shift(&self, s: &mut Shelf, n: usize, up: bool) {
        let mut rows = s.rows();
        let to = if up { n.checked_sub(1) } else { Some(n + 1).filter(|&t| t < rows.len()) };
        let Some(to) = to.filter(|_| n < rows.len()) else { return };
        rows.swap(n, to);
        s.there = rows.iter().flat_map(|r| r.folders.iter().map(|&i| s.there[i].clone())).collect();
        let _ = self.ask.send(Ask::List(s.there.clone()));
    }

    /// A mod's own page.
    pub fn visit(&self, s: &mut Shelf, id: u32) {
        s.visits += 1;
        s.faces.retain(|k, _| k & SHOTS == 0);
        s.asked.retain(|k| k & SHOTS == 0);
        s.one = Some(One { id, stock: Stock::Asked, text: Vec::new(), shots: Vec::new(), shot: 0, packs: Vec::new(), pack: 0, want: Vec::new(), visit: s.visits });
        let (Some(net), post, v, (title, day)) = (self.net.clone(), self.post.clone(), s.visits, s.of(id).map(|i| (i.name.clone(), i.day)).unwrap_or_default()) else { return };
        std::thread::spawn(move || {
            std::thread::scope(|t| {
                t.spawn(|| post.send(News::Page(v, own_page(&net, id))));
                let mut packs = files(&net, id, &title);
                // (what lies elsewhere says no day: the mod's own, then)
                packs.iter_mut().flatten().filter(|p| p.day == 0).for_each(|p| p.day = day);
                let first = packs.as_ref().and_then(|p| p.first()).map(|p| p.url.clone());
                post.send(News::Packs(v, packs));
                // its place takes a while to find the file at first: by the time it is asked for it is there
                if let Some(f) = first
                    && !post.over()
                {
                    net.wake(&f);
                }
            });
        });
    }

    /// The pictures of these mods are wanted now: whatever was wanted before and has not come yet waits behind them.
    pub fn show(&self, s: &mut Shelf, all: &[usize]) {
        s.turn += 1;
        let px = |v: (f32, f32)| ((v.0 * self.scale * 1.04).round() as u32, (v.1 * self.scale * 1.04).round() as u32);
        let mut new = Vec::new();
        let mut want = |s: &mut Shelf, key: u32, url: &str, size: (f32, f32)| {
            if let Some(f) = s.faces.get_mut(&key) {
                f.1 = s.turn;
            } else if !url.is_empty() && s.asked.insert(key) {
                new.push((key, url.to_string(), px(size)));
            }
        };
        for &i in all {
            let (id, url) = (s.all[i].id, s.all[i].face.clone());
            want(s, id, &url, FACE);
        }
        let shots: Vec<_> = s.one.as_ref().map_or(Vec::new(), |o| {
            let near = |n: usize| n == o.shot || n == (o.shot + 1) % o.shots.len();
            let large = o.shots.iter().enumerate().filter(|x| near(x.0)).map(|(n, x)| (o.picture(n, true), x.1.clone(), SHOT));
            large.chain(o.shots.iter().enumerate().map(|(n, x)| (o.picture(n, false), x.0.clone(), SMALL))).collect()
        });
        for (key, url, size) in shots {
            want(s, key, &url, size);
        }
        if !new.is_empty() {
            let mut q = lock(&self.faces.0);
            new.into_iter().rev().for_each(|n| q.push_front(n));
            self.faces.1.notify_all();
        }
    }

    /// Takes in what has come.
    pub fn apply(&mut self, s: &mut Shelf) {
        while let Ok(n) = self.news.try_recv() {
            match n {
                News::Stock(all) => {
                    (s.all, s.stock) = (all, Stock::Here);
                    s.known();
                }
                News::More(more) => {
                    s.all.extend(more);
                    s.known();
                }
                News::Nowhere => s.stock = Stock::Nowhere,
                News::Face(id, face) => {
                    // (one that did not come is asked for again when it is wanted again)
                    s.asked.remove(&id);
                    if let Some(f) = face {
                        s.faces.insert(id, (f, s.turn));
                    }
                    while s.faces.len() > KEPT {
                        let Some(old) = s.faces.iter().min_by_key(|f| f.1.1).map(|f| *f.0) else { break };
                        s.faces.remove(&old);
                    }
                }
                News::At(id, at) => {
                    if let Some(i) = s.item(id) {
                        i.at = at;
                    }
                }
                News::Page(v, page) => {
                    if let Some(o) = s.one.as_mut().filter(|o| o.visit == v) {
                        match page {
                            Some(p) => (o.text, o.shots) = (p.text, p.shots),
                            None => o.stock = Stock::Nowhere,
                        }
                    }
                }
                News::Packs(v, packs) => {
                    if let Some(o) = s.one.as_mut().filter(|o| o.visit == v) {
                        match packs {
                            Some(p) => {
                                (o.packs, o.stock) = (p, Stock::Here);
                                s.as_it_is();
                            }
                            None => o.stock = Stock::Nowhere,
                        }
                    }
                }
                News::Saves(all) => s.saves = all,
                News::Switch(there) => {
                    s.switch = there.is_some();
                    let (new, came) = there.unwrap_or_default();
                    if s.there != new {
                        s.there = new;
                        s.known();
                        s.as_it_is();
                    }
                    s.came = came;
                    self.ask_after(s);
                }
                News::Newer(id, was) => {
                    s.newer.insert((id, was));
                }
            }
        }
    }

    /// Is there a newer one of what lies on the Switch? Each is asked after once.
    fn ask_after(&self, s: &mut Shelf) {
        let here: BTreeSet<u32> = s.there.iter().filter_map(|f| number_of(&f.0)).collect();
        let all: Vec<(u32, u32)> = s.came.iter().map(|(a, b)| (*a, *b)).filter(|a| here.contains(&a.0) && s.looked.insert(*a)).collect();
        let (Some(net), post) = (self.net.clone(), self.post.clone()) else { return };
        if all.is_empty() {
            return;
        }
        std::thread::spawn(move || {
            for (id, was) in all {
                if post.over() {
                    return;
                }
                let Some(j) = page_of_files(&net, id) else { continue };
                // (what has been taken over by another lies in a list of its own there)
                let now: Vec<u32> = j.get("_aFiles").list().iter().map(|f| f.get("_idRow").number() as u32).chain(elsewhere(&j).iter().map(|e| e.0)).collect();
                if !now.is_empty() && !now.contains(&was) {
                    post.send(News::Newer(id, was));
                }
            }
        });
    }
}

// --- the list -------------------------------------------------------------------------------------------------------------------------------------------

fn never() -> (u64, BTreeSet<u32>) {
    let mut w = NEVER.split_whitespace();
    (w.next().and_then(|v| v.parse().ok()).unwrap_or(0), w.filter_map(|v| v.parse().ok()).collect())
}

/// One entry of the list; none if it is nothing for everybody, or gone.
fn item(j: &Json) -> Option<Item> {
    if j.get("_sInitialVisibility").text() != "show" || j.get("_bHasContentRatings").yes() || j.get("_bIsObsolete").yes() || !j.get("_bHasFiles").yes() {
        return None;
    }
    let kind = match j.get("_aRootCategory").get("_sName").text() {
        "Characters" | "Weapons" => Kind::People,
        "User Interface" => Kind::Look,
        "Cutscene" => Kind::Films,
        _ => Kind::Rest,
    };
    let face = j.get("_aPreviewMedia").get("_aImages").list().first().map(|p| picture(p, "_sFile530"));
    Some(Item {
        id: u32::try_from(j.get("_idRow").number()).ok().filter(|&i| i > 0)?,
        name: line(j.get("_sName").text()),
        by: line(j.get("_aSubmitter").get("_sName").text()),
        kind,
        face: face.unwrap_or_default(),
        liked: j.get("_nLikeCount").number(),
        seen: j.get("_nViewCount").number(),
        day: j.get("_tsDateAdded").number(),
        at: At::Shop,
    })
}

/// A picture's address, in one of the sizes there are, or as it was given.
fn picture(p: &Json, size: &str) -> String {
    let name = Some(p.get(size).text()).filter(|n| !n.is_empty()).unwrap_or(p.get("_sFile").text());
    if name.is_empty() { String::new() } else { format!("{}/{}", p.get("_sBaseUrl").text(), net::part(name)) }
}

/// Nothing that turns a line round or draws beyond it.
fn tame(c: &char) -> bool {
    !c.is_control() && !matches!(*c, '\u{200B}'..='\u{200F}' | '\u{2028}'..='\u{202E}' | '\u{2060}'..='\u{206F}' | '\u{0300}'..='\u{036F}' | '\u{FEFF}')
}

/// A name of somebody else's making, as one line.
fn line(s: &str) -> String {
    s.chars().filter(tame).collect::<String>().split_whitespace().collect::<Vec<_>>().join(" ").chars().take(90).collect()
}

fn page(net: &Net, n: usize) -> Option<Json> {
    let url = format!("https://gamebanana.com/apiv11/Mod/Index?_nPage={n}&_nPerpage={PAGE}&_aFilters%5BGeneric_Game%5D={GAME}");
    Json::read(&String::from_utf8(net.whole(&url, 1 << 23)?).ok()?)
}

fn list(net: &Net, post: &Post) {
    let Some(first) = page(net, 1) else { return post.send(News::Nowhere) };
    let pages = (first.get("_aMetadata").get("_nRecordCount").number() as usize).div_ceil(PAGE).clamp(1, 40);
    let next = std::sync::atomic::AtomicUsize::new(2);
    let rest = Mutex::new(Vec::new());
    std::thread::scope(|s| {
        for _ in 0..4 {
            s.spawn(|| {
                loop {
                    let n = next.fetch_add(1, Ordering::Relaxed);
                    if n > pages || post.over() {
                        return;
                    }
                    if let Some(p) = page(net, n) {
                        lock(&rest).push(p);
                    }
                }
            });
        }
    });
    let (known, never) = never();
    let mut seen = BTreeSet::new();
    let (mut all, mut new) = (Vec::new(), Vec::new());
    for i in [first].iter().chain(lock(&rest).iter()).flat_map(|p| p.get("_aRecords").list()).filter_map(item) {
        if !never.contains(&i.id) && seen.insert(i.id) {
            if i.day > known { &mut new } else { &mut all }.push(i);
        }
    }
    post.send(News::Stock(all));
    // what has come out since: only what can run is shown
    new.sort_by_key(|i| std::cmp::Reverse(i.day));
    let left = Mutex::new(VecDeque::from(new));
    std::thread::scope(|s| {
        for _ in 0..3 {
            s.spawn(|| {
                while !post.over() {
                    let Some(i) = lock(&left).pop_front() else { return };
                    if files(net, i.id, &i.name).is_some_and(|f| !f.is_empty()) {
                        post.send(News::More(vec![i]));
                    }
                }
            });
        }
    });
}

/// Sixteen bytes out of their thirty-two signs.
fn sum(s: &str) -> Option<[u8; 16]> {
    let b: Vec<u8> = (0..s.len() / 2).map_while(|i| s.get(2 * i..2 * i + 2).and_then(|h| u8::from_str_radix(h, 16).ok())).collect();
    b.try_into().ok()
}

fn page_of_files(net: &Net, id: u32) -> Option<Json> {
    Json::read(&String::from_utf8(net.whole(&format!("https://gamebanana.com/apiv11/Mod/{id}/DownloadPage"), 1 << 22)?).ok()?)
}

/// The archives of a mod that something runs of. None: nobody answers.
fn files(net: &Net, id: u32, title: &str) -> Option<Vec<Pack>> {
    let j = page_of_files(net, id)?;
    let one = |f: &Json| -> Option<Pack> {
        let name = f.get("_sFile").text().to_string();
        let low = name.to_ascii_lowercase();
        if ![".7z", ".zip", ".rar", ".pak"].iter().any(|e| low.ends_with(e)) {
            return None;
        }
        let id = f.get("_idRow").number() as u32;
        // the names in it, one a line; without them it may well fit
        let names = net.whole(&format!("https://gamebanana.com/apiv11/File/{id}/RawFileList"), 1 << 22).and_then(|b| String::from_utf8(b).ok()).unwrap_or_default();
        let names: Vec<&str> = names.lines().map(str::trim).filter(|l| !l.is_empty()).collect();
        let parts = if low.ends_with(".pak") || names.is_empty() { Vec::new() } else { engine::mods::by_names(&names, title).ok().or_else(|| engine::saves::among_names(&names).then(Vec::new))? };
        Some(Pack { id, url: format!("https://gamebanana.com/dl/{id}"), name, about: line(f.get("_sDescription").text()), size: f.get("_nFilesize").number(), day: f.get("_tsDateAdded").number(), sum: sum(f.get("_sMd5Checksum").text()), parts })
    };
    let all = j.get("_aFiles").list();
    let made: Vec<Mutex<Option<Pack>>> = all.iter().map(|_| Mutex::new(None)).collect();
    let next = std::sync::atomic::AtomicUsize::new(0);
    std::thread::scope(|s| {
        for _ in 0..all.len().min(4) {
            s.spawn(|| {
                while let Some(f) = all.get(next.load(Ordering::Relaxed).min(all.len())) {
                    let i = next.fetch_add(1, Ordering::Relaxed);
                    let f = all.get(i).unwrap_or(f);
                    if let Some(m) = made.get(i) {
                        *lock(m) = one(f);
                    }
                }
            });
        }
    });
    let mut out: Vec<Pack> = made.into_iter().filter_map(|m| m.into_inner().unwrap_or_else(|e| e.into_inner())).collect();
    if out.is_empty() {
        // nothing of it lies there: then where its page points to
        for (id, name, url) in elsewhere(&j) {
            let Some((size, first, last)) = net.ends(&url, 1 << 20) else { continue };
            let names = engine::mods::names_far(&name, &first, &last, size).unwrap_or_default();
            let names: Vec<&str> = names.iter().map(String::as_str).collect();
            let parts = if names.is_empty() { Vec::new() } else { let Ok(p) = engine::mods::by_names(&names, title) else { continue }; p };
            out.push(Pack { id, url, name, about: String::new(), size, day: 0, sum: None, parts });
        }
    }
    Some(out)
}

/// A mod's files that lie at GitHub, each with a number of its own that no file at gamebanana.com has; a newer release is another file.
fn elsewhere(j: &Json) -> Vec<(u32, String, String)> {
    let mut out = Vec::new();
    for url in j.get("_aAlternateFileSources").list().iter().map(|a| a.get("url").text()) {
        let Some(name) = net::released(url).filter(|n| [".7z", ".zip"].iter().any(|e| n.to_ascii_lowercase().ends_with(e))) else { continue };
        let id = url.bytes().fold(0x811C_9DC5u32, |h, b| (h ^ u32::from(b)).wrapping_mul(0x0100_0193)) | 1 << 31;
        if !out.iter().any(|o: &(u32, String, String)| o.0 == id) {
            out.push((id, name.to_string(), url.to_string()));
        }
    }
    out
}

/// What a mod's maker says of it, and its pictures.
fn own_page(net: &Net, id: u32) -> Option<Page> {
    let j = Json::read(&String::from_utf8(net.whole(&format!("https://gamebanana.com/apiv11/Mod/{id}/ProfilePage"), 1 << 23)?).ok()?)?;
    let shots = j.get("_aPreviewMedia").get("_aImages").list().iter().map(|p| (picture(p, "_sFile220"), picture(p, "_sFile"))).filter(|p| !p.1.is_empty()).take(40).collect();
    Some(Page { text: told(j.get("_sText").text()), shots })
}

/// A page's text as paragraphs: the headlines, what is counted up, the rest. Pictures, colours and links in it are left out.
fn told(html: &str) -> Vec<(Line, String)> {
    let mut out: Vec<(Line, String)> = Vec::new();
    let (mut kind, mut now, mut rest, mut most) = (Line::Text, String::new(), html, 9000usize);
    let mut end = |kind: &mut Line, now: &mut String, next: Line| {
        let s = now.split_whitespace().collect::<Vec<_>>().join(" ");
        if !s.is_empty() && most > 0 {
            let s: String = s.chars().take(most).collect();
            most -= s.chars().count();
            out.push((*kind, s));
        }
        now.clear();
        *kind = next;
    };
    while let Some(c) = rest.chars().next() {
        match c {
            '<' => {
                let Some(e) = rest.find('>') else { break };
                let tag = rest[1..e].trim_start_matches('/').split([' ', '/', '\t', '\n']).next().unwrap_or("").to_ascii_lowercase();
                let closes = rest[1..e].starts_with('/');
                rest = &rest[e + 1..];
                match tag.as_str() {
                    "br" => {
                        let next = if kind == Line::Head { Line::Head } else { Line::Text };
                        end(&mut kind, &mut now, next);
                    }
                    "p" | "div" | "ul" | "ol" | "tr" | "table" | "blockquote" | "hr" | "details" | "summary" => end(&mut kind, &mut now, Line::Text),
                    "h1" | "h2" | "h3" | "h4" | "h5" | "h6" => end(&mut kind, &mut now, if closes { Line::Text } else { Line::Head }),
                    "li" => end(&mut kind, &mut now, if closes { Line::Text } else { Line::Item }),
                    "script" | "style" | "iframe" if !closes => match rest.to_ascii_lowercase().find(&format!("</{tag}")) {
                        Some(i) => rest = &rest[i..],
                        None => break,
                    },
                    _ => {}
                }
            }
            '&' => {
                let e = rest.char_indices().take(12).find(|x| x.1 == ';').map(|x| x.0);
                let one = e.and_then(|e| match &rest[1..e] {
                    "amp" => Some('&'),
                    "lt" => Some('<'),
                    "gt" => Some('>'),
                    "quot" => Some('"'),
                    "apos" => Some('\''),
                    "nbsp" => Some(' '),
                    n => n.strip_prefix("#x").or(n.strip_prefix("#X")).map(|h| u32::from_str_radix(h, 16)).or_else(|| n.strip_prefix('#').map(str::parse)).and_then(|v| v.ok()).and_then(char::from_u32),
                });
                match (e, one) {
                    (Some(e), Some(c)) => {
                        now.extend(Some(c).filter(tame));
                        rest = &rest[e + 1..];
                    }
                    _ => {
                        now.push('&');
                        rest = &rest[1..];
                    }
                }
            }
            c => {
                now.extend(Some(if c.is_whitespace() { ' ' } else { c }).filter(tame));
                rest = &rest[c.len_utf8()..];
            }
        }
    }
    end(&mut kind, &mut now, Line::Text);
    out
}

// --- pictures -------------------------------------------------------------------------------------------------------------------------------------------

fn pictures(net: &Net, post: &Post, q: &Faces) {
    let _ = unsafe { CoInitializeEx(None, COINIT_MULTITHREADED) };
    loop {
        let mut l = lock(&q.0);
        let (key, url, size) = loop {
            if post.over() {
                return;
            }
            match l.pop_front() {
                Some(n) => break n,
                None => l = q.1.wait_timeout(l, Duration::from_millis(500)).unwrap_or_else(|e| e.into_inner()).0,
            }
        };
        drop(l);
        let face = net.whole(&url, 1 << 24).and_then(|b| fog::filled(&b, size).ok());
        post.send(News::Face(key, face));
    }
}

// --- to the Switch --------------------------------------------------------------------------------------------------------------------------------------

/// What tells one of these mods from the others in a folder's name: its number.
fn tail(id: u32) -> String {
    format!(" gb{id}")
}

pub fn number_of(folder: &str) -> Option<u32> {
    folder.rsplit_once(" gb").and_then(|n| n.1.parse().ok())
}

/// A folder's name without that number.
pub fn plainly(folder: &str) -> &str {
    match number_of(folder) {
        Some(_) => folder.rsplit_once(" gb").map_or(folder, |n| n.0),
        None => folder,
    }
}

/// What lies on a card: its folders, in the order of the list on it and on or off as that says; what it does not name is on, and comes behind.
fn on_it(w: &Way) -> There {
    let mut all = w.folders(PLACE);
    all.retain(|f| !f.starts_with('.'));
    all.sort_by_key(|f| f.to_lowercase());
    let old = w.read(LIST.0, LIST.1).and_then(|b| String::from_utf8(b).ok()).unwrap_or_default();
    let mut out: There = Vec::new();
    for (name, on) in listed(&old) {
        if let Some(i) = all.iter().position(|f| f.eq_ignore_ascii_case(&name)) {
            out.push((all.remove(i), on));
        }
    }
    out.extend(all.into_iter().map(|f| (f, true)));
    out
}

/// Out of which archive each of them came, by their numbers: a file beside the list, for this window alone.
type Came = BTreeMap<u32, u32>;
const CAME: &str = "mods.from";

fn came(w: &Way) -> Came {
    let old = w.read(LIST.0, CAME).and_then(|b| String::from_utf8(b).ok()).unwrap_or_default();
    old.lines().filter_map(|l| l.trim().split_once(' ')).filter_map(|(a, b)| Some((a.parse().ok()?, b.trim().parse().ok()?))).collect()
}

/// Whether there is a Switch, and what lies on it: asked when something is plugged in or pulled out.
fn watch(post: &Post, cable: &Mutex<()>) {
    let _ = unsafe { CoInitializeEx(None, COINIT_MULTITHREADED) };
    let (mut last, mut tries, mut there) = (None, 0, false);
    while !post.over() {
        // whoever carries has it: later
        if let Ok(_mine) = cable.try_lock() {
            let now = switch::plugged();
            if last.as_ref() != Some(&now) {
                (last, tries) = (Some(now), 6);
            }
            // (it takes a moment until what has just been plugged in answers)
            if tries > 0 {
                tries -= 1;
                let is = switch::ways().first().map(|w| (on_it(w), came(w)));
                if is.is_some() {
                    tries = 0;
                }
                if is.is_some() || there {
                    there = is.is_some();
                    post.send(News::Switch(is));
                }
            }
        }
        for _ in 0..8 {
            if post.over() {
                return;
            }
            std::thread::sleep(Duration::from_millis(200));
        }
    }
}

/// Several mods are fetched side by side; what has come goes on to whoever carries.
fn bring(net: &Net, post: &Post, asked: &Mutex<Receiver<Ask>>, ready: &Sender<Ask>) {
    let _ = unsafe { CoInitializeEx(None, COINIT_MULTITHREADED) };
    loop {
        // (one of them waits for the next, the others for that one)
        let Ok(a) = lock(asked).recv() else { return };
        if post.over() {
            return;
        }
        let next = match a {
            Ask::Take(w) if !post.still(&w) => continue,
            Ask::Take(w) => match fetch(net, post, &w) {
                Some((sets, stay, pack)) => Ask::Lay(Want { pack: Some(pack), ..w }, sets, stay),
                None => continue,
            },
            a => a,
        };
        let _ = ready.send(next);
    }
}

/// One after the other onto the card.
fn carry(post: &Post, made: &Receiver<Ask>, cable: &Mutex<()>) {
    let _ = unsafe { CoInitializeEx(None, COINIT_MULTITHREADED) };
    while let Ok(a) = made.recv() {
        if post.over() {
            return;
        }
        match a {
            Ask::Take(_) => {}
            Ask::Lay(w, sets, stay) => {
                if let Some(at) = lay(post, cable, &w, &sets, &stay) {
                    post.at(&w, at);
                }
            }
            Ask::Drop(all) => {
                let _mine = lock(cable);
                if let Some(w) = switch::ways().first() {
                    let there = on_it(w);
                    for f in &all {
                        w.remove(PLACE, f);
                    }
                    write(w, &there.into_iter().filter(|f| !all.contains(&f.0)).collect::<There>());
                }
            }
            Ask::List(all) => {
                let _mine = lock(cable);
                if let Some(w) = switch::ways().first() {
                    // (what has come onto it meanwhile keeps its place)
                    let there = on_it(w);
                    let mut new: There = all.into_iter().filter(|a| there.iter().any(|f| f.0 == a.0)).collect();
                    new.extend(there.into_iter().filter(|f| !new.iter().any(|a| a.0 == f.0)).collect::<Vec<_>>());
                    write(w, &new);
                }
            }
        }
    }
}

/// The mod out of the net: what is in it and wanted, its folders on the Switch that stay as they are, and which archive it is. None: that has been told already.
fn fetch(net: &Net, post: &Post, w: &Want) -> Option<(Vec<Mod>, Vec<String>, u32)> {
    let fail = |at| {
        post.at(w, at);
        None
    };
    let Some(all) = files(net, w.id, &w.title) else { return fail(At::Failed) };
    let f = match w.pack {
        _ if all.is_empty() => return fail(At::Unfit),
        Some(n) => match all.iter().find(|f| f.id == n) {
            Some(f) => f,
            None => return fail(At::Failed),
        },
        None => &all[0],
    };
    // (the parts the player wants; without a word of his those that go along unasked)
    let wanted = |m: &Mod| w.parts.as_ref().map_or(m.on, |p| p.contains(&m.part_of()));
    // (what lies in the mod itself has no folder of its own)
    let wanted = |m: &Mod| !m.within() && wanted(m);
    let folder = |m: &Mod| format!("{}{}", m.folder, tail(w.id));
    let lies = |m: &Mod| w.there.iter().any(|t| t.eq_ignore_ascii_case(&folder(m)));
    if w.parts.is_some() && !f.parts.is_empty() && f.parts.iter().filter(|m| wanted(m)).all(lies) {
        // all of it is there already: only what is on changes
        return Some((Vec::new(), f.parts.iter().filter(|m| wanted(m)).map(folder).collect(), f.id));
    }
    let path = come(net, post, w, f)?;
    let mut sets = match opened(&path).and_then(|p| engine::mods::look_as(&p, Some(&w.title), w.parts.is_none())) {
        Ok(s) => s,
        Err(Wrong::Damaged | Wrong::TooLarge | Wrong::Full) => return fail(At::Failed),
        Err(_) => {
            let all = opened(&path).map(|p| engine::saves::inside(&p, &room().join(format!("saves{}", w.id)))).unwrap_or_default();
            if all.is_empty() {
                return fail(At::Unfit);
            }
            post.at(w, At::Shop);
            post.send(News::Saves(all));
            return None;
        }
    };
    sets.retain(wanted);
    if sets.is_empty() { fail(At::Unfit) } else { Some((sets, Vec::new(), f.id)) }
}

/// The archive itself: fetched, or gone on with, or here already.
fn come(net: &Net, post: &Post, w: &Want, f: &Pack) -> Option<PathBuf> {
    if let Some(p) = lock(&post.come).iter().find(|c| c.0 == f.id).map(|c| c.1.clone()).filter(|p| p.exists()) {
        return Some(p);
    }
    let fail = || {
        post.at(w, At::Failed);
        None
    };
    let dir = room().join(f.id.to_string());
    let safe: String = f.name.chars().map(|c| if c.is_ascii_alphanumeric() || "-_. ".contains(c) { c } else { '_' }).collect();
    let path = dir.join(safe.trim_start_matches('.'));
    if f.size == 0 || f.size > engine::mods::MOST {
        return fail();
    }
    let begun = lock(&post.loads).get(&f.id).cloned();
    let load = match begun {
        Some(l) => l,
        None => {
            let _ = std::fs::remove_dir_all(&dir);
            let made = std::fs::create_dir_all(&dir).and_then(|_| std::fs::OpenOptions::new().read(true).write(true).create(true).truncate(true).open(&path));
            let Ok(to) = made else { return fail() };
            let l = Arc::new(Load::new(w.id, f.url.clone(), f.size, to));
            lock(&post.loads).insert(f.id, l.clone());
            l
        }
    };
    let mut said = Instant::now() - Duration::from_secs(1);
    let end = load.bring(net, &mut |got, v| {
        if said.elapsed().as_millis() > 90 {
            said = Instant::now();
            let left = if v > 2000.0 { (load.all.saturating_sub(got) as f32 / v) as u32 + 1 } else { 0 };
            post.at(w, At::Loads(got as f32 / load.all as f32, left));
        }
        post.still(w)
    });
    // (called off meanwhile: it is nobody's any more)
    let mine = lock(&post.loads).get(&f.id).is_some_and(|l| Arc::ptr_eq(l, &load));
    #[cfg(feature = "pictures")]
    println!("       {}: {end:?}, {} of {}, {}", f.id, load.got(), load.all, load.story());
    match end {
        End::There if mine => {
            post.at(w, At::Loads(1.0, 0));
            if f.sum.is_some() && load.sum() != f.sum {
                lock(&post.loads).remove(&f.id);
                return fail();
            }
            lock(&post.loads).remove(&f.id);
            keep(post, (f.id, path.clone(), f.size));
            Some(path)
        }
        // what has come of it stays: tried again it goes on from there
        End::Lost if mine => fail(),
        _ => {
            if !mine {
                drop(load);
                let _ = std::fs::remove_dir_all(&dir);
            }
            None
        }
    }
}

/// Archives that have come are kept as long as the window is open, the last ones, no more than this of them.
fn keep(post: &Post, new: (u32, PathBuf, u64)) {
    const ROOM: u64 = 1500 << 20;
    let mut all = lock(&post.come);
    all.push(new);
    while all.len() > 1 && all.iter().map(|c| c.2).sum::<u64>() > ROOM {
        let old = all.remove(0);
        if let Some(d) = old.1.parent() {
            let _ = std::fs::remove_dir_all(d);
        }
    }
}

/// A .rar is unpacked by what Windows has for it; everything else is read as it is.
pub fn opened(p: &Path) -> Result<PathBuf, Wrong> {
    use std::os::windows::process::CommandExt;
    if !p.extension().is_some_and(|e| e.eq_ignore_ascii_case("rar")) {
        return Ok(p.into());
    }
    let name = p.file_stem().unwrap_or_default().to_string_lossy().into_owned();
    let to = room().join("rar").join(name);
    let _ = std::fs::remove_dir_all(&to);
    std::fs::create_dir_all(&to).map_err(|_| Wrong::Archive)?;
    let tar = PathBuf::from(std::env::var_os("SystemRoot").unwrap_or_else(|| "C:\\Windows".into())).join("System32\\tar.exe");
    // 0x08000000: without a window of its own
    let done = std::process::Command::new(tar).arg("-xf").arg(p).arg("-C").arg(&to).creation_flags(0x0800_0000).status().is_ok_and(|s| s.success());
    if done { Ok(to) } else { Err(Wrong::Archive) }
}

/// On to the card, as soon as there is one; and to the top of the list there, for the last one chosen is the one that is meant. None: the window is gone, or it is not wanted any more.
fn lay(post: &Post, cable: &Mutex<()>, want: &Want, sets: &[Mod], stay: &[String]) -> Option<At> {
    // made ready first, in one go for all its parts: half of the way
    let room = room().join(format!("made{}", want.id));
    let said = Mutex::new(Instant::now());
    let goes = |v: f32| {
        let mut s = lock(&said);
        if s.elapsed().as_millis() > 60 {
            *s = Instant::now();
            post.at(want, At::Goes(v.min(1.0)));
        }
    };
    post.at(want, At::Goes(0.0));
    // what is chosen wins over what the mod brings anyway, and what the mod's own program would lay down last over what came before
    let mut order: Vec<&Mod> = sets.iter().collect();
    order.sort_by_key(|m| std::cmp::Reverse(m.rank));
    let made = if order.is_empty() { Ok(Vec::new()) } else { engine::mods::make_all(&order, &room, &|n, of| goes(n as f32 / of as f32 * 0.5)) };
    let end = match made {
        Ok(made) => laid_down(post, cable, want, &made, stay, &goes),
        Err(Wrong::Damaged | Wrong::TooLarge | Wrong::Full) => Some(At::Failed),
        Err(_) => Some(At::Unfit),
    };
    let _ = std::fs::remove_dir_all(&room);
    end
}

fn laid_down(post: &Post, cable: &Mutex<()>, want: &Want, made: &[Made], stay: &[String], goes: &dyn Fn(f32)) -> Option<At> {
    loop {
        if !post.still(want) {
            return None;
        }
        {
            let _mine = lock(cable);
            if let Some(w) = switch::ways().into_iter().next() {
                if all_of(&w, want, made, stay, goes) {
                    post.send(News::Switch(Some((on_it(&w), came(&w)))));
                    return Some(if made.iter().any(|m| m.part) { At::Partly } else { At::There });
                }
            }
        }
        // it has been pulled out, or was never there
        post.at(want, At::Held);
        std::thread::sleep(Duration::from_millis(1500));
    }
}

/// False: the card is gone.
fn all_of(w: &Way, want: &Want, made: &[Made], stay: &[String], goes: &dyn Fn(f32)) -> bool {
    let whole = made.iter().flat_map(|m| &m.files).map(|f| f.1.size()).sum::<u64>().max(1);
    let done = std::cell::Cell::new(0);
    let tell = |n: u64| {
        done.set(done.get() + n);
        goes(0.5 + done.get() as f32 / whole as f32 * 0.5);
    };
    let mut names: Vec<String> = stay.to_vec();
    for m in made {
        let folder = format!("{}{}", m.folder, tail(want.id));
        let files: Vec<_> = m.files.iter().map(|(n, b)| (format!("{folder}/{n}"), b.clone())).collect();
        if !w.put(PLACE, &files, &tell) {
            return false;
        }
        names.push(folder);
    }
    let there = on_it(w);
    let old: Vec<String> = there.iter().map(|f| f.0.clone()).filter(|f| number_of(f) == Some(want.id) && !names.iter().any(|n| n.eq_ignore_ascii_case(f))).collect();
    let mut new: There = Vec::new();
    if made.is_empty() {
        // nothing has come: they stay where they are in the order, those that are wanted on and the others off
        new = there.into_iter().map(|f| if number_of(&f.0) == Some(want.id) { let on = !old.contains(&f.0); (f.0, on) } else { f }).collect();
    } else {
        // what an older version of it has left goes; then the list: the first one wins
        for f in &old {
            w.remove(PLACE, f);
        }
        let mine = |f: &str| names.iter().any(|n| n.eq_ignore_ascii_case(f));
        new.extend(names.iter().map(|n| (n.clone(), true)));
        new.extend(there.into_iter().filter(|f| !old.contains(&f.0) && !mine(&f.0)));
        if let Some(pack) = want.pack {
            let mut from = came(w);
            from.insert(want.id, pack);
            from.retain(|id, _| new.iter().any(|f| number_of(&f.0) == Some(*id)));
            let lines: String = from.iter().map(|(a, b)| format!("{a} {b}\n")).collect();
            let _ = w.put(LIST.0, &[(CAME.to_string(), lines.into_bytes().into())], &|_| ());
        }
    }
    write(w, &new)
}

/// The list of the mods on the card, from its top.
const LIST: (&str, &str) = ("switch/ounce2nx/games/p3r", "mods.ini");
const HEAD: &str = "# The mods, the first one wins. on or off, then the folder.\n";

fn listed(old: &str) -> There {
    let one = |l: &str| l.strip_prefix("on ").map(|n| (n, true)).or_else(|| l.strip_prefix("off ").map(|n| (n, false))).map(|(n, on)| (n.trim().to_string(), on));
    let mut out: There = Vec::new();
    for l in old.trim_start_matches('\u{FEFF}').lines().filter_map(|l| one(l.trim())) {
        if !l.0.is_empty() && !out.iter().any(|o| o.0.eq_ignore_ascii_case(&l.0)) {
            out.push(l);
        }
    }
    out
}

fn write(w: &Way, all: &There) -> bool {
    let mut out = String::from(HEAD);
    all.iter().for_each(|(n, on)| out += &format!("{} {n}\n", if *on { "on" } else { "off" }));
    w.put(LIST.0, &[(LIST.1.to_string(), out.into_bytes().into())], &|_| ())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn card(name: &str) -> (PathBuf, Way) {
        let d = std::env::temp_dir().join(format!("0x1A-card-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(d.join(PLACE)).unwrap();
        (d.clone(), Way::Folder(d))
    }

    #[test]
    fn the_card_says_what_is_on_and_in_which_order() {
        let (d, w) = card("order");
        for f in ["A gb1", "B", "Zed", "C"] {
            std::fs::create_dir_all(d.join(PLACE).join(f)).unwrap();
        }
        std::fs::write(d.join(LIST.0).join(LIST.1), "\u{FEFF}# words\r\non C\r\noff a GB1\r\non gone\r\non C\r\n").unwrap();
        let is: Vec<(String, bool)> = on_it(&w);
        assert_eq!(is, [("C".into(), true), ("A gb1".into(), false), ("B".into(), true), ("Zed".into(), true)]);
        assert!(write(&w, &is));
        assert_eq!(std::fs::read_to_string(d.join(LIST.0).join(LIST.1)).unwrap(), format!("{HEAD}on C\noff A gb1\non B\non Zed\n"));
        assert_eq!(on_it(&w), is);
        let _ = std::fs::remove_dir_all(d);
    }

    #[test]
    fn a_newer_one_is_told_and_takes_the_place_of_the_old() {
        let (d, w) = card("newer");
        for f in ["X, Old gb7", "X gb7", "Y gb9"] {
            std::fs::create_dir_all(d.join(PLACE).join(f)).unwrap();
        }
        std::fs::write(d.join(LIST.0).join(CAME), "7 100\r\n9 300\nwords\n8 200\n").unwrap();
        let shop = Shop { ask: channel().0, faces: Default::default(), news: channel().1, post: quiet(), net: None, scale: 1.0 };
        let mut s = Shelf { there: on_it(&w), came: came(&w), ..Default::default() };
        s.newer.insert((7, 100));
        assert!(s.newer(7) && !s.newer(9) && !s.newer(8));
        shop.ask_after(&mut s);
        assert_eq!(s.looked, BTreeSet::from([(7, 100), (9, 300)]));
        // it comes whole, and what the old one had and the new one has not goes
        let want = Want { id: 7, title: String::new(), pack: Some(101), parts: None, there: Vec::new(), turn: 0 };
        let made = Made { folder: "X".into(), files: vec![("mod.ini".into(), b"name = X\n".to_vec().into())], part: false };
        assert!(all_of(&w, &want, &[made], &[], &|_| ()));
        assert_eq!(on_it(&w), [("X gb7".to_string(), true), ("Y gb9".to_string(), true)]);
        s.came = came(&w);
        assert_eq!(s.came, BTreeMap::from([(7, 101), (9, 300)]));
        assert!(!s.newer(7));
        let _ = std::fs::remove_dir_all(d);
    }

    #[test]
    fn a_folder_says_which_mod_it_is() {
        let f = format!("Some mod 2{}", tail(494717));
        assert_eq!((number_of(&f), number_of("Some mod"), number_of("a gbc")), (Some(494717), None, None));
        assert_eq!((plainly(&f), plainly("a gbc")), ("Some mod 2", "a gbc"));
    }

    #[test]
    fn one_mod_is_one_line_however_many_folders_it_is() {
        let there = ["X, Hero gb7", "By hand", "Y gb9", "Z, Aigis gb7"].map(|f| (f.to_string(), true)).to_vec();
        let mut s = Shelf { there, ..Default::default() };
        assert_eq!(s.rows().iter().map(|r| (r.id, r.folders.clone())).collect::<Vec<_>>(), [(Some(7), vec![0, 3]), (None, vec![1]), (Some(9), vec![2])]);
        let shop = Shop { ask: channel().0, faces: Default::default(), news: channel().1, post: quiet(), net: None, scale: 1.0 };
        shop.shift(&mut s, 2, true);
        assert_eq!(s.there.iter().map(|f| f.0.as_str()).collect::<Vec<_>>(), ["X, Hero gb7", "Z, Aigis gb7", "Y gb9", "By hand"]);
        shop.switch(&mut s, 0);
        assert_eq!(s.there.iter().map(|f| f.1).collect::<Vec<_>>(), [false, false, true, true]);
        shop.shift(&mut s, 0, true);
        shop.shift(&mut s, 2, false);
        assert_eq!(s.there[0].0, "X, Hero gb7");
        // the mod itself stands for its parts
        s.there = [("F, Room gb8", true), ("F, Red gb8", false), ("F gb8", true)].map(|f| (f.0.to_string(), f.1)).to_vec();
        for on in [false, true] {
            shop.switch(&mut s, 0);
            assert_eq!((s.there.iter().map(|f| f.1).collect::<Vec<_>>(), s.rows()[0].on(&s.there)), (vec![true, false, on], on));
        }
    }

    fn quiet() -> Post {
        Post { to: channel().0, hwnd: 0, stop: Default::default(), turns: Default::default(), loads: Default::default(), come: Default::default() }
    }

    #[test]
    fn files_that_lie_at_github() {
        let j = Json::read(r#"{"_aFiles": [], "_aAlternateFileSources": [{"url": "https://github.com/a/b/releases/tag/1.0", "description": "x"}, {"url": "https://github.com/a/b/releases/download/1.0/A_b.7z"}, {"url": "https://github.com/a/b/releases/download/1.0/A_b.7z"}, {"url": "https://drive.google.com/file/d/1/view"}, {"url": "https://github.com/a/b/releases/download/1.1/A_b.7z"}]}"#).unwrap();
        let all = elsewhere(&j);
        assert_eq!(all.iter().map(|e| (e.1.as_str(), e.2.as_str())).collect::<Vec<_>>(), [("A_b.7z", "https://github.com/a/b/releases/download/1.0/A_b.7z"), ("A_b.7z", "https://github.com/a/b/releases/download/1.1/A_b.7z")]);
        // (no file at gamebanana.com has such a number, and a newer one is another)
        assert!(all.iter().all(|e| e.0 > 1 << 31) && all[0].0 != all[1].0);
    }

    #[test]
    fn of_two_that_change_the_same_the_last_one_chosen_stays() {
        let names = ["Options/Face/Male/P3R/Content/UI/T_A.uasset", "Options/Face/True/P3R/Content/UI/T_A.uasset", "Options/Menu/Red/P3R/Content/UI/T_B.uasset", "UnrealEssentials/P3R/Content/UI/T_C.uasset"];
        let parts = engine::mods::by_names(&names, "Some Mod").unwrap();
        assert_eq!(parts.iter().map(|p| (p.name.as_str(), p.on)).collect::<Vec<_>>(), [("Some Mod", true), ("Some Mod, Face Male", false), ("Some Mod, Face True", false), ("Some Mod, Menu Red", false)]);
        let want = parts.iter().map(|p| p.on).collect();
        let pack = Pack { id: 1, url: String::new(), name: String::new(), about: String::new(), size: 0, day: 0, sum: None, parts };
        let mut o = One { id: 7, stock: Stock::Here, text: Vec::new(), shots: Vec::new(), shot: 0, packs: vec![pack], pack: 0, want, visit: 1 };
        [1, 3, 2].iter().for_each(|&n| o.turn(n));
        assert_eq!(o.want, [true, false, true, true]);
        // and as they lie on the card, so the page says it
        let there = vec![("Some Mod, Menu Red gb7".to_string(), true), ("Some Mod gb7".to_string(), true)];
        let mut s = Shelf { there, one: Some(o), ..Default::default() };
        assert!(s.changed());
        s.as_it_is();
        assert_eq!(s.one.as_ref().unwrap().want, [true, false, false, true]);
        assert!(!s.changed());
    }

    #[test]
    fn what_the_mod_has_for_a_start_comes_back() {
        // a mod whose own program is known: of each group one is in the mod itself
        let names = ["p3rpc.femc.dll", "UnrealEssentials/P3R/Content/UI/T_C.uasset", "2d/AOA/Ely/P3R/Content/UI/T_A.uasset", "2d/AOA/esaadrien/P3R/Content/UI/T_A.uasset", "2d/AOA/mekki/P3R/Content/UI/T_A.uasset", "theo/Event/P3R/Content/UI/T_E.uasset"];
        let parts = engine::mods::by_names(&names, "Some Mod").unwrap();
        assert_eq!(parts.iter().map(|p| (p.name.as_str(), p.on, p.within())).collect::<Vec<_>>(), [("Some Mod", true, false), ("Some Mod, Ely", false, false), ("Some Mod, esaadrien", true, true), ("Some Mod, mekki", false, false), ("Some Mod, Theodore", true, false)]);
        let want = parts.iter().map(|p| p.on).collect();
        let pack = Pack { id: 1, url: String::new(), name: String::new(), about: String::new(), size: 0, day: 0, sum: None, parts };
        let mut o = One { id: 7, stock: Stock::Here, text: Vec::new(), shots: Vec::new(), shot: 0, packs: vec![pack], pack: 0, want, visit: 1 };
        o.turn(2);
        assert_eq!(o.want, [true, false, true, false, true]);
        o.turn(1);
        o.turn(3);
        assert_eq!(o.want, [true, false, false, true, true]);
        o.turn(3);
        assert_eq!(o.want, [true, false, true, false, true]);
        let there = |all: &[&str]| all.iter().map(|n| (n.to_string(), true)).collect::<There>();
        let mut s = Shelf { there: there(&["Some Mod gb7", "Some Mod, Theodore gb7"]), one: Some(o), ..Default::default() };
        assert!(!s.changed());
        s.there = there(&["Some Mod, mekki gb7", "Some Mod gb7"]);
        s.as_it_is();
        assert_eq!(s.one.as_ref().unwrap().want, [true, false, false, true, false]);
    }

    #[test]
    fn a_page_becomes_paragraphs() {
        let t = told("<h1>What&nbsp;is it?</h1><br>One &amp; <b>two</b>\n three.<br><br><ul><li>a&#39;s</li><li>b &lt;x&gt;</li></ul><script>no()</script>last \u{202E}& <img src=\"x\">end");
        assert_eq!(t, [(Line::Head, "What is it?".into()), (Line::Text, "One & two three.".into()), (Line::Item, "a's".into()), (Line::Item, "b <x>".into()), (Line::Text, "last & end".into())]);
        assert!(told("<").is_empty() && told(&"word ".repeat(9000))[0].1.len() <= 9000);
    }

    #[test]
    fn a_sum_is_sixteen_bytes() {
        assert_eq!(sum("0a7eb797f2c36b7877375f19d00b2561").unwrap()[..3], [0x0a, 0x7e, 0xb7]);
        assert!(sum("0a7e").is_none() && sum("").is_none() && sum("zz7eb797f2c36b7877375f19d00b2561").is_none());
    }

    #[test]
    fn takes_what_is_for_everybody() {
        let one = |more: &str| Json::read(&format!(r#"{{"_idRow": 7, "_sName": " A\u202e  mod\n", "_bHasFiles": true, "_sInitialVisibility": "show", "_aRootCategory": {{"_sName": "Cutscene"}}, "_aSubmitter": {{"_sName": "x"}}, "_nLikeCount": 3, "_aPreviewMedia": {{"_aImages": [{{"_sBaseUrl": "https://images.gamebanana.com/img/ss/mods", "_sFile": "a.jpg", "_sFile530": "530-90_a.jpg"}}]}}{more}}}"#)).unwrap();
        let i = item(&one("")).unwrap();
        assert_eq!((i.id, i.name.as_str(), i.kind, i.liked, i.face.as_str()), (7, "A mod", Kind::Films, 3, "https://images.gamebanana.com/img/ss/mods/530-90_a.jpg"));
        assert!(item(&one(r#", "_bHasContentRatings": true"#)).is_none() && item(&one(r#", "_bIsObsolete": true"#)).is_none());
    }

    #[test]
    fn the_list_of_what_never_runs_is_one() {
        let (day, all) = never();
        assert!(day > 1_700_000_000 && !all.is_empty());
    }
}
