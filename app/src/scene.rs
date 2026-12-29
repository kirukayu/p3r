//! What the window shows and where: a word that fog stands in, a line under it, and what can be done, as words. All of it on one axis, and always in the
//! middle of the window: the word gives way as more comes under it. The light fog that rises in the word is the progress.

use std::path::PathBuf;

use crate::fog::{Look, Veil};
use crate::gfx::{Align, Face, Kit, Rect, Surface};
use crate::job::Own;
use crate::text::{self, Lang, Words};
use windows::core::Result;

pub const W: f32 = 900.0;
pub const H: f32 = 560.0;
/// Whose work it is, and what of it this is.
pub const NAME: &str = "0x1A";
pub const HOME: &str = "https://github.com/kirukayu";
pub const WORD: &str = "P3R";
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
}

/// How far the saves are.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Moving {
    List,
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
    pub moving: Moving,
}

impl Model {
    pub fn chosen(&self) -> usize {
        self.saves.iter().filter(|s| s.1).count()
    }

    pub fn needs_keys(&self) -> bool {
        self.own.is_some() || !self.usual || self.whole && !self.sealed
    }

    fn tight(&self) -> bool {
        self.free < self.need[self.whole as usize]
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

type Shown = (State, Page, Lang, bool, bool, Moving);

pub struct Scene {
    pub model: Model,
    pub page: Page,
    pub hover: Option<Id>,
    pub down: Option<Id>,
    pub focus: Option<Id>,
    pub drag: bool,
    pub note: Option<(Id, f64)>,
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
        let is = (self.model.state, self.page, self.model.lang, self.model.leaving, self.drag, self.model.moving);
        if self.shown != Some(is) {
            if let Some(was) = self.shown {
                s.fog.let_go();
                self.enter = Glide { from: 0.0, to: 1.0, start: now, time: 0.46 };
                if (was.0, was.1) != (is.0, is.1) {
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
        if self.stale || warm || counts || self.note.is_some() {
            self.stale = warm;
            s.begin();
            self.words(kit, s, foot, now);
            s.end()?;
        }
        s.fog.draw(&self.look(now, s.fog.plain))?;
        Ok(!s.fog.plain || warm || moves || self.note.is_some() || self.enter.moving(now))
    }

    /// The word and the fog go after what is asked of them. Whether something is still on its way; whether the number has changed.
    fn follow(&mut self, now: f64, foot: f32, plain: bool) -> (bool, bool) {
        let dt = if plain { 9.0 } else { (now - self.last).clamp(0.0, 9.0) as f32 };
        self.last = now;
        let m = &self.model;
        let t = (now - self.since) as f32;
        let (tide, over, wrong) = match m.state {
            _ if self.page == Page::Saves => match m.moving {
                Moving::Going => (0.0, 0.55 - 0.45 * (t * 4.2).cos(), 0.0),
                Moving::There => (1.0, 0.0, 0.0),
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
        (left > 0.0, m.state == State::Building && was != a.tide)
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
        rows.push((Id::What, t.what, if m.whole { t.what_whole } else { t.what_port }.into()));
        let out = m.out.display().to_string();
        rows.push((Id::Out, t.out, if m.tight() { format!("{out}, {}", t.tight) } else { out }));
        rows.push((Id::Icon, t.icon, m.own.as_ref().map_or(t.icon_usual.into(), |o| o.name.clone())));
        rows
    }

    /// Where the word's foot has to be so that it and all under it stand in the middle of the window.
    fn foot(&self, kit: &Kit, s: &Surface) -> f32 {
        let t = text::words(self.model.lang);
        let m = &self.model;
        let under = match (self.page, m.state) {
            (Page::How, _) => LINE + 40.0 + ROW * (t.how_steps.len() - 1) as f32 + 52.0,
            (Page::Saves, _) if self.drag || m.moving == Moving::Going => LINE,
            (Page::Saves, _) => match m.moving {
                Moving::List if m.saves.is_empty() => LINE + NEXT + 53.0,
                Moving::List => LINE + 38.0 + self.save_row() * (self.half() - 1) as f32 + 36.0 + 46.0,
                Moving::There => LINE + NEXT + 53.0,
                _ => LINE + self.no_switch(kit, s, t) + 56.0,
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

    /// How many saves stand below each other: a long list has two columns, that of both stories three.
    fn half(&self) -> usize {
        let n = self.model.saves.len();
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
            Moving::Going => self.title(kit, s, t.moving, foot),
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
        let r = text::trouble(m.lang, m.trouble.as_ref(), m.need[m.whole as usize]);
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
        let l = self.model.lang;
        let press = foot + LINE + 56.0;
        match self.model.state {
            State::Empty if self.drag => self.title(kit, s, t.release, foot),
            State::Empty => {
                self.title(kit, s, t.drop, foot);
                self.presses(kit, s, press, &[(Id::PickFile, t.pick_file), (Id::PickFolder, t.pick_folder), (Id::Saves, t.saves)], false, true, now);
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
                self.presses(kit, s, press + NEXT - 3.0, &[(Id::Show, t.show), (Id::How, t.how), (Id::Saves, t.saves)], false, true, now);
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
