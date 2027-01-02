//! What the window shows and where: a word that fog stands in, a line under it, and what can be done, as words. All of it on one axis, and always in the
//! middle of the window: the word gives way as more comes under it. The light fog that rises in the word is the progress.

use std::path::PathBuf;

use crate::fog::{Look, Veil};
use crate::gfx::{Align, Face, Kit, Rect, Surface};
use crate::job::Own;
use crate::shop::{self, At, FACE, Kind, Line, SHOT, SMALL, Shelf, Stock};
use crate::text::{self, Lang, Words};
use engine::small::{self, Choice};
use windows::core::Result;

pub const W: f32 = 900.0;
pub const H: f32 = 560.0;
/// Whose work it is, and what of it this is.
pub const NAME: &str = "0x1A";
pub const HOME: &str = "https://github.com/kirukayu";
pub const WORD: &str = "P3R";
/// How large the whole game's file is, and the port's alone.
const GAME: u64 = 23_320_000_000;
const PORT: u64 = 230_000_000;
/// The word: how tall, and where its foot is in its own sheet.
const TALL: f32 = 122.0;
const FOOT: f32 = 300.0;
/// The middle, the width of the list, the left and right edge of the bar.
const X: f32 = W / 2.0;
const WIDE: f32 = 346.0;
const EDGE: f32 = 36.0;
/// From the word's foot to the foot of the line under it, and from there to a second, smaller one.
const LINE: f32 = 60.0;
const NEXT: f32 = 25.0;
/// From one line of the list to the next.
const ROW: f32 = 38.0;
/// From one save to the next, and how wide one is.
const SAVE: f32 = 27.0;
const COLUMN: f32 = 262.0;
/// So many mods are shown at once.
const SEEN: usize = 27;
/// The list of all mods there are: where it begins, from one picture to the next, from one row to the next, and how round a picture's corners are.
const SHELF: f32 = 98.0;
const ACROSS: f32 = FACE.0 + 16.0;
const DOWN: f32 = FACE.1 + 56.0;
const ROUND: f32 = 12.0;
/// The mods on the Switch: from one to the next, and how large the picture beside each is.
const STEP: f32 = 66.0;
const MARK: (f32, f32) = (86.0, 54.0);
/// A mod's own page: where the right side begins, and how wide it is.
const SIDE: f32 = EDGE + SHOT.0 + 36.0;
const BESIDE: f32 = W - EDGE - SIDE;
/// All of them, the newest, by what they change, and those on the Switch.
const TABS: usize = 7;
const THERE: usize = TABS - 1;

const TITLE: f32 = 31.0;
const BODY: f32 = 14.0;
const PRESS: f32 = 15.0;
/// How light a word is: what explains, what can be pressed, what matters.
const DIM: f32 = 0.6;
const ICE: f32 = 0.75;
const FULL: f32 = 1.0;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Id {
    Name,
    Back,
    Minimize,
    Close,
    Language,
    PickFile,
    PickFolder,
    Keys,
    Out,
    What,
    Voices,
    Films,
    Build,
    Stop,
    Stay,
    Leave,
    Show,
    How,
    Again,
    Retry,
    Elsewhere,
    Report,
    Icon,
    IconBack,
    Saves,
    /// One of the saves, by its place in the list.
    Save(u8),
    Send,
    SaveFolder,
    Mods,
    Mod(u8),
    /// To the mods before those shown, and to those behind them.
    Before,
    Behind,
    /// A mod of the list, by its number there: to its own page; what can be done with it now; not at all any more; its page in the player's browser.
    Face(u32),
    Go(u32),
    Off(u32),
    Site(u32),
    Tab(u8),
    Search,
    /// On a mod's own page: what the left side shows, one of the pictures, the one before and the next, one of the archives, one of the parts, once more.
    Side(u8),
    Shot(u8),
    Shots(bool),
    Pack(u8),
    Part(u16),
    Ask,
    /// A mod on the Switch, by its place in the list: to its page, on or off, up, down, away.
    Row(u8),
    On(u8),
    Up(u8),
    Down(u8),
    Away(u8),
    /// A mod of the player's own; the list once more.
    Own,
    Relist,
}

/// How far the saves are, or the mods.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Moving {
    List,
    Looking,
    Going,
    There,
    NoSwitch,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum State {
    Empty,
    Looking,
    Ready,
    Building,
    Done,
    Failed,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Page {
    Main,
    How,
    Saves,
    Mods,
}

/// What the program knows; the scene only shows it.
pub struct Model {
    pub state: State,
    pub lang: Lang,
    pub path: PathBuf,
    /// Every part came out as the reference says.
    pub matched: bool,
    pub addons: u32,
    /// Room on the disk for the port alone and for the whole game; and how much of the archives lies packed in the dump.
    pub need: [u64; 2],
    pub packed: u64,
    /// These add-ons and the usual icon make the title that is known everywhere.
    pub usual: bool,
    /// The port brings the locked headers of the game's own content along; without them the whole title takes keys.
    pub sealed: bool,
    pub keys: Option<PathBuf>,
    /// The key file was not where it usually lies: the player has been asked for it.
    pub asked: bool,
    pub out: PathBuf,
    pub free: u64,
    /// The game and the port, or the port alone.
    pub whole: bool,
    /// What of the whole game is to be smaller.
    pub small: Choice,
    /// The window was asked to close in the middle of a build.
    pub leaving: bool,
    /// The player said where; until then it is the best place found.
    pub out_chosen: bool,
    /// The dump was opened once and found right.
    pub opened: bool,
    /// The player's own icon.
    pub own: Option<Own>,
    pub step: usize,
    /// All of the work, 0 to 1.
    pub progress: f32,
    pub left: Option<f64>,
    pub result: String,
    pub size: u64,
    pub trouble: Option<engine::Fail>,
    /// The saves found or given, and whether each is to go.
    pub saves: Vec<(engine::saves::Save, bool)>,
    /// The mods given, and whether each is to go; what was wrong with the last one that is none.
    pub mods: Vec<(engine::mods::Mod, bool)>,
    pub wrong: Option<engine::mods::Wrong>,
    pub moving: Moving,
    pub moved: f32,
    /// All the mods there are.
    pub shelf: Shelf,
}

impl Model {
    /// The page of mods shows what the player has given, not the list of all there are.
    pub fn given(&self) -> bool {
        self.moving != Moving::List || !self.mods.is_empty() || self.wrong.is_some()
    }

    pub fn chosen(&self) -> usize {
        self.saves.iter().filter(|s| s.1).count()
    }

    pub fn chosen_mods(&self) -> usize {
        self.mods.iter().filter(|s| s.1).count()
    }

    pub fn needs_keys(&self) -> bool {
        self.own.is_some() || !self.usual || self.whole && !self.sealed
    }

    /// The room that what is chosen takes on the disk.
    pub fn needs(&self) -> u64 {
        if self.whole { self.need[1].saturating_sub(small::less(self.small)) + small::aside(self.small) } else { self.need[0] }
    }

    fn tight(&self) -> bool {
        self.free < self.needs()
    }
}

/// A value on its way from one number to another.
#[derive(Clone, Copy)]
struct Glide {
    from: f32,
    to: f32,
    start: f64,
    time: f64,
}

impl Glide {
    const fn at(v: f32) -> Self {
        Self { from: v, to: v, start: 0.0, time: 0.0 }
    }

    fn get(&self, now: f64) -> f32 {
        if self.time <= 0.0 || now >= self.start + self.time {
            return self.to;
        }
        self.from + (self.to - self.from) * ease(((now - self.start) / self.time) as f32)
    }

    fn go(&mut self, to: f32, now: f64, time: f64) {
        if self.to != to {
            *self = Self { from: self.get(now), to, start: now, time };
        }
    }

    fn moving(&self, now: f64) -> bool {
        self.time > 0.0 && now < self.start + self.time
    }
}

/// The signs before what a press does.
#[derive(Clone, Copy)]
enum Sign {
    Down,
    Cross,
    Tick,
    Stand,
    Go,
    Again,
}

impl Sign {
    /// `y`: the foot of the words behind it.
    fn draw(self, s: &Surface, x: f32, y: f32, a: f32) {
        let (cx, cy) = (x + 5.0, y - 4.6);
        match self {
            Sign::Down => {
                s.stroke(&[(cx, cy - 5.2), (cx, cy + 2.4)], 1.4, a);
                s.stroke(&[(cx - 3.3, cy - 0.7), (cx, cy + 2.6), (cx + 3.3, cy - 0.7)], 1.4, a);
                s.stroke(&[(cx - 4.6, cy + 5.2), (cx + 4.6, cy + 5.2)], 1.4, a);
            }
            Sign::Cross => [-1.0, 1.0].iter().for_each(|k| s.stroke(&[(cx - 3.8, cy - 3.8 * k), (cx + 3.8, cy + 3.8 * k)], 1.4, a)),
            Sign::Tick => s.stroke(&[(x + 0.5, y - 4.4), (x + 3.6, y - 1.3), (x + 9.4, y - 8.0)], 1.4, a),
            Sign::Stand => [-2.4, 2.4].iter().for_each(|k| s.stroke(&[(cx + k, cy - 4.2), (cx + k, cy + 4.2)], 1.7, a)),
            Sign::Go => s.stroke(&[(cx - 3.0, cy - 4.6), (cx + 4.4, cy), (cx - 3.0, cy + 4.6), (cx - 3.0, cy - 4.6)], 1.4, a),
            Sign::Again => {
                let at = |k: f32| (cx + 4.4 * k.cos(), cy + 4.4 * k.sin());
                s.stroke(&(0..=9).map(|i| at(-0.6 + i as f32 * 0.52)).collect::<Vec<_>>(), 1.3, a);
                let (px, py) = at(-0.6);
                s.stroke(&[(px - 3.4, py - 0.4), (px, py), (px + 0.2, py - 3.6)], 1.3, a);
            }
        }
    }
}

fn ease(t: f32) -> f32 {
    1.0 - (1.0 - t.clamp(0.0, 1.0)).powi(3)
}

/// What the fog and the word do follows its goal, quickly at first: nothing of it can be cut off in the middle.
#[derive(Clone, Copy)]
struct Air {
    tide: f32,
    over: f32,
    wrong: f32,
    /// How far below its place in the sheet the word stands.
    down: Option<f32>,
}

type Shown = (State, Page, Lang, bool, bool, Moving, Option<engine::mods::Wrong>, usize, (Stock, usize, Option<u32>, usize));

pub struct Scene {
    pub model: Model,
    pub page: Page,
    pub hover: Option<Id>,
    pub down: Option<Id>,
    pub focus: Option<Id>,
    pub drag: bool,
    pub note: Option<(Id, f64)>,
    /// The first mod shown, if there are more of them than fit.
    top: usize,
    /// Of all mods: which of them, what they are searched for, how far down the page is and is going, and when that was looked at.
    pub tab: usize,
    pub query: String,
    rolled: (f32, f32, f64),
    /// A mod's own page: what its left side shows, how far down it is, how tall all of it is, and how tall each paragraph (of which page).
    pub side: usize,
    read: (f32, f32, f64),
    tall: f32,
    told: (u32, Vec<f32>),
    /// A mod that nobody can fetch again was to go: pressed once more by then, it does.
    pub sure: Option<(u8, f64)>,
    /// Those whose pictures are wanted.
    pub wanted: Vec<usize>,
    /// The words have to be drawn again.
    pub stale: bool,
    hits: Vec<(Id, Rect)>,
    warm: Vec<(Id, Glide)>,
    shown: Option<Shown>,
    since: f64,
    last: f64,
    enter: Glide,
    /// The graphics card has the word.
    signed: bool,
    air: Air,
    said: (u32, String),
}

impl Scene {
    pub fn new(model: Model) -> Self {
        Self {
            model,
            page: Page::Main,
            hover: None,
            down: None,
            focus: None,
            drag: false,
            note: None,
            top: 0,
            tab: 0,
            query: String::new(),
            rolled: (0.0, 0.0, 0.0),
            side: 0,
            read: (0.0, 0.0, 0.0),
            tall: 0.0,
            told: (0, Vec::new()),
            sure: None,
            wanted: Vec::new(),
            stale: true,
            hits: Vec::new(),
            warm: Vec::new(),
            shown: None,
            since: 0.0,
            last: 0.0,
            enter: Glide::at(1.0),
            signed: false,
            air: Air { tide: 0.0, over: 0.0, wrong: 0.0, down: None },
            said: (0, String::new()),
        }
    }

    pub fn hit(&self, x: f32, y: f32) -> Option<Id> {
        self.hits.iter().rev().find(|h| h.1.has(x, y)).map(|h| h.0)
    }

    /// The next thing the keyboard can reach.
    pub fn next_focus(&mut self, back: bool) {
        let n = self.hits.len();
        if n == 0 {
            return;
        }
        let at = self.focus.and_then(|f| self.hits.iter().position(|h| h.0 == f));
        let i = match (at, back) {
            (None, false) => 0,
            (None, true) => n - 1,
            (Some(i), false) => (i + 1) % n,
            (Some(i), true) => (i + n - 1) % n,
        };
        self.focus = Some(self.hits[i].0);
    }

    /// One column of the mods on, or back.
    pub fn turn(&mut self, on: bool) {
        let n = self.model.mods.len();
        if self.page == Page::Mods && n > SEEN {
            self.top = if on { (self.top + SEEN / 3).min((n - SEEN).next_multiple_of(SEEN / 3)) } else { self.top.saturating_sub(SEEN / 3) };
            self.stale = true;
        }
    }

    /// The list of all mods is on the screen, and nothing before it.
    pub fn shelved(&self) -> bool {
        self.page == Page::Mods && !self.drag && !self.model.given() && self.model.shelf.one.is_none() && self.model.shelf.stock == Stock::Here
    }

    /// A mod's own page is.
    pub fn visited(&self) -> bool {
        self.page == Page::Mods && !self.drag && !self.model.given() && self.model.shelf.one.is_some()
    }

    /// Whether what is typed searches the mods: while the list is still on its way, too.
    pub fn typing(&self) -> bool {
        self.shelved() || self.page == Page::Mods && !self.drag && !self.model.given() && self.model.shelf.one.is_none() && self.model.shelf.stock == Stock::Asked
    }

    /// The wheel: so many steps of it, down first.
    pub fn roll(&mut self, by: f32) {
        if self.visited() { self.read.1 += by * 110.0 } else { self.rolled.1 += by * DOWN * 0.72 }
        self.stale = true;
    }

    /// A mod's page, or its other side: from the beginning.
    pub fn open(&mut self, side: usize) {
        (self.side, self.read.0, self.read.1, self.stale) = (side, 0.0, 0.0, true);
    }

    /// Another part of the list, or another search: from its beginning.
    pub fn rewind(&mut self) {
        (self.rolled.0, self.rolled.1, self.stale) = (0.0, 0.0, true);
    }

    pub fn lost_surface(&mut self) {
        (self.stale, self.signed) = (true, false);
    }

    fn heat(&mut self, id: Id, now: f64) -> f32 {
        let on = if self.hover == Some(id) { 1.0 } else { 0.0 };
        match self.warm.iter_mut().find(|w| w.0 == id) {
            Some(w) => {
                w.1.go(on, now, 0.18);
                w.1.get(now)
            }
            None => {
                self.warm.push((id, Glide::at(0.0)));
                0.0
            }
        }
    }

    /// Draws all of it; true while something moves.
    pub fn draw(&mut self, kit: &Kit, s: &mut Surface, now: f64) -> Result<bool> {
        let shelf = &self.model.shelf;
        let is = (self.model.state, self.page, self.model.lang, self.model.leaving, self.drag, self.model.moving, self.model.wrong, self.model.mods.len(), (shelf.stock, self.tab, shelf.one.as_ref().map(|o| o.id), self.side));
        if self.shown != Some(is) {
            if let Some(was) = self.shown {
                s.fog.let_go();
                self.enter = Glide { from: 0.0, to: 1.0, start: now, time: 0.46 };
                if (was.0, was.1, was.8.2) != (is.0, is.1, is.8.2) {
                    (self.hover, self.focus) = (None, None);
                }
            }
            if self.shown.is_none_or(|w| w.0 != is.0) {
                self.since = now;
            }
            (self.shown, self.stale) = (Some(is), true);
        }
        if !self.signed {
            s.sign(kit, WORD, X, FOOT, TALL)?;
            (self.signed, self.stale) = (true, true);
        }
        let warm = self.warm.iter().any(|w| w.1.moving(now));
        let foot = self.foot(kit, s);
        let (moves, counts) = self.follow(now, foot, s.fog.plain);
        let rolls = (self.shelved() || self.visited()) && self.on_its_way(now);
        if self.sure.is_some_and(|s| now >= s.1) {
            (self.sure, self.stale) = (None, true);
        }
        if self.stale || warm || counts || rolls || self.note.is_some() {
            self.stale = warm || rolls;
            s.begin();
            self.words(kit, s, foot, now);
            s.end()?;
        }
        s.fog.draw(&self.look(now, s.fog.plain))?;
        Ok(!s.fog.plain || warm || moves || rolls || self.note.is_some() || self.enter.moving(now))
    }

    /// The word and the fog go after what is asked of them. Whether something is still on its way; whether the number has changed.
    fn follow(&mut self, now: f64, foot: f32, plain: bool) -> (bool, bool) {
        let dt = if plain { 9.0 } else { (now - self.last).clamp(0.0, 9.0) as f32 };
        self.last = now;
        let m = &self.model;
        let t = (now - self.since) as f32;
        let (tide, over, wrong) = match m.state {
            _ if matches!(self.page, Page::Saves | Page::Mods) => match m.moving {
                Moving::Going if m.moved > 0.0 => (m.moved.clamp(0.002, 0.998), 0.0, 0.0),
                Moving::Going | Moving::Looking => (0.0, 0.55 - 0.45 * (t * 4.2).cos(), 0.0),
                Moving::There => (1.0, 0.0, 0.0),
                Moving::List if self.page == Page::Mods && m.wrong.is_some() && !self.drag => (0.0, 0.0, 1.0),
                Moving::List if self.page == Page::Mods && !m.given() && !self.drag && m.shelf.stock == Stock::Asked => (0.0, 0.55 - 0.45 * (t * 4.2).cos(), 0.0),
                Moving::List if self.page == Page::Mods && !m.given() && !self.drag && m.shelf.stock == Stock::Nowhere => (0.0, 0.0, 1.0),
                _ => (0.0, if self.drag { 1.0 } else { 0.0 }, 0.0),
            },
            State::Empty if self.drag => (0.0, 1.0, 0.0),
            State::Empty | State::Ready => (0.0, 0.0, 0.0),
            State::Looking => (0.0, 0.55 - 0.45 * (t * 4.2).cos(), 0.0),
            State::Building => (m.progress.clamp(0.002, 0.998), 0.0, 0.0),
            State::Done => (1.0, 0.0, 0.0),
            State::Failed => (0.0, 0.0, 1.0),
        };
        let a = &mut self.air;
        let mut left = 0.0f32;
        let mut to = |v: &mut f32, goal: f32, rate: f32| {
            *v += (goal - *v) * (1.0 - (-dt * rate).exp());
            if (goal - *v).abs() < 1e-4 {
                *v = goal;
            }
            left = left.max((goal - *v).abs());
        };
        let was = a.tide;
        to(&mut a.tide, tide, if m.state == State::Building { 4.0 } else { 3.0 });
        to(&mut a.over, over, 6.0);
        to(&mut a.wrong, wrong, 4.0);
        // the first time it stands where it belongs at once
        let mut down = a.down.unwrap_or(foot - FOOT);
        to(&mut down, foot - FOOT, 9.0);
        a.down = Some(down);
        (left > 0.0, (m.state == State::Building || m.moving == Moving::Going) && was != a.tide)
    }

    fn look(&self, now: f64, plain: bool) -> Look {
        let e = self.enter.get(now);
        let part = |a: f32, b: f32| ease((self.enter_part(now) - a) / (b - a));
        Look {
            // (it begins in the middle of its way: at 0 the fog is a pattern)
            time: 31.0 + if plain { 0.0 } else { (now % 36000.0) as f32 },
            tide: self.air.tide,
            over: self.air.over,
            wrong: self.air.wrong,
            down: self.air.down.unwrap_or(0.0),
            words: if e >= 1.0 { Veil(0.0, 1.0) } else { Veil(9.0 * (1.0 - part(0.22, 1.0)), part(0.22, 1.0)) },
            gone: if e >= 1.0 { Veil(0.0, 0.0) } else { Veil(9.0 * part(0.0, 0.55), 1.0 - part(0.0, 0.55)) },
        }
    }

    fn enter_part(&self, now: f64) -> f32 {
        if self.enter.time <= 0.0 { 1.0 } else { ((now - self.enter.start) / self.enter.time).clamp(0.0, 1.0) as f32 }
    }

    fn mark(&mut self, s: &Surface, id: Id, r: Rect, radius: f32) {
        if self.focus == Some(id) {
            s.ring(r, radius);
        }
        self.hits.push((id, r));
    }

    /// Words to press, side by side on the axis. `lit`: one that matters more than the rest.
    fn presses(&mut self, kit: &Kit, s: &Surface, y: f32, all: &[(Id, &str)], lit: bool, on: bool, now: f64) {
        const GAP: f32 = 30.0;
        let wide = |w: &str| kit.width(w, Face::Strong, PRESS);
        let mut x = X - (all.iter().map(|a| wide(a.1)).sum::<f32>() + GAP * (all.len() - 1) as f32) / 2.0;
        for (id, words) in all {
            let w = wide(words);
            let h = if on { self.heat(*id, now) } else { 0.0 };
            let rest = if !on { 0.4 } else if lit { 0.92 } else { ICE };
            let press = if self.down == Some(*id) { 0.12 } else { 0.0 };
            s.text(kit, words, x, y, Face::Strong, PRESS, Align::Left, rest + (FULL - rest) * h - press);
            if on {
                // (a good deal larger than it looks: a word is a small thing to hit)
                self.mark(s, *id, Rect { x: x - GAP / 2.0, y: y - 26.0, w: w + GAP, h: 42.0 }, 10.0);
            }
            x += w + GAP;
        }
    }

    /// The list: what it is on the left, what is chosen on the right; each line to be pressed whole. `y`: the foot of the first.
    fn rows(&mut self, kit: &Kit, s: &Surface, y: f32, rows: &[(Id, &str, String)], now: f64) {
        let (left, right) = (X - WIDE / 2.0, X + WIDE / 2.0);
        for (i, (id, name, value)) in rows.iter().enumerate() {
            let y = s.snap(y + ROW * i as f32);
            let h = self.heat(*id, now);
            if i > 0 {
                s.hairline(left, right, y - 24.0, 0.10);
            }
            let w = s.text(kit, name, left, y, Face::Text, BODY, Align::Left, DIM + 0.15 * h);
            let own = *id == Id::Icon && self.model.own.is_some();
            let room = if own { 24.0 } else { 0.0 };
            let value = kit.shorten(value, Face::Text, BODY, WIDE - w - 24.0 - room);
            s.text(kit, &value, right - room, y, Face::Text, BODY, Align::Right, 0.94 + 0.06 * h);
            self.mark(s, *id, Rect { x: left - 10.0, y: y - 23.0, w: WIDE + 20.0, h: ROW - 2.0 }, 10.0);
            if own {
                self.icon_back(s, right - 5.0, y - 5.0, now);
            }
        }
    }

    fn title(&self, kit: &Kit, s: &Surface, words: &str, foot: f32) {
        let size = TITLE.min(TITLE * (W - 160.0) / kit.width(words, Face::Thin, TITLE).max(1.0));
        s.text(kit, words, X, foot + LINE, Face::Thin, size, Align::Middle, FULL);
    }

    fn small(&self, kit: &Kit, s: &Surface, words: &str, foot: f32) {
        s.text(kit, &kit.shorten(words, Face::Count, BODY, W - 160.0), X, foot + LINE + NEXT, Face::Count, BODY, Align::Middle, DIM);
    }

    /// The lines of the list as they are now.
    fn list(&self, t: &'static Words) -> Vec<(Id, &'static str, String)> {
        let m = &self.model;
        let mut rows = Vec::new();
        if m.needs_keys() && (m.keys.is_none() || m.asked) {
            let name = m.keys.as_ref().and_then(|k| k.file_name()).map(|n| n.to_string_lossy().into_owned());
            rows.push((Id::Keys, t.keys, name.unwrap_or_else(|| t.keys_need.into())));
        }
        rows.push((Id::What, t.what, if m.whole { text::large(m.lang, t.what_whole, GAME - small::less(m.small)) } else { text::large(m.lang, t.what_port, PORT) }));
        if m.whole {
            rows.push((Id::Voices, t.voices, t.voices_of[m.small.voices as usize].into()));
            rows.push((Id::Films, t.films, t.films_of[m.small.films as usize].into()));
        }
        let out = m.out.display().to_string();
        rows.push((Id::Out, t.out, if m.tight() { format!("{out}, {}", t.tight) } else { out }));
        rows.push((Id::Icon, t.icon, m.own.as_ref().map_or(t.icon_usual.into(), |o| o.name.clone())));
        rows
    }

    /// Where the word's foot has to be so that it and all under it stand in the middle of the window.
    fn foot(&self, kit: &Kit, s: &Surface) -> f32 {
        let t = text::words(self.model.lang);
        let m = &self.model;
        if self.shelved() || self.visited() {
            // the word gives way: up and out of the window
            return -58.0;
        }
        let under = match (self.page, m.state) {
            (Page::Mods, _) if !self.drag && !m.given() => LINE + if m.shelf.stock == Stock::Asked { 0.0 } else { 56.0 },
            (Page::How, _) => LINE + 40.0 + ROW * (t.how_steps.len() - 1) as f32 + 52.0,
            (Page::Saves | Page::Mods, _) if self.drag || m.moving == Moving::Looking => LINE,
            (Page::Mods, _) if m.moving == Moving::Going => LINE + NEXT,
            (Page::Saves, _) if m.moving == Moving::Going => LINE,
            (Page::Saves | Page::Mods, _) => match m.moving {
                Moving::NoSwitch => LINE + self.no_switch(kit, s, t) + 56.0,
                Moving::List if self.rows_of() > 0 => LINE + 38.0 + self.save_row() * (self.half() - 1) as f32 + if self.under_the_list(t).is_empty() { 0.0 } else { 36.0 } + 46.0,
                _ => LINE + NEXT + 53.0,
            },
            (_, State::Empty) if self.drag => LINE,
            (_, State::Empty) => LINE + 56.0,
            (_, State::Looking) => LINE,
            (_, State::Ready) => LINE + 44.0 + ROW * (self.list(t).len() - 1) as f32 + 54.0,
            (_, State::Building) if m.leaving => LINE + 56.0,
            (_, State::Building | State::Done) => LINE + NEXT + 53.0,
            (_, State::Failed) => LINE + self.reason(kit, s).1 + 56.0,
        };
        s.snap((H - TALL - under) / 2.0 + TALL)
    }

    /// How many things the page's list has: none if there is something wrong to tell of.
    fn rows_of(&self) -> usize {
        match self.page {
            Page::Mods if self.model.wrong.is_some() => 0,
            Page::Mods => self.model.mods.len().min(SEEN),
            _ => self.model.saves.len(),
        }
    }

    /// What there is to say under the list.
    fn under_the_list(&self, t: &'static Words) -> &'static str {
        match self.page {
            Page::Mods if self.model.mods.iter().any(|m| m.1 && m.0.part) => t.mod_part,
            Page::Mods => "",
            _ => t.other_port,
        }
    }

    /// How many saves stand below each other: a long list has two columns, that of both stories three.
    fn half(&self) -> usize {
        let n = self.rows_of();
        n.div_ceil(if n > 18 { 3 } else if n > 6 { 2 } else { 1 }).max(1)
    }

    /// From one save to the next: thirty of them still leave room for the buttons.
    fn save_row(&self) -> f32 {
        SAVE.min(9.0 * SAVE / self.half() as f32)
    }

    fn no_switch(&self, kit: &Kit, s: &Surface, t: &Words) -> f32 {
        s.para(kit, t.no_switch_way, 0.0, 0.0, 460.0, BODY, 0.0) + 6.0
    }

    /// The player's saves: which of them, and on to the Switch.
    fn saves(&mut self, kit: &Kit, s: &Surface, t: &'static Words, foot: f32, now: f64) {
        let l = self.model.lang;
        match self.model.moving {
            _ if self.drag => self.title(kit, s, t.release, foot),
            Moving::Going | Moving::Looking => self.title(kit, s, t.moving, foot),
            Moving::There => {
                self.title(kit, s, t.done, foot);
                self.small(kit, s, t.moved, foot);
                self.presses(kit, s, foot + LINE + 53.0 + NEXT, &[(Id::Back, t.back)], false, true, now);
            }
            Moving::NoSwitch => {
                let tall = self.no_switch(kit, s, t);
                self.title(kit, s, t.no_switch, foot);
                s.para(kit, t.no_switch_way, X - 230.0, foot + LINE + 14.0, 460.0, BODY, DIM);
                self.presses(kit, s, foot + LINE + 56.0 + tall, &[(Id::Send, t.retry), (Id::SaveFolder, t.to_folder), (Id::Back, t.back)], false, true, now);
            }
            Moving::List if self.model.saves.is_empty() => {
                self.title(kit, s, t.no_saves, foot);
                self.small(kit, s, t.no_saves_way, foot);
                self.presses(kit, s, foot + LINE + 53.0 + NEXT, &[(Id::Back, t.back)], false, true, now);
            }
            Moving::List => {
                let n = self.model.chosen();
                self.title(kit, s, &text::saves(l, n), foot);
                let (half, row) = (self.half(), self.save_row());
                let columns = self.model.saves.len().div_ceil(half) as f32;
                for i in 0..self.model.saves.len() {
                    let x = X - (COLUMN + 44.0) * columns / 2.0 + 22.0 + (COLUMN + 44.0) * (i / half) as f32;
                    self.save(kit, s, t, i, x, foot + LINE + 38.0 + row * (i % half) as f32, now);
                }
                let y = foot + LINE + 38.0 + row * (half - 1) as f32 + 36.0;
                s.text(kit, t.other_port, X, y, Face::Count, 12.5, Align::Middle, 0.42);
                self.presses(kit, s, y + 46.0, &[(Id::Send, t.to_switch), (Id::Back, t.back)], true, n > 0, now);
            }
        }
    }

    /// Mods: what was given, and on to the Switch.
    fn mods(&mut self, kit: &Kit, s: &Surface, t: &'static Words, foot: f32, now: f64) {
        let l = self.model.lang;
        let give = [(Id::PickFile, t.pick_file), (Id::PickFolder, t.pick_folder), (Id::Back, t.back)];
        match self.model.moving {
            _ if self.drag => self.title(kit, s, t.release, foot),
            _ if self.visited() => self.one(kit, s, t, now),
            _ if !self.model.given() => match self.model.shelf.stock {
                Stock::Here => self.shelf(kit, s, t, now),
                Stock::Asked => self.title(kit, s, t.listing, foot),
                Stock::Nowhere => {
                    self.title(kit, s, t.nowhere, foot);
                    self.presses(kit, s, foot + LINE + 56.0, &[(Id::Relist, t.retry), (Id::Own, t.own_mod), (Id::Back, t.back)], false, true, now);
                }
            },
            Moving::Looking => self.title(kit, s, t.looking, foot),
            Moving::Going => {
                self.title(kit, s, t.moving, foot);
                if self.model.moved > 0.0 {
                    self.small(kit, s, &format!("{} %", (self.air.tide.min(self.model.moved) * 100.0).floor() as u32), foot);
                }
            }
            Moving::There => {
                self.title(kit, s, t.done, foot);
                self.small(kit, s, t.mods_there, foot);
                self.presses(kit, s, foot + LINE + 53.0 + NEXT, &[(Id::Back, t.back)], false, true, now);
            }
            Moving::NoSwitch => {
                let tall = self.no_switch(kit, s, t);
                self.title(kit, s, t.no_switch, foot);
                s.para(kit, t.no_switch_way, X - 230.0, foot + LINE + 14.0, 460.0, BODY, DIM);
                self.presses(kit, s, foot + LINE + 56.0 + tall, &[(Id::Send, t.retry), (Id::SaveFolder, t.to_folder), (Id::Back, t.back)], false, true, now);
            }
            Moving::List if self.rows_of() == 0 => {
                let (a, b) = self.model.wrong.map_or((t.drop_mod, t.mod_kinds), |w| text::unfit(l, w));
                self.title(kit, s, a, foot);
                self.small(kit, s, b, foot);
                self.presses(kit, s, foot + LINE + 53.0 + NEXT, &give, false, true, now);
            }
            Moving::List => {
                let n = self.model.chosen_mods();
                self.title(kit, s, &text::mods(l, n), foot);
                let rows = self.model.mods.iter().enumerate().map(|(i, m)| (Id::Mod(i as u8), m.0.name.clone(), m.0.bytes, Some(m.1))).collect::<Vec<_>>();
                let mut y = self.pack(kit, s, &rows, foot, now);
                let word = self.under_the_list(t);
                if !word.is_empty() {
                    y += 36.0;
                    s.text(kit, word, X, y, Face::Count, 12.5, Align::Middle, 0.42);
                }
                self.presses(kit, s, y + 46.0, &[(Id::Send, t.to_switch), (Id::Back, t.back)], true, n > 0, now);
            }
        }
    }

    /// Rows to choose from, in as many columns as they take; the foot of the lowest.
    fn pack(&mut self, kit: &Kit, s: &Surface, rows: &[(Id, String, u64, Option<bool>)], foot: f32, now: f64) -> f32 {
        let (half, row) = (self.half(), self.save_row());
        let columns = self.rows_of().div_ceil(half) as f32;
        let wide = if columns > 2.0 { 238.0 } else if columns > 1.0 { COLUMN } else { WIDE };
        if self.top >= rows.len() {
            self.top = 0;
        }
        for (i, r) in rows[self.top..].iter().take(SEEN).enumerate() {
            let x = X - (wide + 44.0) * columns / 2.0 + 22.0 + (wide + 44.0) * (i / half) as f32;
            self.one_mod(kit, s, r, x, wide, foot + LINE + 38.0 + row * (i % half) as f32, now);
        }
        for (id, x, k, on) in [(Id::Before, 20.0, -1.0, self.top > 0), (Id::Behind, W - 20.0, 1.0, self.top + SEEN < rows.len())] {
            if on {
                let (y, h) = (foot + LINE + 33.0 + row * (half - 1) as f32 / 2.0, self.heat(id, now));
                s.stroke(&[(x - 3.5 * k, y - 8.0), (x + 3.5 * k, y), (x - 3.5 * k, y + 8.0)], 1.6, DIM + (FULL - DIM) * h);
                self.mark(s, id, Rect { x: x - 16.0, y: y - 40.0, w: 32.0, h: 80.0 }, 10.0);
            }
        }
        foot + LINE + 38.0 + row * (half - 1) as f32
    }

    /// One of them: its name and size; `on`: whether it is to go, where several may.
    fn one_mod(&mut self, kit: &Kit, s: &Surface, (id, name, bytes, on): &(Id, String, u64, Option<bool>), x: f32, wide: f32, y: f32, now: f64) {
        let (y, h) = (s.snap(y), self.heat(*id, now));
        let a = match on {
            Some(true) => 0.94,
            Some(false) => 0.34,
            None => 0.78,
        } + 0.06 * h;
        let from = if on.is_some() { 26.0 } else { 0.0 };
        if *on == Some(true) {
            s.stroke(&[(x + 1.0, y - 5.0), (x + 4.5, y - 1.5), (x + 11.0, y - 9.0)], 1.4, a);
        }
        // three columns leave room for the names alone
        let size = if wide < COLUMN { 0.0 } else { 18.0 + s.text(kit, &text::megabytes(self.model.lang, *bytes), x + wide, y, Face::Count, BODY, Align::Right, a * 0.7) };
        s.text(kit, &kit.cut(name, Face::Text, BODY, wide - from - size), x + from, y, Face::Text, BODY, Align::Left, a);
        self.mark(s, *id, Rect { x: x - 8.0, y: y - 18.0, w: wide + 16.0, h: SAVE }, 8.0);
    }

    /// The page goes after the wheel. Whether it is still on its way.
    fn on_its_way(&mut self, now: f64) -> bool {
        let tall = match () {
            _ if self.visited() => self.tall,
            _ if self.tab == THERE => self.model.shelf.rows().len() as f32 * STEP + 40.0,
            _ => self.shelf_order().len().div_ceil(4) as f32 * DOWN + 26.0,
        };
        let most = (tall + SHELF - H).max(0.0);
        let (at, to, was) = if self.visited() { &mut self.read } else { &mut self.rolled };
        *to = to.clamp(0.0, most);
        let dt = (now - *was).clamp(0.0, 0.1) as f32;
        *was = now;
        *at += (*to - *at) * (1.0 - (-dt * 13.0).exp());
        if (*to - *at).abs() < 0.3 {
            let there = *at == *to;
            *at = *to;
            return !there;
        }
        true
    }

    /// Those of all mods that are asked for, in their order.
    fn shelf_order(&self) -> Vec<usize> {
        let words: Vec<String> = self.query.to_lowercase().split_whitespace().map(String::from).collect();
        let tab = self.tab;
        self.model.shelf.sorted(tab == 1, |i| {
            let named = || {
                let n = format!("{} {}", i.name, i.by).to_lowercase();
                words.iter().all(|w| n.contains(w.as_str()))
            };
            (match tab {
                2 => i.kind == Kind::People,
                3 => i.kind == Kind::Look,
                4 => i.kind == Kind::Films,
                5 => i.kind == Kind::Rest,
                THERE => matches!(i.at, At::Waits | At::Loads(..) | At::Stands(_) | At::Held | At::Goes(_)),
                _ => true,
            }) && named()
        })
    }

    /// All the mods there are: a picture each. Pressed, it goes to the Switch, and the light rises in it as it does in the word while a game is built.
    fn shelf(&mut self, kit: &Kit, s: &Surface, t: &'static Words, now: f64) {
        self.search(kit, s, t, now);
        let mut x = EDGE;
        for (i, name) in t.tabs.iter().enumerate() {
            let id = Id::Tab(i as u8);
            let (h, on) = (self.heat(id, now), self.tab == i);
            let w = s.text(kit, name, x, 82.0, Face::Strong, 14.0, Align::Left, if on { FULL } else { 0.52 + 0.3 * h });
            self.mark(s, id, Rect { x: x - 9.0, y: 62.0, w: w + 18.0, h: 32.0 }, 8.0);
            x += w + 20.0;
        }
        let mut x = W - EDGE;
        for (id, name) in [(Id::Back, t.back), (Id::Own, t.own_mod)] {
            let h = self.heat(id, now);
            let w = s.text(kit, name, x, 82.0, Face::Strong, 14.0, Align::Right, ICE + (FULL - ICE) * h);
            self.mark(s, id, Rect { x: x - w - 9.0, y: 62.0, w: w + 18.0, h: 32.0 }, 8.0);
            x -= w + 20.0;
        }
        if self.tab == THERE {
            self.on_switch(kit, s, t, now);
        } else {
            let order = self.shelf_order();
            let at = self.rolled.0;
            let place = |n: usize| (EDGE + ACROSS * (n % 4) as f32, SHELF + 12.0 + DOWN * (n / 4) as f32 - at);
            let first = ((at - DOWN) / DOWN).max(0.0) as usize * 4;
            // the pictures on the page, and those of the next row
            self.wanted = order.iter().copied().skip(first).take(24).collect();
            s.keep_faces(|id| self.model.shelf.faces.contains_key(&id));
            let faded = s.fading(SHELF - 6.0, 16.0).is_ok();
            for (n, &i) in order.iter().enumerate().skip(first).take(20) {
                let (x, y) = place(n);
                if y < H {
                    self.card(kit, s, t, i, x, y, now);
                }
            }
            if faded {
                s.clear();
            }
            if order.is_empty() {
                s.para(kit, t.nothing, X - 230.0, H / 2.0 - 14.0, 460.0, BODY, DIM);
            }
        }
        if self.model.shelf.all.iter().any(|i| i.at == At::Held) && !self.model.shelf.switch {
            // on a strip of its own: the pictures go on beneath it
            let w = kit.width(t.plug, Face::Text, 13.0);
            s.under(Rect { x: X - w / 2.0 - 22.0, y: H - 52.0, w: w + 44.0, h: 34.0 }, 17.0);
            s.text(kit, t.plug, X, H - 30.5, Face::Text, 13.0, Align::Middle, 0.96);
        }
    }

    /// The mods on the Switch, the one that wins over the others first: on or off, up, down, away. Before them those that are on their way there.
    fn on_switch(&mut self, kit: &Kit, s: &Surface, t: &'static Words, now: f64) {
        let coming = if self.query.trim().is_empty() { self.shelf_order() } else { Vec::new() };
        let words: Vec<String> = self.query.to_lowercase().split_whitespace().map(String::from).collect();
        let rows = self.model.shelf.rows();
        let name = |m: &Shelf, r: &shop::Row| {
            let own = m.there[r.folders[0]].0.clone();
            r.id.and_then(|i| m.of(i)).map_or_else(|| shop::plainly(&own).to_string(), |i| i.name.clone())
        };
        let seen: Vec<usize> = (0..rows.len()).filter(|&n| words.is_empty() || words.iter().all(|w| name(&self.model.shelf, &rows[n]).to_lowercase().contains(w.as_str()))).collect();
        let numbers: Vec<u32> = rows.iter().filter_map(|r| r.id).collect();
        self.wanted = (0..self.model.shelf.all.len()).filter(|&i| numbers.contains(&self.model.shelf.all[i].id) || coming.contains(&i)).collect();
        s.keep_faces(|id| self.model.shelf.faces.contains_key(&id));
        let faded = s.fading(SHELF - 6.0, 16.0).is_ok();
        let mut y = SHELF + 8.0 - self.rolled.0;
        for i in coming {
            let id = self.model.shelf.all[i].id;
            if !numbers.contains(&id) {
                let (h, go) = (self.heat(Id::Face(id), now), self.heat(Id::Go(id), now));
                let v = &self.model.shelf.all[i];
                let (at, by, title) = (v.at, v.by.clone(), v.name.clone());
                self.mark_of(s, Some(id), y, 0.88 + 0.12 * h);
                let x = EDGE + MARK.0 + 18.0;
                s.text(kit, &kit.cut(&title, Face::Text, BODY, 460.0), x, y + 24.0, Face::Text, BODY, Align::Left, 0.9 + 0.1 * h);
                self.state(kit, s, t, x, y + 44.0, 460.0, at, &by, self.model.shelf.newer(id), h, go);
                self.reach(s, Id::Face(id), Rect { x: EDGE - 8.0, y: y - 6.0, w: 600.0, h: STEP - 2.0 });
                self.reach(s, Id::Go(id), Rect { x: x - 8.0, y: y + 30.0, w: 200.0, h: 24.0 });
                self.cross(s, Id::Off(id), W - EDGE - 8.0, y + 27.0, 0.3 + 0.5 * h, now);
                y += STEP;
            }
        }
        for (k, &n) in seen.iter().enumerate() {
            if y > SHELF - STEP && y < H {
                let title = name(&self.model.shelf, &rows[n]);
                self.row(kit, s, t, &rows[n], n, &title, (k > 0 || n > 0, n + 1 < rows.len()), y, now);
            }
            y += STEP;
        }
        if faded {
            s.clear();
        }
        if rows.is_empty() && y < SHELF + 9.0 {
            let word = if self.query.is_empty() && !self.model.shelf.switch { t.no_switch_way } else { t.nothing };
            s.para(kit, word, X - 230.0, H / 2.0 - 14.0, 460.0, BODY, DIM);
        }
    }

    /// The small picture before a line.
    fn mark_of(&self, s: &Surface, id: Option<u32>, y: f32, a: f32) {
        let r = Rect { x: EDGE, y, w: MARK.0, h: MARK.1 };
        match id.and_then(|i| self.model.shelf.faces.get(&i).map(|f| (i, &f.0))) {
            Some((i, f)) => s.face(i, f, r, 8.0, a, 1.0),
            None => s.fill(r, 8.0, 0.07),
        }
    }

    /// One mod on the Switch. `n`: its place; `ways`: whether it can go up, and down.
    #[allow(clippy::too_many_arguments)]
    fn row(&mut self, kit: &Kit, s: &Surface, t: &'static Words, r: &shop::Row, n: usize, title: &str, ways: (bool, bool), y: f32, now: f64) {
        let k = n as u8;
        let on = r.on(&self.model.shelf.there);
        let h = [Id::Row(k), Id::On(k), Id::Up(k), Id::Down(k), Id::Away(k)].map(|i| self.heat(i, now));
        let near = h.iter().fold(0.0f32, |a, b| a.max(*b));
        let lit = if on { 1.0 } else { 0.38 };
        self.mark_of(s, r.id, y, lit * (0.86 + 0.14 * h[0]));
        let x = EDGE + MARK.0 + 18.0;
        s.text(kit, &kit.cut(title, Face::Text, BODY, 460.0), x, y + 24.0, Face::Text, BODY, Align::Left, lit * (0.92 + 0.08 * h[0]));
        // what a press would do; else which parts of it are on, or whose it is
        let parts = || r.folders.iter().map(|&i| &self.model.shelf.there[i]).filter(|f| f.1).map(|f| shop::plainly(&f.0).to_string()).collect::<Vec<_>>();
        let sure = self.sure.is_some_and(|s| s.0 == k && now < s.1);
        let small = match () {
            _ if sure => t.sure.to_string(),
            _ if h[1] > 0.5 => (if on { t.turn_off } else { t.turn_on }).to_string(),
            _ if h[2] > 0.5 || h[3] > 0.5 => t.wins.to_string(),
            _ if h[4] > 0.5 => t.remove.to_string(),
            _ if r.id.is_some_and(|i| self.model.shelf.newer(i)) => t.newer.to_string(),
            _ if !on => t.off.to_string(),
            _ if r.folders.len() > 1 => parts().iter().map(|p| p.strip_prefix(&title.chars().take(26).collect::<String>()).unwrap_or(p).trim_start_matches([',', ' ']).to_string()).filter(|p| !p.is_empty()).collect::<Vec<_>>().join(" · "),
            _ => r.id.and_then(|i| self.model.shelf.of(i)).map(|i| i.by.clone()).unwrap_or_default(),
        };
        s.text(kit, &kit.cut(&small, Face::Count, 12.5, 460.0), x, y + 44.0, Face::Count, 12.5, Align::Left, if sure || near > 0.5 && h[0] < 0.5 { 0.9 } else { 0.5 });
        self.reach(s, Id::Row(k), Rect { x: EDGE - 8.0, y: y - 6.0, w: 600.0, h: STEP - 2.0 });
        let (cy, quiet) = (s.snap(y + 27.0), 0.22 + 0.4 * near);
        self.cross(s, Id::Away(k), W - EDGE - 8.0, cy, quiet, now);
        for (id, cx, up, may) in [(Id::Down(k), W - EDGE - 50.0, 1.0, ways.1), (Id::Up(k), W - EDGE - 84.0, -1.0, ways.0)] {
            if may {
                let a = quiet + (FULL - quiet) * self.heat(id, now);
                s.stroke(&[(cx - 5.0, cy - 2.6 * up), (cx, cy + 2.6 * up), (cx + 5.0, cy - 2.6 * up)], 1.4, a);
                self.reach(s, id, Rect { x: cx - 17.0, y: cy - 20.0, w: 34.0, h: 40.0 });
            }
        }
        // on: a ring with a tick in it
        let (cx, a) = (W - EDGE - 130.0, if on { 0.92 } else { 0.5 } + 0.08 * h[1]);
        s.circle(cx, cy, 9.0, 1.3, if on { a * 0.8 } else { a });
        if on {
            s.stroke(&[(cx - 4.0, cy + 0.2), (cx - 1.0, cy + 3.2), (cx + 4.4, cy - 3.2)], 1.5, a);
        }
        self.reach(s, Id::On(k), Rect { x: cx - 20.0, y: cy - 20.0, w: 40.0, h: 40.0 });
    }

    fn cross(&mut self, s: &Surface, id: Id, x: f32, y: f32, rest: f32, now: f64) {
        let a = rest + (FULL - rest) * self.heat(id, now);
        for k in [-1.0, 1.0] {
            s.stroke(&[(x - 4.4, y - 4.4 * k), (x + 4.4, y + 4.4 * k)], 1.3, a);
        }
        self.reach(s, id, Rect { x: x - 17.0, y: y - 20.0, w: 34.0, h: 40.0 });
    }

    /// A place to press, as much of it as is on the page.
    fn reach(&mut self, s: &Surface, id: Id, r: Rect) {
        let top = r.y.max(SHELF);
        if r.y + r.h > top {
            self.mark(s, id, Rect { y: top, h: r.y + r.h - top, ..r }, ROUND);
        }
    }

    /// One mod: its picture, its name, and whose it is or how far it has come.
    fn card(&mut self, kit: &Kit, s: &Surface, t: &'static Words, i: usize, x: f32, y: f32, now: f64) {
        let (id, at) = (self.model.shelf.all[i].id, self.model.shelf.all[i].at);
        let (h, go) = (self.heat(Id::Face(id), now), self.heat(Id::Go(id), now));
        let r = Rect { x, y, w: FACE.0, h: FACE.1 };
        // how much of the picture has its light
        let lit = match at {
            At::Waits => 0.0,
            At::Loads(v, _) | At::Stands(v) => v * 0.5,
            At::Held => 0.5,
            At::Goes(v) => 0.5 + v * 0.5,
            _ => 1.0,
        };
        let m = &self.model.shelf;
        match m.faces.get(&id) {
            Some((face, _)) => {
                let (a, near) = (if at == At::Unfit { 0.3 } else { 0.88 + 0.12 * h }, 1.0 + 0.035 * h);
                if lit < 1.0 {
                    s.face(id, face, r, ROUND, 0.26, near);
                    s.within(Rect { x, y: y + r.h * (1.0 - lit), w: r.w, h: r.h * lit });
                    s.face(id, face, r, ROUND, a, near);
                    s.out();
                } else {
                    s.face(id, face, r, ROUND, a, near);
                }
            }
            None => s.fill(r, ROUND, 0.07 + 0.04 * h),
        }
        let v = &m.all[i];
        s.text(kit, &kit.cut(&v.name, Face::Text, BODY, FACE.0 - 4.0), x + 2.0, y + FACE.1 + 21.0, Face::Text, BODY, Align::Left, 0.9 + 0.1 * h);
        let by = v.by.clone();
        self.state(kit, s, t, x + 2.0, y + FACE.1 + 39.0, FACE.0 - 4.0, at, &by, m.newer(id), h, go);
        self.reach(s, Id::Face(id), Rect { h: FACE.1 + 27.0, ..r });
        self.reach(s, Id::Go(id), Rect { x: x - 4.0, y: y + FACE.1 + 27.0, w: FACE.0 + 8.0, h: 21.0 });
    }

    /// The small line under a mod's name: whose it is or how far it has come; and, with the mouse near it, what a press on it does. `h`: how much the mouse is on the mod, `go`: on the line itself.
    #[allow(clippy::too_many_arguments)]
    fn state(&self, kit: &Kit, s: &Surface, t: &'static Words, x: f32, y: f32, room: f32, at: At, by: &str, newer: bool, h: f32, go: f32) {
        const SMALL_: f32 = 12.5;
        let l = self.model.lang;
        let say = |words: &str, x: f32, a: f32| s.text(kit, &kit.cut(words, Face::Count, SMALL_, room), x, y, Face::Count, SMALL_, Align::Left, a);
        let does = |sign: Sign, words: &str| {
            let a = 0.7 + 0.3 * go;
            sign.draw(s, x, y, a);
            say(words, x + 16.0, a)
        };
        let percent = |v: f32| format!("{} %", (v * 100.0).floor() as u32);
        let near = h > 0.5 || go > 0.5;
        match at {
            At::Shop if near => does(Sign::Down, t.to_switch),
            At::Shop => say(by, x, 0.5),
            At::There | At::Partly if near && newer => does(Sign::Down, t.update),
            At::There | At::Partly if near => does(Sign::Cross, t.remove),
            At::There | At::Partly if newer => say(t.newer, x, 0.8),
            At::There | At::Partly => {
                Sign::Tick.draw(s, x, y, 0.9);
                say(if at == At::There { t.there } else { t.partly }, x + 16.0, 0.8)
            }
            At::Waits | At::Loads(..) if near => does(Sign::Stand, t.pause),
            At::Waits => say(t.waits, x, 0.6),
            At::Loads(v, _) => say(&percent(v * 0.5), x, 0.9),
            At::Stands(_) if near => does(Sign::Go, t.go_on),
            At::Stands(v) => {
                Sign::Stand.draw(s, x, y, 0.7);
                say(&percent(v * 0.5), x + 16.0, 0.7)
            }
            At::Goes(v) => say(&percent(0.5 + v * 0.5), x, 0.9),
            At::Held => say(t.held, x, 0.9),
            At::Failed if near => does(Sign::Again, t.retry),
            At::Failed => say(t.failed, x, 0.8),
            At::Unfit => say(text::unfit(l, engine::mods::Wrong::OnlyPc).0, x, 0.5),
        };
    }

    /// A mod's own page: its pictures and what its maker says of it on the left, or what there is to choose from; what can be done with it on the right.
    fn one(&mut self, kit: &Kit, s: &Surface, t: &'static Words, now: f64) {
        let Some(o) = &self.model.shelf.one else { return };
        let (id, several) = (o.id, o.parts().len() > 1);
        self.wanted.clear();
        s.keep_faces(|k| self.model.shelf.faces.contains_key(&k));
        if several {
            let mut x = EDGE;
            for (i, name) in [t.about, t.options].iter().enumerate() {
                let tab = Id::Side(i as u8);
                let (h, on) = (self.heat(tab, now), self.side == i);
                let w = s.text(kit, name, x, 82.0, Face::Strong, 14.0, Align::Left, if on { FULL } else { 0.52 + 0.3 * h });
                self.mark(s, tab, Rect { x: x - 9.0, y: 62.0, w: w + 18.0, h: 32.0 }, 8.0);
                x += w + 20.0;
            }
        } else {
            self.side = 0;
        }
        let mut x = W - EDGE;
        for (what, name) in [(Id::Back, t.back), (Id::Site(id), "GameBanana")] {
            let h = self.heat(what, now);
            let w = s.text(kit, name, x, 82.0, Face::Strong, 14.0, Align::Right, ICE + (FULL - ICE) * h);
            self.mark(s, what, Rect { x: x - w - 9.0, y: 62.0, w: w + 18.0, h: 32.0 }, 8.0);
            x -= w + 20.0;
        }
        let faded = s.fading(SHELF - 6.0, 16.0).is_ok();
        let y = SHELF + 8.0 - self.read.0;
        let tall = if self.side == 1 { self.parts(kit, s, y, now) } else { self.tale(kit, s, y, now) };
        if faded {
            s.clear();
        }
        self.tall = tall + 48.0;
        self.deeds(kit, s, t, id, now);
    }

    /// The pictures, one of them large; and the words. How tall it all is.
    fn tale(&mut self, kit: &Kit, s: &Surface, from: f32, now: f64) -> f32 {
        let mut y = from;
        let Some(o) = &self.model.shelf.one else { return 0.0 };
        let (n, shot, page) = (o.pictures(), o.shot, o.picture(0, false));
        let keys: Vec<(u32, u32)> = (0..n).map(|i| (o.picture(i, true), o.picture(i, false))).collect();
        if n > 0 || o.stock == Stock::Asked {
            let r = Rect { x: EDGE, y, w: SHOT.0, h: SHOT.1 };
            let h = [self.heat(Id::Shots(false), now), self.heat(Id::Shots(true), now)];
            let m = &self.model.shelf;
            match keys.get(shot).and_then(|k| [k.0, k.1].into_iter().find_map(|k| m.faces.get(&k).map(|f| (k, &f.0)))) {
                Some((k, f)) => s.face(k, f, r, ROUND, 1.0, 1.0),
                None => s.fill(r, ROUND, 0.07),
            }
            if n > 1 {
                for (on, cx, k) in [(false, r.x + 28.0, -1.0), (true, r.x + r.w - 28.0, 1.0)] {
                    let a = h[on as usize];
                    let cy = r.y + r.h / 2.0;
                    if a > 0.02 {
                        s.under(Rect { x: cx - 17.0, y: cy - 17.0, w: 34.0, h: 34.0 }, 17.0);
                        s.stroke(&[(cx - 3.0 * k, cy - 6.5), (cx + 3.5 * k, cy), (cx - 3.0 * k, cy + 6.5)], 1.6, a);
                    }
                    self.reach(s, Id::Shots(on), Rect { x: if on { r.x + r.w / 2.0 } else { r.x }, w: r.w / 2.0, ..r });
                }
            }
            y += r.h + 10.0;
            if n > 1 {
                let first = shot.saturating_sub(2).min(n.saturating_sub(5));
                for (k, i) in (first..n.min(first + 5)).enumerate() {
                    let r = Rect { x: EDGE + (SMALL.0 + 10.0) * k as f32, y, w: SMALL.0, h: SMALL.1 };
                    let a = if i == shot { 1.0 } else { 0.42 + 0.45 * self.heat(Id::Shot(i as u8), now) };
                    match self.model.shelf.faces.get(&keys[i].1) {
                        Some((f, _)) => s.face(keys[i].1, f, r, 8.0, a, 1.0),
                        None => s.fill(r, 8.0, 0.07),
                    }
                    self.reach(s, Id::Shot(i as u8), r);
                }
                y += SMALL.1;
            }
            y += 24.0;
        }
        let Some(o) = &self.model.shelf.one else { return 0.0 };
        let draw = |line: Line, words: &str, y: f32, a: f32| match line {
            Line::Head => s.story(kit, words, EDGE, y, SHOT.0, Face::Strong, 15.5, 1.35, a),
            Line::Text => s.story(kit, words, EDGE, y, SHOT.0, Face::Text, BODY, 1.52, a * 0.76),
            Line::Item => s.story(kit, words, EDGE + 18.0, y, SHOT.0 - 18.0, Face::Text, BODY, 1.52, a * 0.76),
        };
        // (each is measured once)
        if self.told.0 != page || self.told.1.len() != o.text.len() {
            self.told = (page, o.text.iter().map(|p| draw(p.0, &p.1, 0.0, 0.0)).collect());
        }
        for (p, h) in o.text.iter().zip(&self.told.1) {
            y += if p.0 == Line::Head { 10.0 } else { 0.0 };
            if y + h > SHELF - 10.0 && y < H {
                draw(p.0, &p.1, y, 1.0);
                if p.0 == Line::Item {
                    s.stroke(&[(EDGE + 2.0, y + 11.0), (EDGE + 9.0, y + 11.0)], 1.3, 0.5);
                }
            }
            y += h + if p.0 == Line::Item { 5.0 } else { 9.0 };
        }
        y - from
    }

    /// What a mod brings to choose from, by groups: whose clothes, which picture. Of those that change the same only one is on.
    fn parts(&mut self, kit: &Kit, s: &Surface, from: f32, now: f64) -> f32 {
        const WIDE_: f32 = 250.0;
        let mut y = from;
        let Some(o) = &self.model.shelf.one else { return 0.0 };
        let mut groups: Vec<(String, Vec<(usize, String, bool)>)> = Vec::new();
        for (i, m) in o.parts().iter().enumerate() {
            let (group, name) = match (&m.clothes, &m.choice) {
                (Some(_), _) => m.name.rsplit_once(", ").map_or_else(|| (String::new(), m.name.clone()), |(a, b)| (b.to_string(), a.to_string())),
                (_, Some(c)) => (c.group.clone(), c.name.clone()),
                _ => (String::new(), m.name.clone()),
            };
            let row = (i, name, o.want.get(i).copied().unwrap_or(false));
            match groups.iter_mut().find(|g| g.0 == group) {
                Some(g) => g.1.push(row),
                None => groups.push((group, vec![row])),
            }
        }
        for (group, mut rows) in groups {
            rows.sort_by_key(|r| r.1.to_lowercase());
            if !group.is_empty() {
                if y > SHELF - 30.0 && y < H {
                    s.text(kit, &group, EDGE, y + 14.0, Face::Count, 12.5, Align::Left, 0.5);
                }
                y += 27.0;
            }
            for pair in rows.chunks(2) {
                for (c, (i, name, on)) in pair.iter().enumerate() {
                    if y > SHELF - 30.0 && y < H {
                        let (id, x) = (Id::Part(*i as u16), EDGE + WIDE_ * c as f32);
                        let h = self.heat(id, now);
                        if *on {
                            Sign::Tick.draw(s, x, y + 15.0, 0.94);
                        }
                        s.text(kit, &kit.cut(name, Face::Text, BODY, WIDE_ - 40.0), x + 22.0, y + 15.0, Face::Text, BODY, Align::Left, if *on { 0.94 + 0.06 * h } else { 0.46 + 0.4 * h });
                        self.reach(s, id, Rect { x: x - 6.0, y: y - 4.0, w: WIDE_ - 6.0, h: 28.0 });
                    }
                }
                y += 28.0;
            }
            y += 14.0;
        }
        y - from
    }

    /// The right side of a mod's page: what it is called and whose it is, its archives, and what can be done with it now.
    fn deeds(&mut self, kit: &Kit, s: &Surface, t: &'static Words, id: u32, now: f64) {
        let l = self.model.lang;
        let Some((title, by, at)) = self.model.shelf.of(id).map(|i| (i.name.clone(), i.by.clone(), i.at)) else { return };
        let (changed, newer) = (self.model.shelf.changed(), self.model.shelf.newer(id));
        let Some(o) = &self.model.shelf.one else { return };
        let (stock, pack) = (o.stock, o.pack);
        let packs: Vec<(String, u64, u64)> = o.packs.iter().map(|p| (if p.about.is_empty() { p.name.clone() } else { p.about.clone() }, p.size, p.day)).collect();
        let x = SIDE;
        let mut y = SHELF + 2.0;
        y += s.story(kit, &title, x, y, BESIDE, Face::Thin, 25.0, 1.24, FULL) + 6.0;
        s.text(kit, &kit.cut(&by, Face::Text, 13.5, BESIDE), x, y + 13.0, Face::Text, 13.5, Align::Left, DIM);
        y += 34.0;
        if let Some(p) = packs.get(pack) {
            s.text(kit, &text::megabytes(l, p.1), x, y + 10.0, Face::Count, 12.5, Align::Left, 0.5);
            s.text(kit, &text::date(p.2), x + BESIDE, y + 10.0, Face::Count, 12.5, Align::Right, 0.5);
            y += 26.0;
        }
        if packs.len() > 1 {
            y += 6.0;
            for (i, p) in packs.iter().enumerate().take(8) {
                let (id, on) = (Id::Pack(i as u8), i == pack);
                let h = self.heat(id, now);
                if on {
                    Sign::Tick.draw(s, x, y + 14.0, 0.94);
                }
                let w = s.text(kit, &text::megabytes(l, p.1), x + BESIDE, y + 14.0, Face::Count, 12.5, Align::Right, if on { 0.6 } else { 0.34 });
                s.text(kit, &kit.cut(&p.0, Face::Text, 13.5, BESIDE - w - 36.0), x + 22.0, y + 14.0, Face::Text, 13.5, Align::Left, if on { 0.94 } else { 0.46 + 0.4 * h });
                self.mark(s, id, Rect { x: x - 6.0, y: y - 4.0, w: BESIDE + 12.0, h: 27.0 }, 8.0);
                y += 28.0;
            }
            y += 4.0;
        }
        y += 14.0;
        let far = match at {
            At::Waits => Some(0.0),
            At::Loads(v, _) | At::Stands(v) => Some(v * 0.5),
            At::Held => Some(0.5),
            At::Goes(v) => Some(0.5 + v * 0.5),
            _ => None,
        };
        if let Some(v) = far {
            s.fill(Rect { x, y, w: BESIDE, h: 2.0 }, 1.0, 0.14);
            s.fill(Rect { x, y, w: (BESIDE * v).max(2.0), h: 2.0 }, 1.0, 0.92);
            y += 12.0;
            let words = match at {
                At::Waits => t.waits.to_string(),
                At::Held => t.held.to_string(),
                _ => format!("{} %", (v * 100.0).floor() as u32),
            };
            s.text(kit, &words, x, y + 14.0, Face::Count, 13.0, Align::Left, 0.86);
            let more = match at {
                At::Loads(_, n) if n > 0 => text::left(l, n as f64),
                At::Stands(_) => t.stands.to_string(),
                _ => String::new(),
            };
            s.text(kit, &more, x + BESIDE, y + 14.0, Face::Count, 13.0, Align::Right, 0.5);
            y += 30.0;
        }
        let there = matches!(at, At::There | At::Partly);
        let unfit = at == At::Unfit || stock == Stock::Here && packs.is_empty();
        let line = match () {
            _ if unfit => text::unfit(l, engine::mods::Wrong::OnlyPc).0,
            _ if stock == Stock::Nowhere && !there && far.is_none() => t.nowhere,
            _ if there && newer => t.newer,
            _ if at == At::There => t.there,
            _ if at == At::Partly => t.partly,
            _ if at == At::Failed => t.failed,
            _ => "",
        };
        if !line.is_empty() {
            let room = if there && !newer { 16.0 } else { 0.0 };
            if room > 0.0 {
                Sign::Tick.draw(s, x, y + 14.0, 0.9);
            }
            y += s.story(kit, line, x + room, y, BESIDE - room, Face::Count, 13.0, 1.4, 0.8) + 10.0;
        }
        let mut all: Vec<(Id, &'static str, Sign)> = match at {
            _ if unfit => Vec::new(),
            At::There | At::Partly if newer => vec![(Id::Go(id), t.update, Sign::Down), (Id::Off(id), t.remove, Sign::Cross)],
            At::There | At::Partly if changed => vec![(Id::Go(id), t.apply, Sign::Down), (Id::Off(id), t.remove, Sign::Cross)],
            At::There | At::Partly => vec![(Id::Off(id), t.remove, Sign::Cross)],
            At::Waits | At::Loads(..) => vec![(Id::Go(id), t.pause, Sign::Stand), (Id::Off(id), t.call_off, Sign::Cross)],
            At::Stands(_) => vec![(Id::Go(id), t.go_on, Sign::Go), (Id::Off(id), t.call_off, Sign::Cross)],
            At::Held => vec![(Id::Off(id), t.call_off, Sign::Cross)],
            At::Goes(_) => Vec::new(),
            At::Failed => vec![(Id::Go(id), t.retry, Sign::Again)],
            At::Shop | At::Unfit => vec![(Id::Go(id), t.to_switch, Sign::Down)],
        };
        if stock == Stock::Nowhere && !there && far.is_none() {
            all = vec![(Id::Ask, t.retry, Sign::Again)];
        }
        let mut x = x;
        for (n, (id, words, sign)) in all.into_iter().enumerate() {
            let h = self.heat(id, now);
            let rest = if n == 0 { 0.92 } else { ICE };
            let a = rest + (FULL - rest) * h - if self.down == Some(id) { 0.12 } else { 0.0 };
            sign.draw(s, x, y + 17.0, a);
            let w = s.text(kit, words, x + 19.0, y + 17.0, Face::Strong, PRESS, Align::Left, a) + 19.0;
            self.mark(s, id, Rect { x: x - 11.0, y: y - 6.0, w: w + 22.0, h: 38.0 }, 10.0);
            x += w + 30.0;
        }
        if at == At::Held && !self.model.shelf.switch {
            s.story(kit, t.no_switch_way, SIDE, y + 44.0, BESIDE, Face::Text, 13.0, 1.5, 0.5);
        }
    }

    /// What the mods are searched for: in the middle of the window's bar. Typed anywhere on the page.
    fn search(&mut self, kit: &Kit, s: &Surface, t: &'static Words, now: f64) {
        const SIZE: f32 = 14.0;
        let h = self.heat(Id::Search, now);
        let empty = self.query.is_empty();
        let words = if empty { t.search.to_string() } else { kit.shorten(&self.query, Face::Text, SIZE, 260.0) };
        let w = kit.width(&words, Face::Text, SIZE);
        let x = X - (w + 24.0) / 2.0;
        let a = if empty { 0.45 + 0.4 * h } else { 0.95 };
        s.circle(x + 5.5, 37.5, 5.0, 1.5, a);
        s.stroke(&[(x + 9.3, 41.3), (x + 13.0, 45.0)], 1.5, a);
        s.text(kit, &words, x + 24.0, 43.5, Face::Text, SIZE, Align::Left, a);
        if !empty {
            // where the next letter goes
            let c = x + 24.0 + w + 2.0;
            s.stroke(&[(c, 31.5), (c, 46.5)], 1.2, 0.8);
            for k in [-1.0, 1.0] {
                s.stroke(&[(c + 14.0, 39.0 - 3.6 * k), (c + 21.2, 39.0 + 3.6 * k)], 1.3, DIM + (FULL - DIM) * h);
            }
        }
        self.mark(s, Id::Search, Rect { x: x - 12.0, y: 22.0, w: w + if empty { 48.0 } else { 78.0 }, h: 34.0 }, 10.0);
    }

    /// One save: its slot, the day it stands at, how far the player is; pressed whole, it goes or stays.
    fn save(&mut self, kit: &Kit, s: &Surface, t: &Words, i: usize, x: f32, y: f32, now: f64) {
        let id = Id::Save(i as u8);
        let (y, h) = (s.snap(y), self.heat(id, now));
        let (v, on) = &self.model.saves[i];
        let a = if *on { 0.94 } else { 0.34 } + 0.06 * h;
        if *on {
            s.stroke(&[(x + 1.0, y - 5.0), (x + 4.5, y - 1.5), (x + 11.0, y - 9.0)], 1.4, a);
        }
        s.text(kit, &v.slot.to_string(), x + 38.0, y, Face::Count, BODY, Align::Right, a * 0.62);
        s.text(kit, &format!("{:02}.{:02}", v.day, v.month), x + 56.0, y, Face::Count, BODY, Align::Left, a);
        s.text(kit, &format!("{} {}", t.level, v.level), x + 124.0, y, Face::Text, BODY, Align::Left, a * 0.8);
        s.text(kit, &format!("{}:{:02}", v.played / 3600, v.played / 60 % 60), x + COLUMN, y, Face::Count, BODY, Align::Right, a);
        self.mark(s, id, Rect { x: x - 8.0, y: y - 18.0, w: COLUMN + 16.0, h: SAVE }, 8.0);
    }

    /// Why it did not work, and how much room that takes.
    fn reason(&self, kit: &Kit, s: &Surface) -> ((&'static str, String), f32) {
        let m = &self.model;
        let r = text::trouble(m.lang, m.trouble.as_ref(), m.needs());
        let tall = if r.1.is_empty() { 0.0 } else { s.para(kit, &r.1, 0.0, 0.0, 460.0, BODY, 0.0) + 6.0 };
        (r, tall)
    }

    fn words(&mut self, kit: &Kit, s: &Surface, foot: f32, now: f64) {
        self.hits.clear();
        let t = text::words(self.model.lang);
        self.bar(kit, s, t, now);
        if self.page == Page::How {
            self.title(kit, s, t.how, foot);
            for (i, l) in t.how_steps.iter().enumerate() {
                s.text(kit, l, X, foot + LINE + 40.0 + ROW * i as f32, Face::Text, BODY, Align::Middle, 0.86);
            }
            self.presses(kit, s, foot + LINE + 92.0 + ROW * (t.how_steps.len() - 1) as f32, &[(Id::Back, t.back)], false, true, now);
            return;
        }
        if self.page == Page::Saves {
            self.saves(kit, s, t, foot, now);
            return;
        }
        if self.page == Page::Mods {
            self.mods(kit, s, t, foot, now);
            return;
        }
        let l = self.model.lang;
        let press = foot + LINE + 56.0;
        match self.model.state {
            State::Empty if self.drag => self.title(kit, s, t.release, foot),
            State::Empty => {
                self.title(kit, s, t.drop, foot);
                self.presses(kit, s, press, &[(Id::PickFile, t.pick_file), (Id::PickFolder, t.pick_folder), (Id::Saves, t.saves), (Id::Mods, t.mods)], false, true, now);
            }
            State::Looking => self.title(kit, s, t.looking, foot),
            State::Ready => {
                let rows = self.list(t);
                let on = self.model.keys.is_some() || !self.model.needs_keys();
                self.title(kit, s, &text::addons(l, self.model.addons), foot);
                self.rows(kit, s, foot + LINE + 44.0, &rows, now);
                self.presses(kit, s, foot + LINE + 98.0 + ROW * (rows.len() - 1) as f32, &[(Id::Build, t.build)], true, on, now);
            }
            State::Building if self.model.leaving => {
                self.title(kit, s, t.leaving, foot);
                self.presses(kit, s, press, &[(Id::Stay, t.stay), (Id::Leave, t.leave)], false, true, now);
            }
            State::Building => {
                self.title(kit, s, &format!("{} %", (self.air.tide.min(self.model.progress.max(0.0)) * 100.0).floor() as u32), foot);
                // a guess that hops between two numbers is not repeated at once
                if let Some(v) = self.model.left {
                    let m = (v / 60.0).round() as u32;
                    if self.said.1.is_empty() || m < self.said.0 || m > self.said.0 + 1 {
                        self.said = (m, text::left(l, v));
                    }
                } else {
                    self.said = (0, String::new());
                }
                self.small(kit, s, &self.said.1, foot);
                self.presses(kit, s, press + NEXT - 3.0, &[(Id::Stop, t.stop)], false, true, now);
            }
            State::Done => {
                self.title(kit, s, t.done, foot);
                let m = &self.model;
                self.small(kit, s, &if m.matched { format!("{}, {}", m.result, text::gigabytes(l, m.size)) } else { t.unmatched.into() }, foot);
                self.presses(kit, s, press + NEXT - 3.0, &[(Id::Show, t.show), (Id::How, t.how), (Id::Saves, t.saves), (Id::Mods, t.mods)], false, true, now);
            }
            State::Failed => {
                let ((a, b), tall) = self.reason(kit, s);
                self.title(kit, s, a, foot);
                s.para(kit, &b, X - 230.0, foot + LINE + 14.0, 460.0, BODY, DIM);
                let (id, first) = text::way_out(t, self.model.trouble.as_ref());
                let word = self.noted(Id::Report, t.report, t.copied, now);
                self.presses(kit, s, press + tall, &[(id, first), (Id::Report, word)], false, true, now);
            }
        }
    }

    /// The word on a button that has just copied something.
    fn noted(&mut self, id: Id, normal: &'static str, done: &'static str, now: f64) -> &'static str {
        match self.note {
            Some((i, until)) if i == id && now < until => done,
            Some((i, _)) if i == id => {
                self.note = None;
                normal
            }
            _ => normal,
        }
    }

    /// The own icon taken back: a cross at the end of its line.
    fn icon_back(&mut self, s: &Surface, x: f32, y: f32, now: f64) {
        let h = self.heat(Id::IconBack, now);
        for k in [-1.0, 1.0] {
            s.stroke(&[(x - 3.8, y - 3.8 * k), (x + 3.8, y + 3.8 * k)], 1.3, DIM + (FULL - DIM) * h);
        }
        self.mark(s, Id::IconBack, Rect { x: x - 13.0, y: y - 13.0, w: 26.0, h: 26.0 }, 8.0);
    }

    /// The name, the language, and the two signs every window has.
    fn bar(&mut self, kit: &Kit, s: &Surface, t: &'static Words, now: f64) {
        let h = self.heat(Id::Name, now);
        let w = s.text(kit, NAME, EDGE, 44.0, Face::Strong, 15.0, Align::Left, FULL - 0.18 * (1.0 - h));
        self.mark(s, Id::Name, Rect { x: EDGE - 10.0, y: 22.0, w: w + 20.0, h: 34.0 }, 8.0);
        for (id, x) in [(Id::Minimize, W - EDGE - 40.0), (Id::Close, W - EDGE - 6.0)] {
            let h = self.heat(id, now);
            let (cx, cy, a) = (s.snap(x), s.snap(39.0), 0.55 + 0.45 * h);
            if id == Id::Close {
                s.stroke(&[(cx - 5.0, cy - 5.0), (cx + 5.0, cy + 5.0)], 1.2, a);
                s.stroke(&[(cx - 5.0, cy + 5.0), (cx + 5.0, cy - 5.0)], 1.2, a);
            } else {
                s.stroke(&[(cx - 5.5, cy), (cx + 5.5, cy)], 1.2, a);
            }
            self.mark(s, id, Rect { x: x - 17.0, y: 22.0, w: 34.0, h: 34.0 }, 10.0);
        }
        let h = self.heat(Id::Language, now);
        let right = W - EDGE - 70.0;
        let w = s.text(kit, t.other_language, right, 43.5, Face::Text, 13.0, Align::Right, 0.45 + 0.55 * h);
        self.mark(s, Id::Language, Rect { x: right - w - 10.0, y: 22.0, w: w + 20.0, h: 34.0 }, 8.0);
    }
}
