//! Mods, made ready for the card. The port mounts archives of the engine (.pak, .utoc, .ucas), packed with zlib or not at all; what is made for the PC
//! comes otherwise: as loose packages, the way Unreal Essentials takes them, or as archives packed with Oodle. The packages themselves are the same on
//! both sides. What a program of the mod does on the PC while the game runs is settled here beforehand, or handed to the port as a list: sounds, clothes,
//! single numbers. Nothing of the game is needed for it.

mod clr;
mod evt;
mod flow;
mod mat;
mod msg;
mod net;
mod objects;
mod pack;
mod package;
mod pme;
mod program;
mod recipes;
mod sound;
mod texture;
mod tree;

use std::collections::{BTreeMap, BTreeSet, HashMap, HashSet};
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};

pub use pack::Body;
use pack::{Pak, Spool, city64, known, number_of};
pub use recipes::Choice;
use recipes::Step;
use sound::Sounds;
use tree::Tree;

/// Where the port looks for them, from the card's top.
pub const PLACE: &str = "switch/ounce2nx/games/p3r/mods";

/// How a mod is laid down: files with their place under its own folder.
pub type Files = Vec<(String, Body)>;

#[derive(Clone, Debug, PartialEq)]
pub struct Mod {
    /// Its folder on the card.
    pub folder: String,
    pub name: String,
    pub version: String,
    /// So many of the game's things it changes.
    pub things: usize,
    pub bytes: u64,
    /// A part of it is a program for the PC, or for one: that part will be missing.
    pub part: bool,
    /// New clothes: whose (the person's number), and their folder in the mod.
    pub clothes: Option<(u8, String)>,
    /// One of the things a mod brings to choose from.
    pub choice: Option<Choice>,
    /// The mod this is a part of, by its name: it counts only while that is on. Empty: none, or there is nothing but parts.
    pub of: String,
    /// It goes along unless the player says otherwise.
    pub on: bool,
    /// What it changes, as numbers, of what there is to choose from: two that share one stand in each other's way.
    pub keys: Vec<u64>,
    /// Of two that change the same the one with the higher number is seen.
    pub rank: u32,
    pub from: PathBuf,
    /// What the mod told of itself.
    read: Arc<Read>,
}

/// What can only be told by reading some of a mod's files: what its own program does with the folders beside it, by the folder that is in; and which clothes of
/// the game stand back for which others.
#[derive(Clone, Debug, Default, PartialEq)]
struct Read {
    top: String,
    steps: Vec<Step>,
    instead: Vec<Instead>,
    /// What sets of clothes are called in their own notes, by whose they are and their folder in small letters.
    names: BTreeMap<(usize, String), String>,
}

impl Read {
    /// The set called so stands for what the game has under that name.
    fn name<'a>(&'a self, who: usize, folder: &'a str) -> &'a str {
        self.names.get(&(who, folder.to_lowercase())).map_or(folder, String::as_str)
    }
}

/// A person's clothes (by their place in PEOPLE, and the number), and what is worn in their place.
#[derive(Clone, Debug, PartialEq)]
struct Instead {
    who: usize,
    number: u16,
    by: By,
}

#[derive(Clone, Debug, PartialEq)]
enum By {
    /// A set of the mod's, by its folder in small letters.
    Set(String),
    /// Others of the game's own.
    Own(u16),
}

impl Mod {
    /// Which part of its mod it is: the same out of the names in an archive and out of the archive itself.
    pub fn part_of(&self) -> String {
        match (&self.clothes, &self.choice) {
            (Some((who, set)), _) => format!("clothes {who} {set}"),
            (_, Some(c)) => format!("place {}", c.folders.join("|")),
            _ => String::new(),
        }
    }

    /// Only one of the two can be seen in the game.
    pub fn against(&self, o: &Mod) -> bool {
        self.keys.iter().any(|k| o.keys.binary_search(k).is_ok())
    }

    /// It has no folder of its own: it lies in the mod itself.
    pub fn within(&self) -> bool {
        self.choice.as_ref().is_some_and(|c| c.within)
    }
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Wrong {
    /// There is nothing in it that a game could take.
    Nothing,
    /// All of it is a program for the PC, or for one.
    OnlyPc,
    /// A .rar: it has to be unpacked first.
    Archive,
    /// Packages of the editor or of another version of the engine.
    OtherEngine,
    Locked,
    Damaged,
    TooLarge,
    /// No room on this computer's disk.
    Full,
}

impl Wrong {
    pub fn told(self) -> &'static str {
        match self {
            Wrong::Nothing => "not a mod: it takes its folder, a .7z, a .zip or a .pak",
            Wrong::OnlyPc => "a program for Windows, it runs only on a PC",
            Wrong::Archive => "this archive has to be unpacked first",
            Wrong::OtherEngine => "made for another version of the engine",
            Wrong::Locked => "locked",
            Wrong::Damaged => "damaged",
            Wrong::TooLarge => "too large",
            Wrong::Full => "there is no room left on the disk",
        }
    }
}

/// Dropped on a window that takes dumps, too: is it a mod? (An archive of a dump is ten times as large as the largest mod.)
pub fn may_be(p: &Path) -> bool {
    if p.is_dir() {
        return ["ModConfig.json", "UnrealEssentials", "P3R"].iter().any(|n| p.join(n).exists());
    }
    let ends = |all: &[&str]| p.extension().is_some_and(|x| all.iter().any(|e| x.eq_ignore_ascii_case(e)));
    ends(&["pak", "utoc", "ucas"]) || ends(&["7z", "zip", "rar"]) && p.metadata().is_ok_and(|m| m.len() < MOST)
}

/// No archive of a mod is larger, and no single file in one.
pub const MOST: u64 = 3 << 30;

/// The words between the quotes behind a name in ModConfig.json.
fn told(text: &str, key: &str) -> Option<String> {
    let at = text.find(&format!("\"{key}\""))?;
    let mut c = text[at + key.len() + 2..].split_once(':')?.1.trim_start().strip_prefix('"')?.chars();
    let mut out = String::new();
    loop {
        match c.next()? {
            '"' => return Some(out),
            '\\' => match c.next()? {
                'u' => out.push(u32::from_str_radix(&c.by_ref().take(4).collect::<String>(), 16).ok().and_then(char::from_u32).unwrap_or(' ')),
                'n' | 't' | 'r' => out.push(' '),
                e => out.push(e),
            },
            e => out.push(e),
        }
    }
}

/// What the console's card and the port's menu take of a name.
fn plain(s: &str, most: usize) -> String {
    let mut out = String::new();
    for c in s.chars() {
        let c = if c.is_ascii_alphanumeric() || "-.+".contains(c) { c } else { ' ' };
        if c != ' ' || !out.is_empty() && !out.ends_with(' ') {
            out.push(c);
        }
    }
    out.truncate(most);
    out.trim_matches(|c| c == ' ' || c == '.').to_string()
}

/// A loose file of the game: ".../P3R/Content/Xrd777/UI/X.uasset" is /Game/Xrd777/UI/X. The folder it hangs on, its path without the ending, the ending.
fn placed(path: &str) -> Option<(&str, &str, &str)> {
    const TOP: &str = "p3r/content/";
    let low = path.to_ascii_lowercase();
    let at = low.rfind(TOP).filter(|&i| i == 0 || low.as_bytes()[i - 1] == b'/')?;
    let (stem, ext) = path[at + TOP.len()..].rsplit_once('.')?;
    Some((&path[..at], stem, ext))
}

/// On the PC a program hands new clothes out (P3R.CostumeFramework: Costumes/<person>/<name>/). Those that are called as clothes of the game are take the
/// place of these; all others take the place of what the person wears every day, and special clothes stay as they are. The person's folder, their name and
/// number, and the numbers of the everyday clothes.
const PEOPLE: [(&str, &str, u8, &[u16]); 12] = [
    ("player", "Hero", 1, &[1, 2, 5, 6, 51, 52]),
    ("yukari", "Yukari", 2, &[1, 2, 5, 6, 51, 52]),
    ("stupei", "Junpei", 3, &[1, 2, 5, 6, 51, 52]),
    ("akihiko", "Akihiko", 4, &[1, 2, 5, 6, 51, 52]),
    ("mitsuru", "Mitsuru", 5, &[1, 2, 5, 6, 51, 52]),
    ("fuuka", "Fuuka", 6, &[1, 2, 5, 6, 51, 52]),
    ("aigis", "Aigis", 7, &[2, 6, 51, 52]),
    ("ken", "Ken", 8, &[1, 2, 5, 6, 51, 52]),
    ("koromaru", "Koromaru", 9, &[6, 51, 52]),
    ("shinjiro", "Shinjiro", 10, &[6, 51, 52]),
    ("metis", "Metis", 11, &[2, 6, 51, 52]),
    ("aigisreal", "Episode Aigis", 12, &[53, 54, 55]),
];
/// The models a set of clothes brings, and what the game's table of clothes calls them.
const MODELS: [(&str, &str); 4] = [("costume-mesh", "Costume"), ("hair-mesh", "Hair"), ("face-mesh", "Face"), ("base-mesh", "Base")];

/// The pictures at the end of an attack of all that a set brings, and what the game's table of them calls each.
const ENDS: [(&str, &str); 6] = [
    ("allout-normal", "TextureNormal_4_6B79397D40E13E1D77C805A9B5855349"),
    ("allout-normal-mask", "TextureNormalMask_13_C6929FB843313D3EF03330B4CB2D7A8A"),
    ("allout-special", "TextureSpecialOutfit_6_72E39B634A13D6251EEA5AAEA2445666"),
    ("allout-special-mask", "TextureSpecialOutfitMask_15_3389D2C346DF78522D9F28A79660E9FE"),
    ("allout-text", "TextureText_7_782F5C60458A9DD5290CE6BD8DBCABB3"),
    ("allout-plg", "TextPlg_10_F1AEBEA748AECF71859A9A84AE30FD65"),
];

/// Clothes of the game's own that have hair of their own; with all others it is the same.
const HAIR: [&[u16]; 12] = [&[158, 501, 504], &[102, 104, 106, 501, 504], &[102, 106, 501, 504], &[501, 504], &[102, 104, 157, 201, 501, 504], &[52, 501, 504], &[203, 501, 504], &[102, 501, 504], &[], &[102, 501, 504], &[], &[]];

/// The game's own clothes by the names it gives them in English: for everybody, and those only one person has.
const CLOTHES: [(u8, u16, &str); 55] = [
    (0, 1, "summer uniform"),
    (0, 2, "winter uniform"),
    (0, 5, "summer garb"),
    (0, 6, "winter garb"),
    (0, 51, "uniform & armband"),
    (0, 52, "sees uniform"),
    (0, 106, "maid outfit"),
    (0, 106, "tuxedo"),
    (0, 154, "hot springs towel"),
    (0, 155, "hotel yukata"),
    (0, 156, "shrine festival yukata"),
    (0, 157, "new year's kimono"),
    (0, 159, "dorm apron"),
    (0, 502, "shujin uniform"),
    (0, 503, "yasogami uniform"),
    (0, 504, "velvet outfit"),
    (1, 5, "crew neck t-shirt"),
    (1, 6, "dark jacket"),
    (1, 101, "gekkoukan jersey"),
    (1, 102, "blue shorts"),
    (1, 103, "nightwear"),
    (1, 106, "butler suit"),
    (1, 151, "track team shirt"),
    (1, 158, "wilduck burger uniform"),
    (1, 160, "chagall cafe uniform"),
    (1, 161, "be blue v uniform"),
    (1, 162, "screen shot uniform"),
    (1, 501, "phantom suit"),
    (2, 102, "pink bikini"),
    (2, 104, "battle panties"),
    (2, 201, "sees outfit"),
    (2, 501, "red latex suit"),
    (3, 102, "red shorts"),
    (3, 501, "pirate armor"),
    (4, 52, "hand wraps"),
    (4, 102, "blue swimwear"),
    (4, 201, "sees outfit"),
    (4, 501, "prince suit"),
    (5, 102, "elegant bikini"),
    (5, 104, "sexy armor"),
    (5, 501, "metal rider"),
    (6, 102, "lime swimwear"),
    (6, 104, "alluring armor"),
    (6, 501, "cyber gear"),
    (7, 6, "sky sundress"),
    (7, 51, "infiltration outfit"),
    (7, 501, "musketeer suit"),
    (8, 102, "striped wetsuit"),
    (8, 501, "outlaw's attire"),
    (9, 6, "winged dog suit"),
    (9, 51, "infiltration outfit"),
    (9, 52, "no collar"),
    (9, 501, "morgana classic"),
    (10, 102, "bicolor shorts"),
    (10, 501, "dark suit"),
];
/// The number of the game's own clothes of that name.
fn game_has(who: u8, name: &str) -> Option<u16> {
    CLOTHES.iter().filter(|c| c.0 == who || c.0 == 0).find(|c| c.2.eq_ignore_ascii_case(name.trim())).map(|c| c.1)
}

/// "Costumes/Mitsuru/2B/costume-mesh": the person (their place in PEOPLE), the folder, what is in it.
fn worn(stem: &str) -> Option<(usize, &str, &str)> {
    let mut p = stem.splitn(4, '/');
    let (top, who, name, rest) = (p.next()?, p.next()?, p.next()?, p.next()?);
    let who = PEOPLE.iter().position(|x| x.0.eq_ignore_ascii_case(who))?;
    top.eq_ignore_ascii_case("costumes").then_some((who, name, rest))
}

/// What lies in the mod, folder by folder: what goes along with the mod itself, and what there is to choose from.
struct Plan {
    /// Folders in small letters, each with '/' at its end, a later one over an earlier.
    base: Vec<String>,
    /// Folders of the game's words, by languages.
    words: Vec<String>,
    /// And whether each goes along unasked.
    choices: Vec<(Choice, bool)>,
    /// What the mod's own program does is known.
    known: bool,
    /// Things of the mod that only a PC can use, and what stands in for them; and what is left as the game has it.
    instead: Vec<(String, String)>,
    leave: Vec<String>,
    /// The program that paints the interface, by its place in the mod.
    paints: Option<usize>,
    /// Names that only the program knows, and changes it makes by itself.
    names: Vec<(String, String)>,
    lines: String,
    /// Words of the game's program.
    code: String,
    /// Folders of scripts under other names than the usual one, and for which of the two stories.
    scripts: Vec<(String, bool, bool)>,
}

/// Every folder with things of the game in it, in small letters: whether there is more in it than descriptions.
fn places(t: &Tree) -> BTreeMap<String, bool> {
    let mut all = BTreeMap::new();
    for (folder, _, ext) in t.files.iter().filter_map(|f| placed(&f.0)) {
        let real = matches!(ext.to_ascii_lowercase().as_str(), "uasset" | "umap" | "usm" | "awb" | "ufont" | "ttf" | "otf");
        *all.entry(folder.to_ascii_lowercase()).or_insert(false) |= real;
    }
    all
}

/// Of the game's things a mod may bring some several times, to choose from with a program of its own. Where nobody has written down what that does, the folder where Unreal Essentials looks is the one that counts, or the only one there is; all others are to choose from.
fn plan(t: &Tree, read: &Read) -> Plan {
    let all = places(t);
    // (a folder of descriptions alone counts where nothing else does: what is wrong with the mod is said by it)
    let first = |only: bool| all.keys().filter(|f| !only || f.ends_with("unrealessentials/")).min_by_key(|f| (f.matches('/').count(), f.as_str())).cloned();
    let mut programs = t.files.iter().enumerate().map(|(i, f)| (i, f.0.rsplit_once('/').unwrap_or(("", &f.0))));
    let told = programs.find_map(|(i, (top, program))| Some((i, if top.is_empty() { String::new() } else { top.to_lowercase() + "/" }, recipes::of(program)?)));
    if let Some((place, top, steps)) = told.or_else(|| (!read.steps.is_empty()).then(|| (usize::MAX, read.top.clone(), read.steps.clone()))) {
        let own = |f: &String| format!("{top}{f}");
        let mut p = Plan { base: Vec::new(), words: Vec::new(), choices: Vec::new(), known: true, instead: Vec::new(), leave: Vec::new(), paints: None, names: Vec::new(), lines: String::new(), code: String::new(), scripts: Vec::new() };
        p.base.extend(all.keys().filter(|f| **f == format!("{top}unrealessentials/")).cloned());
        for s in steps {
            match s {
                Step::With(f) => p.base.push(own(&f)),
                Step::Words(f) => p.words.push(own(&f)),
                Step::Scripts { folder, main, second } => p.scripts.push((own(&folder), main, second)),
                Step::Not => {}
                Step::Instead(a, b) => p.instead.push((a, b)),
                Step::Leave(f) => p.leave.push(f),
                Step::Colours => p.paints = Some(place),
                Step::Name(a, b) => p.names.push((a, b)),
                Step::Line(l) => p.lines += &l,
                Step::Code(l) => p.code += &l,
                Step::More { group, name, on, folders, alone } => p.choices.push((Choice { group, name, folders: folders.iter().map(own).collect(), within: false, alone }, on)),
                Step::Of { group, name, first, folders } => {
                    let c = Choice { group, name, folders: folders.iter().map(own).collect(), within: first, alone: false };
                    p.base.extend(c.folders.iter().filter(|_| first).cloned());
                    p.choices.push((c, first));
                }
                Step::One { folder, group, first } => {
                    let folder = own(&folder);
                    let names: BTreeSet<String> = t.files.iter().filter(|f| f.0.is_char_boundary(folder.len().min(f.0.len()))).filter_map(|f| f.0.get(..folder.len()).filter(|d| d.eq_ignore_ascii_case(&folder)).and_then(|_| f.0[folder.len()..].split_once('/'))).map(|x| x.0.to_string()).collect();
                    for name in names {
                        let c = Choice { group: group.clone(), name: name.replace('_', " ").trim().to_string(), folders: vec![format!("{folder}{}/", name.to_lowercase())], within: name.to_lowercase() == first, alone: false };
                        // (a folder without anything of the game's: the program takes it for "as the game has it")
                        if !all.get(&c.folders[0]).is_some_and(|real| *real) {
                            continue;
                        }
                        p.base.extend(c.folders.iter().filter(|_| c.within).cloned());
                        let on = c.within;
                        p.choices.push((c, on));
                    }
                }
            }
        }
        p.choices.extend(themes(t));
        // a choice of which nothing is there is none
        p.choices.retain(|c| c.0.folders.iter().any(|d| t.files.iter().any(|f| f.0.get(..d.len()).is_some_and(|x| x.eq_ignore_ascii_case(d)))));
        return p;
    }
    let real: Vec<&String> = all.iter().filter(|f| *f.1).map(|f| f.0).collect();
    let base = first(true).or_else(|| if real.len() > 1 { None } else { real.first().map(|f| f.to_string()).or_else(|| first(false)) });
    let choices = real
        .into_iter()
        .filter(|f| Some(*f) != base.as_ref())
        .map(|f| {
            let own = t.files.iter().filter_map(|x| placed(&x.0)).find(|x| x.0.eq_ignore_ascii_case(f)).map_or(f.as_str(), |x| x.0);
            let (group, name) = choice(own);
            (Choice { group, name, folders: vec![f.clone()], within: false, alone: false }, false)
        })
        .chain(themes(t))
        .collect();
    Plan { base: base.into_iter().collect(), words: Vec::new(), choices, known: false, instead: Vec::new(), leave: Vec::new(), paints: None, names: Vec::new(), lines: String::new(), code: String::new(), scripts: Vec::new() }
}

/// Songs for battles, each in a script of its own that the PC's program leaves out until it is switched on.
fn themes(t: &Tree) -> Vec<(Choice, bool)> {
    const TOP: &str = "battle-themes/options/";
    let all = t.files.iter().filter_map(|f| {
        let low = f.0.to_ascii_lowercase();
        let at = low.find(TOP).filter(|&i| i == 0 || low.as_bytes()[i - 1] == b'/')? + TOP.len();
        let name = low[at..].strip_suffix(".theme.pme").filter(|n| !n.contains('/'))?;
        let name = f.0[at..at + name.len()].replace('_', " ").trim().to_string();
        Some((Choice { group: "Battle themes".into(), name, folders: vec![low], within: false, alone: false }, false))
    });
    all.collect()
}

/// What a folder to choose from is called, and in which group it stands: "Options/AoAPortraits/Male/" is Male of AoAPortraits, "2d/Bustup/Esa/" Esa of Bustup.
fn choice(folder: &str) -> (String, String) {
    let all: Vec<&str> = folder.split('/').filter(|s| !s.is_empty() && !s.eq_ignore_ascii_case("unrealessentials")).collect();
    let tidy = |s: &str| s.replace('_', " ").trim().to_string();
    let name = all.last().map(|s| tidy(s)).unwrap_or_default();
    let group = all.len().checked_sub(2).map(|i| tidy(all[i])).filter(|g| !["options", "config", "nya"].contains(&g.to_ascii_lowercase().as_str())).unwrap_or_default();
    (group, name)
}

/// Which of the files a mod, or one of its parts, is made of.
#[derive(Default)]
struct Parts {
    packages: Vec<usize>,
    /// Packages of new clothes, all sets together.
    clothes: Vec<usize>,
    /// Films, letters and the game's own files of sounds lie in the .pak as they are.
    plain: Vec<usize>,
    archives: Vec<usize>,
    sounds: Vec<usize>,
    /// The folders these are in, in their order.
    heard: Vec<String>,
    /// Descriptions, read before anything can be settled: of clothes, of sounds; and changes to single numbers, with their language.
    notes: Vec<usize>,
    objects: Vec<(usize, String)>,
    /// What is played when, in the small scripts of the PC's programs for music, and those of single sets of clothes; and every song that none of the folders
    /// above hands out.
    music: Vec<usize>,
    themes: Vec<usize>,
    songs: Vec<usize>,
    /// Voices and other sounds that belong to a set of clothes and are heard while it is worn; and its films.
    voices: Vec<usize>,
    films: Vec<usize>,
    /// Whole scripts and texts of the game as their authors write them, and whom they are for.
    told: Vec<(usize, String)>,
    /// What scenes of their own need, as the PC's framework for them takes it.
    scenes: Vec<usize>,
    /// Programs for the PC, and what only they can use.
    more: Vec<usize>,
}

/// The languages as the game's folders are called.
const LANGUAGES: [&str; 13] = ["ja", "en", "fr", "de", "it", "es", "pt", "pl", "ru", "tr", "ko", "zh-Hans", "zh-Hant"];

/// Whom a script or a text is for: "ue-atlus-script/" holds them for the game itself, its folder "astrea" for the second story, and both may have one of a
/// language inside. Other folders mean nothing. `more`: folders that a program hands out for it.
fn audience(low: &str, more: &[(String, bool, bool)]) -> Vec<String> {
    const TOP: &str = "ue-atlus-script/";
    let usual = low.find(TOP).filter(|&i| i == 0 || low.as_bytes()[i - 1] == b'/').map(|i| (i + TOP.len(), true, false));
    let Some((at, main, second)) = more.iter().find(|m| low.starts_with(&m.0)).map(|m| (m.0.len(), m.1, m.2)).or(usual) else { return Vec::new() };
    if !low.ends_with(".flow") && !low.ends_with(".msg") || low.ends_with(".bf.flow") || low.ends_with("_unwrapped.flow") || low.ends_with("_unwrapped.msg") {
        return Vec::new();
    }
    let mut folders: Vec<&str> = low[at..].split('/').collect();
    folders.pop();
    let stories = if folders.contains(&"astrea") { (false, true) } else { (main, second) };
    let words = folders.iter().find_map(|f| LANGUAGES.iter().find(|l| l.eq_ignore_ascii_case(f)));
    [("main", stories.0), ("astrea", stories.1)].iter().filter(|s| s.1).map(|s| words.map_or(s.0.to_string(), |l| format!("{l},{}", s.0))).collect()
}

/// Buttons of a keyboard and of other consoles: this one's game never asks for them.
fn never_asked(stem: &str) -> bool {
    stem.to_ascii_lowercase().contains("/platforms/_win64/")
}

/// `which`: one of those to choose from; else the mod itself.
fn parts(t: &Tree, plan: &Plan, which: Option<&Choice>) -> Parts {
    let mut p = Parts::default();
    let mine = which.map_or(&plan.base, |c| &c.folders);
    let others: Vec<&String> = plan.choices.iter().flat_map(|c| &c.0.folders).filter(|f| !mine.contains(f)).collect();
    let in_it = |name: &str, f: &str| name.get(..f.len()).is_some_and(|d| d.eq_ignore_ascii_case(f));
    // of the same thing in two folders the later one counts; and of a film that is there for both kinds of the PC's game, the one that is called as this one's
    let mut last: HashMap<String, (usize, bool, usize)> = HashMap::new();
    let mut heard: BTreeSet<usize> = BTreeSet::new();
    let mut game_sounds = Vec::new();
    for (i, (name, _)) in t.files.iter().enumerate() {
        let low = name.to_ascii_lowercase();
        let ext = low.rsplit('.').next().unwrap_or("").to_string();
        if let Some((folder, stem, _)) = placed(name) {
            if let Some(k) = mine.iter().position(|f| f.eq_ignore_ascii_case(folder)) {
                let own = console(stem, &ext).remove(0).to_ascii_lowercase();
                let same = ext != "usm" || own.ends_with(&format!("/{}.usm", stem.to_ascii_lowercase()));
                let e = last.entry(own).or_insert((k, same, i));
                *e = (*e).max((k, same, i));
            }
            continue;
        }
        if let Some(words) = plan.words.iter().filter(|_| which.is_none()).find_map(|f| in_it(name, f).then(|| &name[f.len()..])) {
            // "en/DatItemCostumeNameDataAsset.obj.xml"
            if let Some((lang, file)) = words.split_once('/') {
                if !file.contains('/') && low.ends_with(".obj.xml") && LANGUAGES.iter().any(|l| l.eq_ignore_ascii_case(lang)) {
                    p.objects.push((i, lang.to_ascii_lowercase()));
                    continue;
                }
            }
        }
        // the innermost of the folders that are spoken of
        let long = |all: &mut dyn Iterator<Item = &String>| all.filter(|f| in_it(name, f)).map(|f| f.len()).max();
        let (own, other) = (long(&mut mine.iter()), long(&mut others.iter().copied()));
        let ours = match (own, other) {
            (Some(a), Some(b)) => a >= b,
            (Some(_), None) => true,
            (None, Some(_)) => false,
            (None, None) => which.is_none(),
        };
        if !ours {
            continue;
        }
        let k = own.and_then(|_| mine.iter().rposition(|f| in_it(name, f)));
        // beside the program itself: ryo/p3r/ and ue-toolkit/objects/
        let auto = ["ryo/p3r/", "ue-toolkit/objects/", "bgme/p3r/"].iter().position(|f| low.starts_with(f) || low.contains(&format!("/{f}"))).filter(|_| which.is_none() && !low.contains("costumes/"));
        match ext.as_str() {
            "pak" | "utoc" | "ucas" => p.archives.push(i),
            "hca" | "adx" | "wav" => match (k, auto) {
                (Some(k), _) => {
                    heard.insert(k);
                    p.sounds.push(i);
                }
                // (an older way is bgme/p3r/; a script of the mod may speak of what lies there by its number)
                (None, Some(k)) if k == 0 || k == 2 && !t.files.iter().any(|f| f.0.to_ascii_lowercase().ends_with(".pme")) => {
                    let at = low.find("/p3r/").unwrap() + 5;
                    game_sounds.push(low[..at].to_string());
                    p.sounds.push(i);
                }
                // (of use only to a script)
                _ => p.songs.push(i),
            },
            "usm" if auto == Some(0) && film(name).is_some() || k.is_some() && handed(name).is_some() => p.plain.push(i),
            "yaml" if k.is_some() || auto == Some(0) => p.notes.push(i),
            "xml" if low.ends_with(".obj.xml") && (k.is_some() || auto == Some(1)) => p.objects.push((i, "-".into())),
            "dll" if !plan.known => p.more.push(i),
            "pme" if low.contains("battle-themes/") && !low.ends_with(".theme.pme") => p.more.push(i),
            "pme" => p.music.push(i),
            "flow" | "msg" => p.told.extend(audience(&low, &plan.scripts).into_iter().map(|w| (i, w))),
            "expatch" => p.more.push(i),
            _ => {}
        }
    }
    game_sounds.dedup();
    p.heard = game_sounds.into_iter().chain(heard.into_iter().map(|k| mine[k].clone())).collect();
    for (_, _, i) in last.into_values() {
        let Some((_, stem, ext)) = placed(&t.files[i].0) else { continue };
        let clothes = stem.get(..9).is_some_and(|s| s.eq_ignore_ascii_case("costumes/"));
        match ext.to_ascii_lowercase().as_str() {
            "uasset" | "umap" | "ubulk" | "uptnl" if never_asked(stem) || plan.leave.iter().any(|f| f.eq_ignore_ascii_case(stem)) => {}
            "uasset" | "umap" | "ubulk" | "uptnl" if clothes => p.clothes.push(i),
            "uasset" | "umap" | "ubulk" | "uptnl" => p.packages.push(i),
            "usm" if clothes => p.films.extend(film(&t.files[i].0).map(|_| i)),
            "usm" | "awb" | "ufont" | "ttf" | "otf" => p.plain.push(i),
            "yaml" | "yml" if stem.rsplit('/').next().is_some_and(|n| n.len() > 4 && n.as_bytes()[..4].eq_ignore_ascii_case(b"PRE_")) => p.scenes.push(i),
            "yaml" if clothes => p.notes.push(i),
            "pme" if clothes => p.themes.push(i),
            "hca" | "adx" if clothes && stem.to_ascii_lowercase().contains("/ryo/p3r/") => p.voices.push(i),
            "hca" | "adx" => p.songs.push(i),
            "pme" | "yaml" => p.more.push(i),
            _ => {}
        }
    }
    // songs that no script asks for are of no use; a script may ask for any
    if p.music.is_empty() && p.themes.is_empty() {
        p.more.append(&mut p.songs);
    } else {
        let low: Vec<String> = t.files.iter().map(|f| f.0.to_ascii_lowercase()).collect();
        let song = |n: &String| (n.ends_with(".hca") || n.ends_with(".adx")) && !n.starts_with("ryo/") && !n.contains("/ryo/");
        p.songs = (0..low.len()).filter(|&i| song(&low[i])).collect();
        let beside: HashSet<&str> = p.songs.iter().map(|&i| &low[i][..low[i].len() - 4]).collect();
        p.notes.extend((0..low.len()).filter(|&i| low[i].strip_suffix(".yaml").is_some_and(|s| beside.contains(s))));
    }
    for l in [&mut p.packages, &mut p.clothes, &mut p.plain, &mut p.notes, &mut p.more, &mut p.songs, &mut p.music, &mut p.themes, &mut p.voices] {
        l.sort_unstable();
        l.dedup();
    }
    p
}

/// By the names of the files in an archive alone: what is in it, as `look` would say it. The sizes are not known then.
pub fn by_names(names: &[&str], title: &str) -> Result<Vec<Mod>, Wrong> {
    all_in(&Tree::of_names(names), title, "", Path::new(""), true, Arc::default())
}

/// Is there anything in it that runs on a console?
pub fn could(names: &[&str]) -> bool {
    by_names(names, "").is_ok()
}

/// The names in an archive that has not been fetched, out of its first 32 bytes and its last ones. `all`: how long it is. None: they do not stand there.
pub fn names_far(name: &str, first: &[u8], last: &[u8], all: u64) -> Option<Vec<String>> {
    Some(Tree::far(name, first, last, all)?.files.into_iter().map(|f| f.0).collect())
}

/// What a dropped folder or file is, without making anything yet: the mod, every set of clothes in it as one of its own, and what it brings to choose from.
pub fn look(p: &Path) -> Result<Vec<Mod>, Wrong> {
    look_as(p, None, true)
}

/// The same; `title`: what the mod is called, whatever it calls itself. `read`: its own program is asked what there is to choose from; else it is told by the names
/// of the folders, as `by_names` does.
pub fn look_as(p: &Path, title: Option<&str>, read: bool) -> Result<Vec<Mod>, Wrong> {
    let t = Tree::open(p)?;
    let own = if p.is_dir() { p.file_name() } else { p.file_stem() }.unwrap_or_default().to_string_lossy().into_owned();
    let (config, read) = notes(&t, read);
    all_in(&t, title.unwrap_or(&own), &config, p, title.is_some(), Arc::new(read))
}

/// "Costumes/overrides.yaml": which clothes stand back for which others, one after the other.
fn is_instead(low: &str) -> bool {
    low.strip_suffix("costumes/overrides.yaml").is_some_and(|t| t.is_empty() || t.ends_with('/'))
}

/// The people, the numbers and the names in it.
fn instead(s: &str) -> Vec<(usize, u16, String)> {
    let mut out: Vec<(Option<usize>, Option<u16>, String)> = Vec::new();
    for l in s.trim_start_matches('\u{FEFF}').lines().map(|l| l.split(" #").next().unwrap_or("").trim()).filter(|l| !l.starts_with('#')) {
        let (l, new) = l.strip_prefix("- ").map_or((l, false), |r| (r.trim(), true));
        if new || out.is_empty() {
            out.push((None, None, String::new()));
        }
        let (Some((k, v)), Some(last)) = (l.split_once(':'), out.last_mut()) else { continue };
        let v = v.trim().trim_matches(['"', '\'']);
        match k.trim() {
            "character" => last.0 = PEOPLE.iter().position(|p| p.0.eq_ignore_ascii_case(v) || p.1.eq_ignore_ascii_case(v)),
            "original_costume_id" => last.1 = v.parse().ok(),
            "new_costume_name" => last.2 = v.to_string(),
            _ => {}
        }
    }
    out.into_iter().filter_map(|(who, n, name)| Some((who?, n.filter(|n| *n > 0)?, name))).filter(|x| !x.2.is_empty()).collect()
}

/// What the mod says of itself, and what of it has to be read before it is known what there is. `read`: its program, too, where nobody has written down what
/// that does with the folders beside it.
fn notes(t: &Tree, read: bool) -> (String, Read) {
    let note = (0..t.files.len()).filter(|&i| t.files[i].0.rsplit('/').next().is_some_and(|x| x.eq_ignore_ascii_case("ModConfig.json"))).min_by_key(|&i| t.files[i].0.len());
    let low: Vec<String> = t.files.iter().map(|f| f.0.to_lowercase()).collect();
    let top = note.and_then(|i| low[i].rsplit_once('/')).map_or(String::new(), |x| x.0.to_string() + "/");
    let beside = |i: usize| note.is_some() && low[i].strip_prefix(&top).is_some_and(|n| n.ends_with(".dll") && !n.contains('/')) && t.files[i].1.size() < 1 << 23;
    let known = t.files.iter().any(|f| recipes::of(f.0.rsplit('/').next().unwrap_or("")).is_some());
    // (sets of clothes are called by a name that only their own note says)
    let named = |i: usize| is_instead(&low[i]) || low[i].contains("costumes/") && low[i].ends_with("/config.yaml");
    let want: Vec<usize> = (0..t.files.len()).filter(|&i| Some(i) == note || read && !known && beside(i) || named(i)).collect();
    let got = Mutex::new(HashMap::new());
    let _ = t.each(&want, &|i, b| {
        lock(&got).insert(i, b);
        Ok(())
    });
    let got = got.into_inner().unwrap_or_else(|e| e.into_inner());
    let config = note.and_then(|i| got.get(&i)).map(|b| text(b)).unwrap_or_default();
    let program = told(&config, "ModDll").and_then(|n| got.iter().find(|g| low[*g.0].strip_prefix(&top).is_some_and(|f| f.eq_ignore_ascii_case(n.trim()))));
    let there = |p: &str| {
        let p = top.clone() + &p.to_lowercase();
        low.iter().any(|f| f.strip_prefix(&p).is_some_and(|r| r.is_empty() || r.starts_with('/')))
    };
    let steps = told(&config, "ModId").and_then(|n| recipes::of_mod(n.trim())).or_else(|| program.and_then(|g| program::steps(g.1, &there))).unwrap_or_default();
    // the sets by all the names they have
    let mut sets: HashMap<(usize, String), String> = HashMap::new();
    let mut names = BTreeMap::new();
    for i in 0..low.len() {
        let Some((who, name, rest)) = placed(&t.files[i].0).and_then(|x| worn(x.1)) else { continue };
        let folder = name.to_lowercase();
        sets.entry((who, folder.clone())).or_insert_with(|| folder.clone());
        if let Some(b) = got.get(&i).filter(|_| rest.eq_ignore_ascii_case("config")) {
            if let Some((_, n)) = sound::notes(&text(b)).into_iter().find(|n| n.0 == "name" && !n.1.is_empty()) {
                sets.insert((who, n.to_lowercase()), folder.clone());
                names.insert((who, folder), n);
            }
        }
    }
    let all = (0..low.len()).filter(|&i| is_instead(&low[i])).filter_map(|i| got.get(&i)).flat_map(|b| instead(&text(b)));
    let by = |who: usize, name: &str| sets.get(&(who, name.to_lowercase())).cloned().map(By::Set).or_else(|| game_has(PEOPLE[who].2, name).map(By::Own));
    let instead = all.filter_map(|(who, number, name)| Some(Instead { who, number, by: by(who, &name)? })).collect();
    (config, Read { top, steps, instead, names })
}

/// What a mod's program does with its folders, as it would stand in recipes.txt; for whoever keeps that list.
pub fn recipe(p: &Path) -> Option<String> {
    let (config, read) = notes(&Tree::open(p).ok()?, true);
    let lines: String = read.steps.iter().map(|s| format!("{s}\n")).collect();
    (!lines.is_empty()).then(|| format!("{}\n{lines}", told(&config, "ModDll").unwrap_or_default().trim()))
}

/// What of an archive or a folder ends so, laid down in `to`: each folder of it as one of its own, and only small files.
pub(crate) fn pulled(p: &Path, end: &str, to: &Path) -> Vec<PathBuf> {
    let Ok(t) = Tree::open(p) else { return Vec::new() };
    let want: Vec<usize> = (0..t.files.len()).filter(|&i| t.files[i].0.to_ascii_lowercase().ends_with(end) && t.files[i].1.size() <= 4 << 20).take(256).collect();
    let folders: BTreeSet<&str> = want.iter().map(|&i| t.files[i].0.rsplit_once('/').map_or("", |x| x.0)).collect();
    let folders: Vec<&str> = folders.into_iter().collect();
    let places: Vec<PathBuf> = (0..folders.len()).map(|k| to.join(k.to_string())).collect();
    if places.iter().any(|d| std::fs::create_dir_all(d).is_err()) {
        return Vec::new();
    }
    let _ = t.each(&want, &|i, b| {
        let (folder, name) = t.files[i].0.rsplit_once('/').unwrap_or(("", &t.files[i].0));
        let safe: String = name.chars().map(|c| if c.is_ascii_alphanumeric() || "-_. ".contains(c) { c } else { '_' }).collect();
        if let Ok(k) = folders.binary_search(&folder) {
            let _ = std::fs::write(places[k].join(safe), b);
        }
        Ok(())
    });
    places
}

/// A folder's name on the card has to be shorter than 64 letters, with the mod's number behind it.
const LONG: usize = 53;

fn all_in(t: &Tree, own: &str, config: &str, p: &Path, strict: bool, read: Arc<Read>) -> Result<Vec<Mod>, Wrong> {
    let plan = plan(t, &read);
    let w = parts(t, &plan, None);
    let ends = |i: &usize, e: &str| t.files[*i].0.to_ascii_lowercase().ends_with(e);
    let size = |all: &[usize]| all.iter().map(|&i| t.files[i].1.size()).sum::<u64>();
    let version = told(config, "ModVersion").map(|v| plain(&v, 16)).unwrap_or_default();
    // the sets of clothes that bring a model; the others only hand out what is there already
    let set = |i: usize| placed(&t.files[i].0).and_then(|x| worn(x.1)).map(|(who, name, rest)| ((who, name.to_ascii_lowercase()), name, rest));
    let mut sets: BTreeMap<(usize, String), (String, u64, bool)> = BTreeMap::new();
    for (key, name, _) in w.clothes.iter().filter_map(|&i| set(i)).filter(|s| MODELS.iter().any(|m| m.0.eq_ignore_ascii_case(s.2)) || ENDS.iter().any(|e| e.0.eq_ignore_ascii_case(s.2))) {
        sets.entry(key).or_insert((name.to_string(), 0, false));
    }
    // and those that are made of models of the game's own, or of what lies elsewhere in the mod, under a name the game has no clothes of
    for (key, name, rest) in w.notes.iter().filter(|_| !plan.known).filter_map(|&i| set(i)) {
        if rest.eq_ignore_ascii_case("config") && game_has(PEOPLE[key.0].2, read.name(key.0, name)).is_none() {
            sets.entry(key).or_insert((name.to_string(), 0, false));
        }
    }
    for &i in w.clothes.iter().chain(&w.voices) {
        if let Some(s) = set(i).and_then(|s| sets.get_mut(&s.0)) {
            s.1 += t.files[i].1.size();
        }
    }
    // what gets lost, and of which of them
    let mut lost = false;
    for &i in &w.more {
        match set(i) {
            Some(s) => sets.get_mut(&s.0).map_or(&mut lost, |s| &mut s.2).clone_from(&true),
            // (songs and notes that the mod's own program does not touch are nothing that is missing)
            None => lost |= !plan.known || ends(&i, ".expatch") && plan.code.is_empty(),
        }
    }
    let mut all: Vec<Mod> = Vec::new();
    let title = [told(config, "ModName").filter(|_| !strict).unwrap_or_default(), own.trim_end_matches("_P").to_string()].iter().map(|n| plain(n, 48)).find(|n| !n.is_empty()).unwrap_or_else(|| format!("mod {:04x}", city64(own.as_bytes()) as u16));
    let paks = w.archives.iter().filter(|i| ends(i, ".pak")).count();
    // sets that only say what is to be worn, of what lies in the mod: in the place of the game's own of that name, and those it does not have have no place
    let dressed = |here: bool| w.notes.iter().filter_map(|&i| set(i)).any(|s| !sets.contains_key(&s.0) && game_has(PEOPLE[s.0.0].2, read.name(s.0.0, s.1)).is_some() == here);
    lost |= !plan.known && dressed(false);
    // clothes of the game's own in the place of others of its own
    let swapped = if read.instead.is_empty() { t.files.iter().filter(|f| is_instead(&f.0.to_lowercase())).count() } else { read.instead.iter().filter(|x| matches!(x.by, By::Own(_))).count() };
    let lists: Vec<usize> = w.objects.iter().chain(&w.told).map(|o| o.0).chain(w.music.iter().copied()).collect();
    if !w.packages.is_empty() || !w.plain.is_empty() || paks > 0 || !w.sounds.is_empty() || !lists.is_empty() || swapped > 0 || !plan.code.is_empty() {
        let songs: &[usize] = if w.music.is_empty() { &[] } else { &w.songs };
        let bytes = [&w.packages[..], &w.plain, &w.archives, &w.sounds, &lists, songs].iter().map(|l| size(l)).sum();
        let things = w.packages.iter().filter(|i| ends(i, ".uasset") || ends(i, ".umap")).count() + w.plain.len() + paks + w.sounds.len() + lists.len() + swapped;
        all.push(Mod { folder: title.clone(), name: title.clone(), version: version.clone(), things, bytes, part: lost, clothes: None, choice: None, of: String::new(), on: true, keys: Vec::new(), rank: 0, from: p.into(), read: read.clone() });
    } else if dressed(true) {
        // (of the game's own things: they are in none of the mod's files)
        lost = true;
    }
    let base = !all.is_empty();
    let of = if base { title.clone() } else { String::new() };
    for ((who, key), (name, bytes, part)) in sets {
        let (_, person, number, ..) = PEOPLE[who];
        let new = game_has(number, read.name(who, &name)).is_none();
        // (by the name its own note gives it, as the PC shows it; by its folder's where two would be called the same)
        let called = |n: &str| format!("{}, {person}", plain(&n.replace('_', " "), 38));
        let name = Some(called(read.name(who, &name))).filter(|n| !all.iter().any(|m| m.folder.eq_ignore_ascii_case(n))).unwrap_or_else(|| called(&name));
        // several for one person: only the player knows which, and until he says so the first; beside a mod that is a great deal more than clothes none
        let mut places: Vec<u16> = read.instead.iter().filter(|x| x.who == who && x.by == By::Set(key.clone())).map(|x| x.number).collect();
        let asked = !places.is_empty();
        if new && !asked {
            places = PEOPLE[who].3.to_vec();
        }
        let mut keys: Vec<u64> = places.iter().map(|n| (number as u64) << 16 | *n as u64).collect();
        keys.sort_unstable();
        keys.dedup();
        let taken = |m: &Mod| m.on && m.clothes.is_some() && m.keys.iter().any(|k| keys.contains(k));
        let on = !new && !asked || !all.iter().any(taken) && (asked || !all.first().is_some_and(|m| m.clothes.is_none() && m.things > 100));
        all.push(Mod { folder: name.clone(), name, version: version.clone(), things: 1, bytes, part, clothes: Some((number, key)), choice: None, of: of.clone(), on, keys, rank: 1, from: p.into(), read: read.clone() });
    }
    // what there is to choose from: beside the mod itself nothing of it goes along unasked; where it is all there is, as much as fits together
    let mut seen: HashSet<String> = all.iter().map(|m| m.folder.to_ascii_lowercase()).collect();
    for (k, (c, first)) in plan.choices.iter().enumerate() {
        let q = parts(t, &plan, Some(c));
        let own: Vec<usize> = [&q.packages, &q.plain, &q.archives, &q.sounds, &q.music].into_iter().flatten().copied().chain(q.objects.iter().chain(&q.told).map(|o| o.0)).collect();
        if own.is_empty() {
            continue;
        }
        let real = |i: usize| placed(&t.files[i].0).filter(|x| !matches!(x.2.to_ascii_lowercase().as_str(), "ubulk" | "uptnl"));
        let mut keys: Vec<u64> = q.packages.iter().chain(&q.plain).filter_map(|&i| real(i)).map(|x| known(&x.1.to_ascii_lowercase())).collect();
        keys.sort_unstable();
        keys.dedup();
        let things = keys.len() + q.archives.iter().filter(|i| ends(i, ".pak")).count() + q.sounds.len() + q.objects.len() + q.music.len() + q.told.len();
        if plan.known {
            // its own program says which stand in each other's way: those of one group
            keys = if c.group.is_empty() || c.alone { Vec::new() } else { vec![city64(c.group.to_lowercase().as_bytes())] };
        }
        // (words that mean nothing without what they are said of)
        let bare = ["on", "off", "enabled", "disabled", "yes", "no", "default", "none", "normal", "high", "low", "medium"].contains(&c.name.to_lowercase().as_str()) || !c.name.chars().any(char::is_alphabetic);
        let words = if c.group.is_empty() || plan.known && !bare { c.name.clone() } else { format!("{} {}", c.group, c.name) };
        // (the part's own name whole, and as much of the mod's as there is room for, to the end of a word)
        let called = |words: &str| {
            let words = plain(words, LONG - 2 - 22);
            let (all, room) = (plain(&title, LONG), LONG - 2 - words.len());
            let short = plain(&all, room);
            let end = if short.len() < all.len() && !all[short.len()..].starts_with(' ') { short.rfind(' ').filter(|i| *i > 9).unwrap_or(short.len()) } else { short.len() };
            format!("{}, {words}", short[..end].trim_end_matches([' ', ',', '-']))
        };
        // (two of one name: what they are of tells them apart)
        let mut name = match called(&words) {
            n if seen.contains(&n.to_ascii_lowercase()) && !c.group.is_empty() => called(&format!("{} {}", c.group, c.name)),
            n => n,
        };
        while !seen.insert(name.to_ascii_lowercase()) {
            name.push('+');
        }
        let mut m = Mod { folder: name.clone(), name, version: version.clone(), things, bytes: size(&own), part: false, clothes: None, choice: Some(c.clone()), of: of.clone(), on: *first, keys, rank: 2 + k as u32, from: p.into(), read: read.clone() };
        if !plan.known {
            m.on = !base && !all.iter().any(|o| o.on && o.against(&m));
        }
        all.push(m);
    }
    if all.is_empty() {
        return Err(match () {
            _ if lost || !w.more.is_empty() || !w.clothes.is_empty() => Wrong::OnlyPc,
            _ if t.files.iter().any(|f| f.0.to_ascii_lowercase().ends_with(".rar")) => Wrong::Archive,
            _ => Wrong::Nothing,
        });
    }
    Ok(all)
}

/// One part of a mod, ready for the card: what goes into its folder.
pub struct Made {
    pub folder: String,
    pub files: Files,
    /// Something of it had to stay behind.
    pub part: bool,
}

/// What becomes of a file.
#[derive(Clone, Copy)]
enum Use {
    Package,
    Bulk(u8),
    Plain,
    Archive,
    Sound,
    /// Read once all of them are there.
    Note,
}

/// One part of a mod on its way.
struct Work<'a> {
    m: &'a Mod,
    plan: &'a Plan,
    parts: Parts,
    spool: Spool,
    pak: Mutex<Pak>,
    /// Archives of its own: .pak, .utoc and .ucas by their common name.
    trios: Mutex<BTreeMap<String, [Option<Vec<u8>>; 3]>>,
    sounds: Option<Sounds>,
    notes: Mutex<BTreeMap<usize, Vec<u8>>>,
    /// What is to be worn, as changes to the game's own table of clothes.
    worn: Mutex<String>,
    /// Materials that only a PC can use, as what the game's own of the same name are to be made with: a line for the colours each.
    fed: Mutex<BTreeMap<String, String>>,
    /// Materials that are nothing without their shaders, and all that the mod's things are made of, by their numbers.
    bare: Mutex<HashSet<u64>>,
    made_of: Mutex<HashSet<u64>>,
    /// The films by the names they get, in small letters.
    films: HashSet<String>,
    lost: AtomicBool,
    /// Why, the first time.
    wrong: Mutex<Option<Wrong>>,
    room: PathBuf,
}

fn lock<T>(m: &Mutex<T>) -> std::sync::MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

fn text(b: &[u8]) -> String {
    String::from_utf8_lossy(b).into_owned()
}

/// Whose clothes, which of the game's own numbers, what of them, and the model that takes its place.
type Worn = Vec<(u8, u16, &'static str, String)>;

impl<'a> Work<'a> {
    fn new(t: &Tree, m: &'a Mod, plan: &'a Plan, parts: Parts, room: PathBuf) -> Self {
        let scripts = if m.clothes.is_some() { &parts.themes } else { &parts.music };
        let heard = if m.clothes.is_some() { &parts.voices } else { &parts.sounds };
        let sounds = (!scripts.is_empty() || !heard.is_empty()).then(|| Sounds::new(room.join("sounds")));
        let (spool, pak) = (Spool::new(room.join("mod_P.ucas")), Mutex::new(Pak::new(room.join("mod_P.pak"))));
        let films = parts.plain.iter().filter_map(|&i| goes_as(&t.files[i].0)).map(|n| n[0].to_ascii_lowercase()).collect();
        Self { films, m, plan, parts, spool, pak, trios: Mutex::default(), sounds, notes: Mutex::default(), worn: Mutex::default(), fed: Mutex::default(), bare: Mutex::default(), made_of: Mutex::default(), lost: AtomicBool::new(false), wrong: Mutex::default(), room }
    }

    /// Which files it wants, and what for. `t`: the mod they are in.
    fn wants(&self, t: &Tree) -> Vec<(usize, Use)> {
        let p = &self.parts;
        let bulk = |i: usize| match placed(&t.files[i].0).map(|x| x.2.to_ascii_lowercase()).as_deref() {
            Some("ubulk") => Use::Bulk(3),
            Some("uptnl") => Use::Bulk(4),
            _ => Use::Package,
        };
        if let Some((number, set)) = &self.m.clothes {
            // all that is in its own folder
            let own = |i: &usize| placed(&t.files[*i].0).and_then(|x| worn(x.1)).is_some_and(|w| PEOPLE[w.0].2 == *number && w.1.eq_ignore_ascii_case(set));
            let mut out: Vec<(usize, Use)> = p.clothes.iter().filter(|i| own(i)).map(|&i| (i, bulk(i))).chain(p.notes.iter().chain(&p.themes).filter(|i| own(i)).map(|&i| (i, Use::Note))).collect();
            out.extend(p.voices.iter().filter(|i| own(i)).map(|&i| (i, Use::Sound)));
            out.extend(p.films.iter().filter(|i| own(i)).map(|&i| (i, Use::Plain)));
            if p.themes.iter().any(|i| own(i)) {
                out.extend(p.songs.iter().map(|&i| (i, Use::Sound)));
            }
            return out;
        }
        let all = |l: &[usize], u: Use| l.iter().map(|&i| (i, u)).collect::<Vec<_>>();
        let mut out: Vec<(usize, Use)> = p.packages.iter().map(|&i| (i, bulk(i))).collect();
        out.extend([all(&p.plain, Use::Plain), all(&p.archives, Use::Archive), all(&p.sounds, Use::Sound), all(&p.notes, Use::Note)].concat());
        out.extend(p.objects.iter().chain(&p.told).map(|o| (o.0, Use::Note)));
        out.extend(all(&p.scenes, Use::Note));
        if !p.music.is_empty() {
            out.extend([all(&p.songs, Use::Sound), all(&p.music, Use::Note)].concat());
        }
        out.extend(self.plan.paints.filter(|_| self.m.choice.is_none()).map(|i| (i, Use::Note)));
        out
    }

    /// What is wrong with one thing costs that thing only; a full disk costs everything.
    fn kept(&self, r: Result<(), Wrong>) -> Result<(), Wrong> {
        match r {
            Err(w @ (Wrong::Full | Wrong::TooLarge)) => Err(w),
            Err(w) => {
                self.lost.store(true, Ordering::Relaxed);
                lock(&self.wrong).get_or_insert(w);
                Ok(())
            }
            Ok(()) => Ok(()),
        }
    }

    fn package(&self, stem: &str, ext: &str, b: &[u8]) -> Result<(), Wrong> {
        if package::only_pc(b) {
            let name = stem.rsplit('/').next().unwrap_or(stem);
            let said = |v: &[f32]| v.iter().map(f32::to_string).collect::<Vec<_>>().join(" ");
            let lines: String = package::values(b).iter().map(|(what, v)| format!("material\t{name}\t{what}\t{}\n", said(v))).collect();
            // (with its numbers and colours the game's own looks like it; one that has none of them has only its shaders)
            if lines.is_empty() && !self.plan.instead.iter().any(|i| i.0.eq_ignore_ascii_case(stem)) {
                // one of the game's own is missed by the game
                let of_the_game = name.split_once('_').is_some_and(|n| ["m", "mm", "mi"].contains(&n.0.to_ascii_lowercase().as_str()));
                self.lost.fetch_or(of_the_game, Ordering::Relaxed);
                lock(&self.bare).insert(u64::from_le_bytes(number_of(stem)));
            }
            lock(&self.fed).entry(name.to_lowercase()).or_insert(lines);
            return Ok(());
        }
        let mut own = Vec::new();
        if let Ok(h) = pack::Head::read(b) {
            lock(&self.made_of).extend(&h.needs);
            for (from, to) in self.plan.instead.iter().filter(|i| h.needs.contains(&u64::from_le_bytes(number_of(&i.0)))) {
                if own.is_empty() {
                    own = b.to_vec();
                }
                package::instead(&mut own, from, to);
            }
        }
        if let Some(new) = (!self.plan.names.is_empty()).then(|| package::renamed(if own.is_empty() { b } else { &own }, &self.plan.names)).flatten() {
            own = new;
        }
        self.kept(self.spool.package(stem, ext, if own.is_empty() { b } else { &own }))
    }

    fn take(&self, t: &Tree, i: usize, u: Use, b: &[u8]) -> Result<(), Wrong> {
        let name = &t.files[i].0;
        match u {
            Use::Package | Use::Bulk(_) | Use::Plain => {
                if matches!(u, Use::Plain) {
                    let Some(mut names) = goes_as(name) else { return Ok(()) };
                    // (one that stands for a second size as well does so only where the mod has none of that size)
                    let mut first = true;
                    names.retain(|n| std::mem::take(&mut first) || !self.films.contains(&n.to_ascii_lowercase()));
                    return self.kept(lock(&self.pak).add(names, b));
                }
                let Some((_, stem, ext)) = placed(name) else { return Ok(()) };
                match u {
                    Use::Bulk(kind) => self.kept(self.spool.bulk(stem, ext, kind, b)),
                    _ => self.package(stem, ext, b),
                }
            }
            Use::Archive => {
                let (stem, ext) = name.rsplit_once('.').unwrap_or((name, ""));
                let k = ["pak", "utoc", "ucas"].iter().position(|e| e.eq_ignore_ascii_case(ext)).unwrap_or(0);
                lock(&self.trios).entry(stem.to_ascii_lowercase()).or_default()[k] = Some(b.to_vec());
                Ok(())
            }
            Use::Sound => {
                if let Some(s) = &self.sounds {
                    if !s.add(i, b)? {
                        self.lost.store(true, Ordering::Relaxed);
                    }
                }
                Ok(())
            }
            Use::Note => {
                lock(&self.notes).insert(i, b.to_vec());
                Ok(())
            }
        }
    }

    /// What is to be worn: the models in the folder of its own set of clothes, and what notes say of others.
    fn worn(&self, t: &Tree) -> Worn {
        let mut all = Worn::new();
        let notes = lock(&self.notes);
        let set = |i: usize| placed(&t.files[i].0).and_then(|x| worn(x.1));
        let of = |who: usize, folder: &str| {
            let asked: Vec<u16> = self.m.read.instead.iter().filter(|x| x.who == who && matches!(&x.by, By::Set(s) if s.eq_ignore_ascii_case(folder))).map(|x| x.number).collect();
            if asked.is_empty() { game_has(PEOPLE[who].2, self.m.read.name(who, folder)).map_or_else(|| PEOPLE[who].3.to_vec(), |n| vec![n]) } else { asked }
        };
        if self.m.clothes.is_none() && self.m.choice.is_none() {
            for x in &self.m.read.instead {
                let By::Own(n) = x.by else { continue };
                let (who, hair) = (PEOPLE[x.who].2, if HAIR[x.who].contains(&n) { n } else { 0 });
                let of = |what: &str| format!("Xrd777/Characters/Player/PC{who:04}/Models/SK_PC{who:04}_{what}");
                all.push((who, x.number, "Costume", of(&format!("C{n:03}"))));
                if !HAIR[x.who].is_empty() {
                    all.push((who, x.number, "Hair", of(&format!("H{hair:03}"))));
                }
            }
        }
        if let Some((number, own)) = &self.m.clothes {
            for &i in &self.parts.clothes {
                let Some((_, stem, ext)) = placed(&t.files[i].0) else { continue };
                let Some((who, name, rest)) = worn(stem) else { continue };
                let Some((_, what)) = MODELS.iter().find(|m| m.0.eq_ignore_ascii_case(rest)) else { continue };
                if PEOPLE[who].2 == *number && name.eq_ignore_ascii_case(own) && ext.eq_ignore_ascii_case("uasset") {
                    all.extend(of(who, own).into_iter().map(|n| (*number, n, *what, stem.to_string())));
                }
            }
        }
        for (&i, b) in notes.iter() {
            let Some((who, folder, _)) = set(i) else { continue };
            let said = sound::notes(&text(b));
            if self.m.clothes.is_none() && game_has(PEOPLE[who].2, self.m.read.name(who, folder)).is_none() {
                continue; // clothes the game does not have, made of what is there: nobody asks for them yet
            }
            let mut what = "";
            for (k, v) in &said {
                match k.as_str() {
                    "mesh_path" => {
                        let Some((_, what)) = MODELS.iter().find(|m| m.1.eq_ignore_ascii_case(what)) else { continue };
                        let low = v.to_ascii_lowercase();
                        let stem = ["/game/", "p3r/content/"].iter().find_map(|p| low.starts_with(p).then(|| &v[p.len()..])).unwrap_or(v);
                        let stem = stem.strip_suffix(".uasset").unwrap_or(stem).split('.').next().unwrap_or(stem);
                        all.extend(of(who, folder).into_iter().map(|n| (PEOPLE[who].2, n, *what, stem.to_string())));
                    }
                    _ if v.is_empty() => what = k,
                    _ => {}
                }
            }
        }
        // (a model in the set's folder that its note names as well: what is said last counts)
        let last: HashMap<(u8, u16, &str), usize> = all.iter().enumerate().map(|(i, w)| ((w.0, w.1, w.2), i)).collect();
        all.into_iter().enumerate().filter(|(i, w)| last[&(w.0, w.1, w.2)] == *i).map(|x| x.1).collect()
    }

    /// The pictures this set of clothes brings for the end of an attack of all: whose, which, and where they are.
    fn ends<'t>(&self, t: &'t Tree) -> Vec<(u8, &'static str, &'t str)> {
        let Some((number, set)) = &self.m.clothes else { return Vec::new() };
        let of = |&i: &usize| {
            let (_, stem, ext) = placed(&t.files[i].0)?;
            let (who, name, rest) = worn(stem).filter(|w| PEOPLE[w.0].2 == *number && w.1.eq_ignore_ascii_case(set))?;
            let what = ENDS.iter().find(|e| e.0.eq_ignore_ascii_case(rest)).filter(|_| ext.eq_ignore_ascii_case("uasset") && !name.is_empty())?;
            Some((PEOPLE[who].2, what.1, stem))
        };
        self.parts.clothes.iter().filter_map(of).collect()
    }

    fn done(self, t: &Tree) -> Result<Made, Wrong> {
        let mut out: Files = Vec::new();
        let mut lost = self.lost.load(Ordering::Relaxed) || !lock(&self.bare).is_disjoint(&lock(&self.made_of));
        let spare = |n: &str| self.room.join(n);
        let packages = self.spool.files()?;
        let pak = self.pak.into_inner().unwrap_or_else(|e| e.into_inner());
        let ours = packages.is_some() || !pak.is_empty();
        if ours {
            out.push(("paks/mod_P.pak".into(), pak.body()?));
            if let Some((toc, cas)) = packages {
                out.extend([("paks/mod_P.utoc".into(), toc.into()), ("paks/mod_P.ucas".into(), cas)]);
            }
        }
        let mut wrong = self.wrong.into_inner().unwrap_or_else(|e| e.into_inner());
        let mut seen = HashSet::new();
        for (stem, [pak, toc, cas]) in self.trios.into_inner().unwrap_or_else(|e| e.into_inner()) {
            let Some(pak) = pak else { continue };
            // (an archive whose list is empty holds nothing: somebody forgot it there)
            if [&toc, &cas].iter().any(|b| b.as_ref().is_some_and(|b| b.is_empty())) {
                continue;
            }
            // it goes before the game's own only if its name ends so
            let own = t.files.iter().map(|f| f.0.as_str()).find(|n| n.len() == stem.len() + 4 && n.is_char_boundary(stem.len()) && n[..stem.len()].eq_ignore_ascii_case(&stem)).map_or(stem.as_str(), |n| &n[..stem.len()]);
            let base = plain(&own.rsplit('/').next().unwrap_or(own).replace('_', " "), 60).replace(' ', "_");
            let base = if base.to_ascii_lowercase().ends_with("_p") { base } else { base + "_P" };
            // (a mod made here before has an archive of the name that the loose files above get)
            let base = if ours && base.eq_ignore_ascii_case("mod_P") { "mod_2_P".to_string() } else { base };
            if !seen.insert(base.to_lowercase()) {
                continue;
            }
            let made = pack::sound(&pak).and_then(|_| match (toc, cas) {
                (Some(toc), Some(cas)) => pack::repack(toc, cas).map(Some),
                _ => Ok(None),
            });
            match made {
                Ok(two) => {
                    if let Some((toc, cas)) = two {
                        out.extend([(format!("paks/{base}.utoc"), toc.into()), (format!("paks/{base}.ucas"), cas.into())]);
                    }
                    out.push((format!("paks/{base}.pak"), pak.into()));
                }
                Err(w) => {
                    lost = true;
                    wrong.get_or_insert(w);
                }
            }
        }
        let notes = self.notes.into_inner().unwrap_or_else(|e| e.into_inner());
        if let Some(s) = self.sounds {
            let names: Vec<&str> = t.files.iter().map(|f| f.0.as_str()).collect();
            // what the scripts say: all of them at once, they may use each other's words
            let mine = |i: &&usize| notes.contains_key(*i);
            let scripts = if self.m.clothes.is_some() { &self.parts.themes } else { &self.parts.music };
            let texts: Vec<String> = scripts.iter().filter(mine).map(|i| text(&notes[i])).collect();
            let songs: Vec<&str> = self.parts.songs.iter().map(|&i| names[i].rsplit('/').next().and_then(|n| n.rsplit_once('.')).map_or("", |n| n.0)).collect();
            let read = pme::read(&texts.iter().map(String::as_str).collect::<Vec<_>>(), &songs);
            lost |= !read.left.is_empty();
            let themes: Vec<sound::Theme> = read
                .lines
                .into_iter()
                .filter_map(|l| match l.song {
                    pme::Song::File(k) => Some(sound::Theme { cue: l.cue, song: Some(self.parts.songs[k]), theme: l.theme }),
                    pme::Song::Silence => Some(sound::Theme { cue: l.cue, song: None, theme: l.theme }),
                    pme::Song::Game(_) => None,
                })
                .collect();
            // (clothes have a folder of sounds of their own)
            let mut heard = self.parts.heard.clone();
            if let Some((number, set)) = &self.m.clothes {
                let own = |i: &&usize| placed(names[**i]).and_then(|x| worn(x.1)).is_some_and(|w| PEOPLE[w.0].2 == *number && w.1.eq_ignore_ascii_case(set));
                let low = self.parts.voices.iter().filter(own).map(|&i| names[i].to_ascii_lowercase());
                heard = low.filter_map(|n| n.find("/ryo/p3r/").map(|at| n[..at + 9].to_string())).collect::<BTreeSet<_>>().into_iter().collect();
            }
            if let Some((list, heap)) = s.files(&names, &heard, &themes, &|i| notes.get(&i).map(|b| text(b)), spare(sound::HEAP))? {
                out.extend([(sound::LIST.into(), list.into_bytes().into()), (sound::HEAP.into(), heap)]);
            }
        }
        let mut lines = self.worn.into_inner().unwrap_or_else(|e| e.into_inner());
        for (i, words) in &self.parts.objects {
            let name = t.files[*i].0.rsplit('/').next().unwrap_or("");
            let Some(b) = notes.get(i).filter(|b| !b.is_empty()) else { continue };
            match objects::read(&name[..name.len().saturating_sub(8)], &text(b), words) {
                Some(l) => lines += &l,
                None => lost = true,
            }
        }
        // places nobody knew before, and the scenes that happen there
        let here = |i: &usize| placed(&t.files[*i].0).map(|x| format!("{}.{}", x.1, x.2));
        for p in self.parts.packages.iter().filter_map(here) {
            lines += &evt::place(&p).unwrap_or_default();
        }
        for (b, p) in self.parts.scenes.iter().filter_map(|i| Some((notes.get(i)?, here(i)?))) {
            match evt::scene(&p, &text(b)) {
                Some(l) => lines += &l,
                None => lost = true,
            }
        }
        if self.m.choice.is_none() && self.m.clothes.is_none() {
            lines += &self.plan.lines;
        }
        // whole scripts and texts go to a file of their own, and each thing of the game's that they belong to is told where
        let mut told = Vec::new();
        for (i, words) in &self.parts.told {
            let name = t.files[*i].0.rsplit('/').next().unwrap_or("");
            let Some((name, kind)) = name.rsplit_once('.') else { continue };
            let Some(b) = notes.get(i).filter(|b| !b.is_empty()) else { continue };
            let script = kind.eq_ignore_ascii_case("flow");
            match if script { flow::script(&text(b)) } else { msg::texts(&text(b)) } {
                Ok(d) => {
                    told.resize(told.len().next_multiple_of(16), 0);
                    lines += &objects::line(words, name, if script { "BfAsset" } else { "BmdAsset" }, "mBuf", &format!("@{} {}", told.len(), d.len()));
                    told.extend(d);
                }
                Err(_) => lost = true,
            }
        }
        if !told.is_empty() {
            out.push(("scripts.bin".into(), told.into()));
        }
        let fed: String = self.fed.into_inner().unwrap_or_else(|e| e.into_inner()).into_values().collect();
        let mut colours = String::new();
        if let Some(b) = self.plan.paints.and_then(|i| notes.get(&i)) {
            match clr::colours(b) {
                Some(c) => {
                    colours = c.list;
                    lines += &c.objects;
                }
                None => lost = true,
            }
        }
        if !fed.is_empty() && colours.is_empty() {
            colours = "colours 1\n".into();
        }
        if !colours.is_empty() {
            out.push(("colours.txt".into(), (colours + &fed).into_bytes().into()));
        }
        if !self.plan.code.is_empty() && self.m.choice.is_none() && self.m.clothes.is_none() {
            out.push(("patches.txt".into(), self.plan.code.clone().into_bytes().into()));
        }
        if !lines.is_empty() {
            out.push((objects::LIST.into(), (objects::FIRST.to_string() + &lines).into_bytes().into()));
        }
        if out.is_empty() {
            return Err(wrong.unwrap_or(if lost { Wrong::OnlyPc } else { Wrong::Nothing }));
        }
        out.push(("mod.ini".into(), about(self.m).into()));
        out.sort_by(|a, b| a.0.cmp(&b.0));
        Ok(Made { folder: self.m.folder.clone(), files: out, part: self.m.part || lost })
    }
}

/// Each of these parts of one and the same mod, which is gone through once for all of them. What is large lies in `room` until it has been carried over.
/// `tell`: how much of how much is done.
pub fn make_all(all: &[&Mod], room: &Path, tell: &(dyn Fn(u64, u64) + Sync)) -> Result<Vec<Made>, Wrong> {
    let t = Tree::open(&all.first().ok_or(Wrong::Nothing)?.from)?;
    let plan = plan(&t, &all[0].read);
    let works: Vec<Work> = all.iter().filter(|m| !m.within()).enumerate().map(|(n, m)| Work::new(&t, m, &plan, parts(&t, &plan, m.choice.as_ref()), room.join(n.to_string()))).collect();
    let mut uses: BTreeMap<usize, Vec<(usize, Use)>> = BTreeMap::new();
    for (n, w) in works.iter().enumerate() {
        w.wants(&t).into_iter().for_each(|(i, u)| uses.entry(i).or_default().push((n, u)));
    }
    // what else may be asked for in the end is kept aside at once, where it would have to be unpacked all over again
    let every = parts(&t, &plan, None);
    let mut lies: HashMap<[u8; 8], Vec<usize>> = HashMap::new();
    for &i in every.packages.iter().chain(&every.clothes) {
        lies.entry(number_of(placed(&t.files[i].0).map_or("", |x| x.1))).or_default().push(i);
    }
    let last = works.iter().any(|w| w.m.choice.is_none());
    let aside: BTreeSet<usize> = lies.values().flatten().filter(|i| last && t.solid() && !uses.contains_key(i)).copied().collect();
    let kept = Mutex::new((pack::Heap::new(room.join("aside")), HashMap::<usize, (u64, u64)>::new()));
    let want: Vec<usize> = uses.keys().chain(&aside).copied().collect();
    let (whole, done) = (want.iter().map(|i| t.files[*i].1.size()).sum::<u64>().max(1), AtomicU64::new(0));
    t.each(&want, &|i, b| {
        let size = b.len() as u64;
        if aside.contains(&i) {
            let mut k = lock(&kept);
            let at = k.0.end();
            k.0.add(&b)?;
            k.1.insert(i, (at, size));
            tell(done.fetch_add(size, Ordering::Relaxed) + size, whole);
            return Ok(());
        }
        let b = if uses[&i].iter().any(|u| matches!(u.1, Use::Package)) { texture::slim(placed(&t.files[i].0).map_or("", |x| x.1), b) } else { b };
        for (n, u) in &uses[&i] {
            works[*n].take(&t, i, *u, &b)?;
        }
        tell(done.fetch_add(size, Ordering::Relaxed) + size, whole);
        Ok(())
    })?;
    let again = |more: &[usize], take: tree::Take| -> Result<(), Wrong> {
        let (ours, theirs): (Vec<usize>, Vec<usize>) = more.iter().partition(|i| aside.contains(i));
        tree::hands(64, ours.len(), &|k| {
            let b = {
                let mut h = lock(&kept);
                let (at, n) = h.1.get(&ours[k]).copied().ok_or(Wrong::Damaged)?;
                h.0.read(at, n)?
            };
            take(ours[k], b)
        })?;
        t.each(&theirs, take)
    };
    // what can only be settled now that all notes have been read: the clothes, and what they need of what else lies in the mod
    let kind = |i: usize| placed(&t.files[i].0).map_or(("", String::new()), |x| (x.1, x.2.to_ascii_lowercase()));
    for w in works.iter().filter(|w| w.m.choice.is_none()) {
        let mut models: Vec<u64> = Vec::new();
        for (who, number, what, stem) in w.worn(&t) {
            // (one that the mod does not bring is the game's own; and nothing is made up where the game's table has no such clothes)
            models.push(u64::from_le_bytes(number_of(&stem)));
            let last = stem.rsplit('/').next().unwrap_or(&stem);
            *lock(&w.worn) += &objects::line("-", "DT_Costume", "DataTable", &format!("#?PC{who}/Costumes/#?{number}/{what}/Mesh"), &format!("/Game/{stem}.{last}"));
        }
        for (who, what, stem) in w.ends(&t) {
            let last = stem.rsplit('/').next().unwrap_or(stem);
            *lock(&w.worn) += &objects::line("-", "DT_BtlAlloutFinishTexture", "DataTable", &format!("#PC{who}/{what}"), &format!("/Game/{stem}.{last}"));
        }
        let mut asked: HashSet<[u8; 8]> = HashSet::new();
        loop {
            let more: Vec<usize> = models.drain(..).chain(w.spool.needs()).map(u64::to_le_bytes).filter(|id| !w.spool.has(id) && asked.insert(*id)).filter_map(|id| lies.get(&id)).flatten().copied().collect();
            if more.is_empty() {
                break;
            }
            again(&more, &|i, b| {
                let (stem, ext) = kind(i);
                match ext.as_str() {
                    "ubulk" | "uptnl" => w.kept(w.spool.bulk(stem, &ext, if ext == "ubulk" { 3 } else { 4 }, &b)),
                    _ => w.package(stem, &ext, &texture::slim(stem, b)),
                }
            })?;
        }
    }
    drop(kept);
    let _ = std::fs::remove_file(room.join("aside"));
    works.into_iter().map(|w| w.done(&t)).collect()
}

/// One of them alone.
pub fn make(m: &Mod, room: &Path) -> Result<Made, Wrong> {
    make_all(&[m], room, &|_, _| ())?.pop().ok_or(Wrong::Nothing)
}

fn about(m: &Mod) -> Vec<u8> {
    let version = if m.version.is_empty() { String::new() } else { format!("version = {}\n", m.version) };
    let of = if m.of.is_empty() { String::new() } else { format!("of = {}\n", m.of) };
    format!("name = {}\n{version}{of}", m.name).into_bytes()
}

/// A film beside the sounds of a mod is known by its name alone.
fn film(path: &str) -> Option<String> {
    let low = path.to_ascii_lowercase();
    low.find("ryo/p3r/").filter(|&i| i == 0 || low.as_bytes()[i - 1] == b'/').and_then(|_| of_name(path))
}

/// So is one in a folder that the mod's own program hands out.
fn handed(path: &str) -> Option<String> {
    path.rsplit('/').next().and_then(|n| n.get(..3)).filter(|n| n.eq_ignore_ascii_case("ms_")).and_then(|_| of_name(path))
}

/// A film's name says in which folder the game keeps it.
fn of_name(path: &str) -> Option<String> {
    let low = path.to_ascii_lowercase();
    let (own, low) = (path.rsplit('/').next()?, low.rsplit('/').next()?.strip_suffix(".usm")?);
    let second = ["ms_astrea", "ms_event_main_3", "ms_btl_cutin_pc0011", "ms_btl_cutin_pc0012"].iter().any(|s| low.starts_with(s));
    let folder = if low.starts_with("ms_btl_") {
        "Battle"
    } else if low.contains("_m_movi") || low.contains("endcredits") || low.contains("_op_movie") {
        "Anim"
    } else {
        "Event"
    };
    Some(format!("Xrd777/CriData/Stream/{}Movie/{folder}/{}", if second { "Astrea/" } else { "" }, &own[..own.len() - 4]))
}

/// Where the console's game looks for a loose file. The PC has its films twice, those in VP9 beside the others, under names of their own. The console
/// has those of the battle twice, too, in a second size: the new one stands for both.
fn console(stem: &str, ext: &str) -> Vec<String> {
    let mut s = stem.replace("/Movie_VP9/", "/Movie/");
    let film = ext.eq_ignore_ascii_case("usm");
    if film && s.to_ascii_lowercase().ends_with("_vp9") {
        s.truncate(s.len() - 4);
    }
    let mut all = vec![format!("xrd777/Content/{s}.{ext}")];
    let low = s.to_ascii_lowercase();
    if film && low.contains("/ms_btl_cutin_") && !low.ends_with("_1920x960") && !low.ends_with("_1024x512") {
        all.push(format!("xrd777/Content/{s}_{}.{ext}", if low.ends_with("_pc0006") { "1024x512" } else { "1920x960" }));
    }
    all
}

/// The names a loose file goes by on the console; the first is its own.
fn goes_as(path: &str) -> Option<Vec<String>> {
    match film(path).or_else(|| handed(path).filter(|_| placed(path).is_none())) {
        Some(stem) => Some(console(&stem, "usm")),
        None => placed(path).map(|(_, stem, ext)| console(stem, ext)),
    }
}

#[cfg(test)]
mod tests {
    use super::pack::{BLOCK, MARK, block, chunk, marked, repack, sound};
    use super::*;
    use crate::{u32_at, u64_at, z};

    /// One part, all of it in memory.
    fn make(m: &Mod) -> Result<Vec<(String, Vec<u8>)>, Wrong> {
        static N: AtomicU64 = AtomicU64::new(0);
        let room = std::env::temp_dir().join(format!("p3r-mods-{}-room-{}", std::process::id(), N.fetch_add(1, Ordering::Relaxed)));
        let made = super::make(m, &room)?;
        let files = made.files.iter().map(|(n, b)| (n.clone(), b.bytes().unwrap())).collect();
        let _ = std::fs::remove_dir_all(&room);
        Ok(files)
    }

    #[test]
    fn names_alone_say_whether_it_fits() {
        assert!(could(&["ModConfig.json", "UnrealEssentials/P3R/Content/Xrd777/UI/T_a.uasset"]));
        assert!(could(&["x\\UnrealEssentials\\P3R\\Content\\Costumes\\Mitsuru\\2B\\costume-mesh.uasset"]));
        assert!(could(&["some/name_P.pak"]) && could(&["Ryo/P3R/link_100.hca"]) && could(&["Some mod/ue-toolkit/objects/a/DT_X.obj.xml"]) && could(&["UnrealEssentials/P3R/Content/Movie/a.usm"]));
        assert!(!could(&["ModConfig.json", "P3R.VolumeBoost.dll"]) && !could(&["Voice/link_100.hca"]) && !could(&[]));
        assert!(!could(&["UnrealEssentials/P3R/Content/Costumes/Mitsuru/2B/description.yaml"]));
    }

    /// A package with so many exports that needs these.
    fn package(exports: usize, needs: &[u64], rest: usize) -> Vec<u8> {
        let mut b = vec![0u8; 64];
        let (e, bundles) = (64, 64 + 72 * exports);
        let graph = bundles + 8 + 16 * exports;
        let size = 4 + 12 * needs.len();
        for (k, v) in [64, 0, 64, 0, 64, e, bundles, graph, size, 0].iter().enumerate() {
            b[24 + 4 * k..28 + 4 * k].copy_from_slice(&(*v as u32).to_le_bytes());
        }
        b.resize(graph, 0);
        b.extend((needs.len() as u32).to_le_bytes());
        for n in needs {
            b.extend(n.to_le_bytes());
            b.extend(0u32.to_le_bytes());
        }
        b.extend((0..rest).map(|i| i as u8));
        b
    }

    fn there(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("p3r-mods-{}-{name}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    fn put(d: &Path, n: &str, b: &[u8]) {
        let p = d.join(n);
        std::fs::create_dir_all(p.parent().unwrap()).unwrap();
        std::fs::write(p, b).unwrap();
    }

    #[test]
    fn numbers_are_the_engines() {
        for (n, want) in [
            ("xrd777/UI/Title/Material/Textures/T_UI_Title_Logo_ATLUS", "8c269ff3c0b6cb6b"),
            ("Xrd777/Characters/Player/PC0001/Models/SK_PC0001_Title_00", "23a860abb1c8db51"),
            ("Xrd777/UI/Bustup/Textures/PC0001/T_BU_PC0001_PoseA_C000", "adb34478cf58d91e"),
        ] {
            assert_eq!(number_of(n).iter().map(|b| format!("{b:02x}")).collect::<String>(), want);
        }
        // every length there is a rule for
        let s: Vec<u8> = (0..200u8).collect();
        let all: HashSet<u64> = (0..200).map(|n| city64(&s[..n])).collect();
        assert_eq!(all.len(), 200);
    }

    #[test]
    fn loose_packages_become_an_archive() {
        let d = there("loose");
        put(&d, "ModConfig.json", br#"{ "ModId": "x", "ModName": "A mod: with \u043c signs!", "ModVersion": "1.2.0" }"#);
        put(&d, "UnrealEssentials/P3R/Content/Xrd777/UI/T_One.uasset", &package(1, &[], 100));
        put(&d, "UnrealEssentials/P3R/Content/Xrd777/UI/T_One.ubulk", &vec![7; 200_000]);
        put(&d, "UnrealEssentials/P3R/Content/Xrd777/Maps/Two.umap", &package(3, &[5, 6], 70_000));
        put(&d, "UnrealEssentials/P3R/Content/Xrd777/UI/Lost.ubulk", b"nobody's");
        put(&d, "Other/P3R/Content/Xrd777/UI/T_One.uasset", &package(1, &[], 5));
        put(&d, "x.dll", b"MZ");
        let m = look(&d).unwrap().remove(0);
        assert_eq!((m.things, m.part, m.version.as_str(), m.name.as_str()), (2, true, "1.2.0", "A mod with signs"));
        let f = make(&m).unwrap();
        assert_eq!(f.iter().map(|x| x.0.as_str()).collect::<Vec<_>>(), ["mod.ini", "paks/mod_P.pak", "paks/mod_P.ucas", "paks/mod_P.utoc"]);
        let (toc, cas) = (&f[3].1, &f[2].1);
        sound(&f[1].1).unwrap();
        // read back by the reader of the game's own archives
        let t = crate::paks::Toc::read(toc, &crate::paks::Lock::new(&[0; 32])).unwrap();
        assert_eq!(t.chunks.len(), 4);
        assert_eq!(t.names.len(), 3);
        let blocks = u32_at(toc, 28) as usize;
        let at = 144 + 22 * 4;
        let mut all = Vec::new();
        for i in 0..blocks {
            let b = &toc[at + 12 * i..];
            let mut d = plain_block(b, cas);
            d.resize(BLOCK, 0);
            all.extend(d);
        }
        for c in &t.chunks {
            let b = &all[c.at as usize..(c.at + c.size) as usize];
            match (c.id[11], c.size) {
                (3, 200_000) => assert!(b.iter().all(|v| *v == 7)),
                (2, n) => assert!(n as usize == package(1, &[], 100).len() || b == package(3, &[5, 6], 70_000)),
                (10, _) => {
                    assert_eq!(u32_at(b, 8), 2);
                    // whom the second package needs, found the way the engine goes
                    let ids: Vec<[u8; 8]> = (0..2).map(|i| b[32 + 8 * i..40 + 8 * i].try_into().unwrap()).collect();
                    let k = ids.iter().position(|i| *i == number_of("xrd777/maps/two")).unwrap();
                    let e = 32 + 16 + 4 + 32 * k;
                    assert_eq!((u64_at(b, e), u32_at(b, e + 8), u32_at(b, e + 12), u32_at(b, e + 24)), (package(3, &[5, 6], 70_000).len() as u64, 3, 1, 2));
                    let far = u32_at(b, e + 28) as usize;
                    assert_eq!((u64_at(b, e + 24 + far), u64_at(b, e + 32 + far)), (5, 6));
                }
                x => panic!("{x:?}"),
            }
        }
        let _ = std::fs::remove_dir_all(&d);
    }

    /// A block by its line in the table, unpacked if it is packed.
    fn plain_block(b: &[u8], cas: &[u8]) -> Vec<u8> {
        let (from, n) = (u32_at(b, 0) as usize, u32::from_le_bytes([b[5], b[6], b[7], 0]) as usize);
        let whole = u32::from_le_bytes([b[8], b[9], b[10], 0]) as usize;
        let d = if b[11] == 1 { z::unpack(&cas[from..from + n], whole).unwrap() } else { cas[from..from + n].to_vec() };
        assert_eq!(d.len(), whole);
        d
    }

    /// What an archive holds, read back block by block.
    fn all_of(toc: &[u8], cas: &[u8]) -> BTreeMap<[u8; 12], Vec<u8>> {
        let t = crate::paks::Toc::read(toc, &crate::paks::Lock::new(&[0; 32])).unwrap();
        let (entries, blocks) = (u32_at(toc, 24) as usize, u32_at(toc, 28) as usize);
        let mut all = Vec::new();
        for i in 0..blocks {
            let b = &toc[144 + 22 * entries + 12 * i..];
            all.extend(plain_block(b, cas));
            all.resize((i + 1) * BLOCK, 0);
        }
        t.chunks.iter().map(|c| (c.id, all[c.at as usize..(c.at + c.size) as usize].to_vec())).collect()
    }

    #[test]
    fn an_archive_from_elsewhere_gets_the_mark() {
        let c = Spool::new(there("elsewhere").join("x"));
        // so many packages that the list takes more than one block
        for i in 0..3000 {
            c.package(&format!("xrd777/ui/t_{i}"), "uasset", &package(1, &[i, 6], i as usize % 50)).unwrap();
        }
        c.package("xrd777/maps/two", "umap", &package(3, &[5], 150_000)).unwrap();
        c.bulk("xrd777/ui/t_1", "ubulk", 3, &vec![9; 70_000]).unwrap();
        let (toc, cas) = c.files().unwrap().unwrap();
        let mut cas = cas.bytes().unwrap();
        let ours = all_of(&toc, &cas);
        // others leave the field empty
        let (id, list) = ours.iter().find(|x| x.0[11] == 10).unwrap();
        let first = 32 + 8 * 3001 + 4;
        assert!(list.len() > BLOCK && (0..3001).all(|k| u32_at(list, first + 32 * k + 20) == MARK));
        // nothing behind the entries: no other language, no package that stands in for one
        assert!(list[first + u32_at(list, first - 4) as usize..].iter().all(|b| *b == 0));
        let at = cas.windows(64).position(|w| *w == list[..64]).unwrap();
        for k in 0..3001 {
            cas[at + first + 32 * k + 20..][..4].fill(0);
        }
        let theirs = all_of(&toc, &cas);
        assert_eq!(ours.iter().filter(|x| theirs[x.0] != *x.1).map(|x| x.0).collect::<Vec<_>>(), [id]);
        let (t, d) = repack(toc.clone(), cas.clone()).unwrap();
        assert!(all_of(&t, &d) == ours);
        // the same with blocks as Oodle leaves what cannot be made smaller
        let (blocks, at) = (u32_at(&toc, 28) as usize, 144 + 22 * u32_at(&toc, 24) as usize);
        let (mut oo, mut packed) = (toc[..at].to_vec(), Vec::new());
        oo[36] = 1;
        for i in 0..blocks {
            let b = &toc[at + 12 * i..];
            let mut e = Vec::new();
            block(&mut e, &mut packed, &[&[0xCC, 6], &plain_block(b, &cas)[..]].concat());
            e[8..11].copy_from_slice(&b[8..11]);
            e[11] = 1;
            oo.extend(e);
        }
        oo.extend(b"Oodle");
        oo.resize(oo.len() + 27, 0);
        oo.extend(&toc[at + 12 * blocks + 32..]);
        let (t, d) = repack(oo.clone(), packed.clone()).unwrap();
        assert!(u32_at(&t, 36) == 1 && t[80] & 1 == 1 && all_of(&t, &d) == ours);
        // a list that ends too soon
        let mut bad = theirs[id].clone();
        assert!(marked(&mut bad).is_some() && marked(&mut bad[..5000]).is_none() && marked(&mut bad[..9]).is_none());
        assert!(matches!(repack(oo, packed[..packed.len() / 2].to_vec()), Err(Wrong::Damaged)));
    }

    #[test]
    fn nothing_stands_in_for_itself() {
        let n = |v: &[u32]| v.iter().flat_map(|v| v.to_le_bytes()).collect::<Vec<u8>>();
        let (a, b) = ([0xA1u8; 8], [0xB2u8; 8]);
        let mut l = [vec![9; 8], n(&[2, 0, 8, 0xC164_0000, 0, 2]), [a, b].concat(), n(&[64]), vec![0; 64]].concat();
        l.extend([n(&[2, 8]), b"zh-hans\0".to_vec(), n(&[1]), [a, a].concat(), n(&[-3i32 as u32]), vec![0; 6], n(&[0])].concat());
        let at = l.len();
        l.extend([n(&[3]), [a, a, a, b, b, b].concat()].concat());
        let before = l.clone();
        assert!(marked(&mut l).is_some() && l.len() == before.len());
        assert_eq!((u32_at(&l, at), &l[at + 4..at + 20]), (1, &[a, b].concat()[..]));
        assert!(u32_at(&l, 72) == MARK && l[116..at] == before[116..at]);
        // one that ends before that has nothing to take out
        assert!(marked(&mut l[..at - 2]).is_some() && marked(&mut l[..100]).is_none());
    }

    #[test]
    fn of_several_the_usual_one() {
        let d = there("several");
        for (folder, n) in [("Blue", 1), ("UnrealEssentials", 2), ("Extra/UnrealEssentials", 3)] {
            put(&d, &format!("{folder}/P3R/Content/Xrd777/UI/T_One.uasset"), &package(n, &[], 0));
        }
        put(&d, "UnrealEssentials/P3R/Content/Costumes/Player/New/config.yaml", b"name: new");
        put(&d, "UnrealEssentials/P3R/Content/Xrd777/CriData/Stream/Movie_VP9/Anim/Film_VP9.usm", b"CRID");
        assert_eq!(console("X/Movie_VP9/Battle/MS_Btl_Cutin_PC0001_VP9", "usm"), ["xrd777/Content/X/Movie/Battle/MS_Btl_Cutin_PC0001.usm", "xrd777/Content/X/Movie/Battle/MS_Btl_Cutin_PC0001_1920x960.usm"]);
        let twice = [("a/b".to_string(), vec![7; 5000]), ("a/c".into(), vec![7; 5000])];
        let archive = crate::config::archive;
        assert!(archive(&twice).len() < 6000 && archive(&twice[..1]).len() > 5000);
        let m = look(&d).unwrap().remove(0);
        assert_eq!((m.things, m.part), (2, false));
        let f = make(&m).unwrap();
        assert_eq!(all_of(&f[3].1, &f[2].1)[&chunk(number_of("xrd777/ui/t_one"), 2)], package(2, &[], 0));
        assert_eq!(f[2].1.windows(8).filter(|w| *w == number_of("xrd777/ui/t_one")).count(), 1);
        let film: Vec<u8> = "Film.usm".into();
        assert!(f[1].1.windows(film.len()).any(|w| w == film) && f[1].1.starts_with(&[0; 8]));
        // what was made here, given to somebody and dropped again, is the same mod
        let again = there("again");
        f.iter().for_each(|(n, b)| put(&again, n, b));
        let g = make(&look(&again).unwrap()[0]).unwrap();
        assert_eq!(g.iter().map(|x| x.0.as_str()).collect::<Vec<_>>(), ["mod.ini", "paks/mod_P.pak", "paks/mod_P.ucas", "paks/mod_P.utoc"]);
        assert!(g[1].1 == f[1].1 && all_of(&g[3].1, &g[2].1) == all_of(&f[3].1, &f[2].1));
        // and beside loose files of its own it keeps a place of its own
        put(&again, "UnrealEssentials/P3R/Content/Xrd777/UI/T_Two.uasset", &package(4, &[], 0));
        let g = make(&look(&again).unwrap()[0]).unwrap();
        assert_eq!(g.iter().filter(|x| x.0.ends_with(".utoc")).map(|x| x.0.as_str()).collect::<Vec<_>>(), ["paks/mod_2_P.utoc", "paks/mod_P.utoc"]);
        let _ = (std::fs::remove_dir_all(&d), std::fs::remove_dir_all(&again));
    }

    /// A package as it is written: its names, one thing in it with a part of its own, both known to others.
    fn named(path: &str, more: &str) -> Vec<u8> {
        let last = path.rsplit('/').next().unwrap();
        let list = [path, last, "None", "Socket"];
        let (mut text, mut hashes) = (Vec::new(), 0xC164_0000u64.to_le_bytes().to_vec());
        for s in list {
            text.extend((s.len() as u16).to_be_bytes());
            text.extend(s.as_bytes());
            hashes.extend(city64(s.to_lowercase().as_bytes()).to_le_bytes());
        }
        let mut b = vec![0; 64];
        let (names, hashes_at) = (text.len(), (64 + text.len()).next_multiple_of(8));
        b.extend(text);
        b.resize(hashes_at, 0);
        b.extend(&hashes);
        let imports = b.len();
        b.extend(7u64.to_le_bytes());
        let exports = b.len();
        for (name, k, outer, p) in [(1u32, 0u32, u64::MAX, format!("{path}/{last}")), (3, 2, 0, format!("{path}/{last}/Socket_1"))] {
            b.extend([0; 16]);
            b.extend([name, k].iter().flat_map(|v| v.to_le_bytes()));
            b.extend(outer.to_le_bytes());
            b.extend([0; 24]);
            b.extend(known(&p).to_le_bytes());
            b.extend([0; 8]);
        }
        let bundles = b.len();
        b.extend([0; 40]);
        let graph = b.len();
        b.extend([0; 4]);
        for (k, v) in [64, names, hashes_at, hashes.len(), imports, exports, bundles, graph, 4].iter().enumerate() {
            b[24 + 4 * k..28 + 4 * k].copy_from_slice(&(*v as u32).to_le_bytes());
        }
        b.extend(more.as_bytes());
        b
    }

    #[test]
    fn something_else_in_the_place_of_a_material() {
        let need = |n: &str| u64::from_le_bytes(number_of(n));
        let mut b = named("/Game/Xrd777/A", "");
        let at = u32_at(&b, 24 + 28) as usize;
        b.truncate(at);
        b.extend(2u32.to_le_bytes());
        for n in ["Xrd777/Bad", "Xrd777/Other"] {
            b.extend(need(n).to_le_bytes());
            b.extend(1u32.to_le_bytes());
            b.extend([5; 8]);
        }
        b[24 + 32..24 + 36].copy_from_slice(&44u32.to_le_bytes());
        let imports = u32_at(&b, 24 + 16) as usize;
        b[imports..imports + 8].copy_from_slice(&known("/game/xrd777/bad/bad").to_le_bytes());
        let mut c = b.clone();
        package::instead(&mut c, "Xrd777/Bad", "Xrd777/Good_01");
        assert_eq!(pack::Head::read(&c).unwrap().needs, [need("Xrd777/Good_01"), need("Xrd777/Other")]);
        assert_eq!(u64_at(&c, imports), known("/Game/Xrd777/Good_01/Good_01"));
        package::instead(&mut c, "Xrd777/Good_01", "Xrd777/Bad");
        assert!(b == c);
    }

    #[test]
    fn scripts_say_what_is_heard_and_what_is_told() {
        let d = there("scripts");
        let hca = |n| sound::tests::hca(n, true);
        put(&d, "My mod/battle-themes/first.theme.pme", b"const BATTLE_THEME = battle_victory_set(a song, b)");
        put(&d, "My mod/battle-themes/options/Second_one.theme.pme", b"const BATTLE_THEME = b");
        put(&d, "My mod/battle-themes/music/a song.hca", &hca(3));
        put(&d, "My mod/battle-themes/music/b.hca", &hca(4));
        put(&d, "My mod/battle-themes/music/b.yaml", b"volume: 0.4");
        put(&d, "My mod/battle-themes/music/nobodys.hca", &hca(5));
        put(&d, "My mod/ue-atlus-script/zh-hant/astrea/BF_X.flow", b"void A() { WAIT( 1 ); }");
        put(&d, "My mod/ue-atlus-script/some/BMD_Y.msg", b"[msg FIRST [Aigis]]\nHey![e]");
        put(&d, "My mod/ue-atlus-script/BMD_Bad.msg", b"[msg]");
        put(&d, "My mod/ue-atlus-script/BF_Z.bf.flow", b"void A() { WAIT( 1 ); }");
        for (n, want) in [("MS_Event_Main_100_010_M_Movi_VP9", "Movie/Anim"), ("MS_Event_main_100_285_A_Movi", "Movie/Event"), ("MS_Btl_Cutin_PC0011", "Astrea/Movie/Battle"), ("MS_Event_Main_300_010_M_Movi", "Astrea/Movie/Anim")] {
            assert_eq!(film(&format!("Ryo/P3R/some/{n}.usm")), Some(format!("Xrd777/CriData/Stream/{want}/{n}")));
            assert_eq!((film(&format!("some/{n}.usm")), handed(&format!("some/{n}.usm"))), (None, Some(format!("Xrd777/CriData/Stream/{want}/{n}"))));
        }
        assert!(handed("some/intro.usm").is_none());
        // the same film for both kinds of the PC's game goes once: as the one this console calls it; a second size of its own is not stood for
        let e = there("films");
        let movie = "UnrealEssentials/P3R/Content/Xrd777/CriData/Stream/Movie";
        for (n, b) in [("_VP9/Battle/MS_Btl_Cutin_PC0005_VP9.usm", &b"another"[..]), ("/Battle/MS_Btl_Cutin_PC0005.usm", b"this"), ("/Battle/MS_Btl_Cutin_PC0005_1920x960.usm", b"small"), ("_VP9/Battle/MS_Btl_Cutin_PC0002_VP9.usm", b"alone")] {
            put(&e, &format!("{movie}{n}"), b);
        }
        let t = Tree::open(&e).unwrap();
        let p = parts(&t, &plan(&t, &Read::default()), None);
        let gone: Vec<String> = p.plain.iter().map(|&i| t.files[i].0.rsplit('/').next().unwrap().into()).collect();
        assert_eq!(gone, ["MS_Btl_Cutin_PC0005.usm", "MS_Btl_Cutin_PC0005_1920x960.usm", "MS_Btl_Cutin_PC0002_VP9.usm"]);
        let f = make(&look(&e).unwrap()[0]).unwrap();
        let pak = &f.iter().find(|x| x.0.ends_with(".pak")).unwrap().1;
        let has = |b: &[u8]| pak.windows(b.len()).filter(|w| *w == b).count();
        assert_eq!((has(b"another"), has(b"this"), has(b"small"), has(b"alone"), has(b"MS_Btl_Cutin_PC0002_1920x960.usm\0")), (0, 1, 1, 1, 1));
        let _ = std::fs::remove_dir_all(&e);
        let all = look(&d).unwrap();
        assert_eq!(all.iter().map(|m| (m.things, m.on, m.choice.as_ref().map(|c| c.name.as_str()))).collect::<Vec<_>>(), [(4, true, None), (1, false, Some("Second one"))]);
        let f = make(&all[0]).unwrap();
        assert_eq!(f.iter().map(|x| x.0.as_str()).collect::<Vec<_>>(), ["mod.ini", "objects.txt", "scripts.bin", "sound.bin", "sound.txt"]);
        let lines = |i: usize| text(&f[i].1).lines().skip(1).map(|l| l.split('\t').map(String::from).collect::<Vec<_>>()).collect::<Vec<_>>();
        let told = lines(1);
        assert_eq!(told.iter().map(|l| [&l[0], &l[1], &l[2], &l[3]].map(String::as_str)).collect::<Vec<_>>(), [["main", "BMD_Y", "BmdAsset", "mBuf"], ["zh-Hant,astrea", "BF_X", "BfAsset", "mBuf"]]);
        let (at, n) = told[1][4][1..].split_once(' ').map(|(a, n)| (a.parse::<usize>().unwrap(), n.parse::<usize>().unwrap())).unwrap();
        assert!(at % 16 == 0 && at + n == f[2].1.len() && flow::script("void A() { WAIT( 1 ); }").unwrap() == f[2].1[at..]);
        let heard = lines(4);
        assert_eq!(heard.iter().map(|l| (l[1].as_str(), l[7].as_str(), l[9].as_str(), l[13].as_str())).collect::<Vec<_>>(), [
            ("battle normal advantage", "2872", "0.15", "1"),
            ("battle normal ambush", "2872", "0.15", "1"),
            ("battle normal usual", "2872", "0.15", "1"),
            ("battle normal won", "3896", "0.4", "1"),
        ]);
        // the song nobody asks for stays behind; one that is asked for three times is there once
        assert!(f[3].1.len() < 2 * 4096 + 400);
        let g = make(&all[1]).unwrap();
        assert!(text(&g[2].1).lines().skip(1).all(|l| l.split('\t').nth(7) == Some("3896")) && g[2].0 == "sound.txt");
    }

    #[test]
    fn words_come_in_one_language() {
        let need = |n: &str| u64::from_le_bytes(number_of(n));
        let b = named("/Game/Xrd777/UI/T_Word", "");
        // the last two: nothing in the package says what they stand in for
        let all = ["Xrd777/UI/T_Word", "L10N/fr/Xrd777/UI/T_Word", "L10N/zh-Hant/Xrd777/UI/T_Word", "L10N/ru/Xrd777/UI/T_Other", "Xrd777/UI/T_Third"].map(need);
        let mut n = all.to_vec();
        package::one_language(&b, &mut n);
        assert_eq!(n, [all[0], all[3], all[4]]);
        // not without the thing itself
        let mut n = all[1..].to_vec();
        package::one_language(&b, &mut n);
        assert_eq!(n, all[1..]);
        package::one_language(&b[..70], &mut n);
        assert_eq!(n, all[1..]);
    }

    #[test]
    fn new_clothes_take_the_place_of_the_everyday_ones() {
        let d = there("clothes");
        let own = |n: &str| format!("/Game/Costumes/Mitsuru/Blue_Dress/{n}");
        // the model needs a picture of the mod, the picture nothing
        let mut model = named(&own("costume-mesh"), "");
        let at = u32_at(&model, 24 + 28) as usize;
        model.truncate(at);
        model.extend(2u32.to_le_bytes());
        for n in ["Costumes/Mitsuru/Blue_Dress/T_Blue", "Costumes/Shared/T_Both"] {
            model.extend(number_of(n));
            model.extend(0u32.to_le_bytes());
        }
        model[24 + 32..24 + 36].copy_from_slice(&28u32.to_le_bytes());
        model.extend(vec![3; 200_000]);
        let put = |n: &str, b: &[u8]| put(&d, &format!("UnrealEssentials/P3R/Content/{n}"), b);
        put("Costumes/Mitsuru/Blue_Dress/costume-mesh.uasset", &model);
        put("Costumes/Mitsuru/Blue_Dress/T_Blue.uasset", &package(1, &[], 9));
        put("Costumes/Mitsuru/Blue_Dress/T_Other.uasset", &package(1, &[], 9));
        put("Costumes/Shared/T_Both.uasset", &package(1, &[], 9));
        put("Costumes/Shared/T_Nobodys.uasset", &package(1, &[], 9));
        put("Costumes/Mitsuru/Blue_Dress/config.yaml", b"name: x");
        put("Costumes/Mitsuru/Blue_Dress/Ryo/P3R/Voice.acb/1.hca", &sound::tests::hca(2, false));
        put("Costumes/Ken/Borrowed/config.yaml", b"name: Borrowed\ncostume:\n  mesh_path: /Game/Xrd777/Characters/Player/PC0003/Models/SK_X.uasset\n");
        put("Costumes/Yukari/Red/hair-mesh.uasset", &named("/Game/Costumes/Yukari/Red/hair-mesh", ""));
        put("Costumes/Yukari/Words only/config.yaml", b"name: y");
        let all = look(&d).unwrap();
        assert_eq!(all.iter().map(|m| (m.name.as_str(), m.clothes.clone().unwrap().0, m.part)).collect::<Vec<_>>(), [("Red, Yukari", 2, false), ("y, Yukari", 2, false), ("x, Mitsuru", 5, false), ("Borrowed, Ken", 8, false)]);
        assert!(matches!(make(&all[1]), Err(Wrong::Nothing)));
        let f = make(&all[2]).unwrap();
        assert_eq!(f.iter().map(|x| x.0.as_str()).collect::<Vec<_>>(), ["mod.ini", "objects.txt", "paks/mod_P.pak", "paks/mod_P.ucas", "paks/mod_P.utoc", "sound.bin", "sound.txt"]);
        assert!(text(&f[6].1).lines().nth(1).unwrap().starts_with("voice\t1\t0\t"));
        let t = crate::paks::Toc::read(&f[4].1, &crate::paks::Lock::new(&[0; 32])).unwrap();
        // the model, the two pictures in its folder and the one it needs from elsewhere, the list
        assert_eq!(t.chunks.len(), 5);
        assert!(["Mitsuru/Blue_Dress/costume-mesh", "Mitsuru/Blue_Dress/T_Blue", "Shared/T_Both"].iter().all(|c| t.index.contains_key(&chunk(number_of(&format!("Costumes/{c}")), 2))));
        let lines = String::from_utf8(f[1].1.clone()).unwrap();
        let want: String = [1, 2, 5, 6, 51, 52].iter().map(|n| format!("-\tDT_Costume\tDataTable\t#?PC5/Costumes/#?{n}/Costume/Mesh\t/Game/Costumes/Mitsuru/Blue_Dress/costume-mesh.costume-mesh\n")).collect();
        assert_eq!(lines, format!("objects 1\n{want}"));
        assert_eq!(make(&all[0]).unwrap()[1].1.iter().filter(|b| **b == b'\n').count(), 7);
        // the game's own model on somebody else
        let f = make(&all[3]).unwrap();
        assert_eq!((f.len(), text(&f[1].1).lines().filter(|l| l.contains("#?PC8/Costumes/#?") && l.ends_with("/Costume/Mesh\t/Game/Xrd777/Characters/Player/PC0003/Models/SK_X.SK_X")).count()), (2, 6));
        // clothes the game has by that name are the ones that change, and only those; what is to be worn may lie anywhere in the mod
        let d = there("uniform");
        let put = |n: &str, b: &[u8]| super::tests::put(&d, &format!("UnrealEssentials/P3R/Content/{n}"), b);
        put("Costumes/Player/SEES Uniform/config.yaml", b"name: \"SEES Uniform\"\n\nbase:\n  mesh_path: /Game/Xrd777/Her/Bones.uasset\ncostume:\n  mesh_path: /Game/Xrd777/Her/Dress.uasset\nbattle_physics: true\n");
        put("Xrd777/Her/Dress.uasset", &package(1, &[], 9));
        put("Xrd777/Her/Bones.uasset", &package(1, &[], 5));
        let all = look(&d).unwrap();
        assert_eq!((all.len(), all[0].part), (1, false));
        let f = make(&all[0]).unwrap();
        assert_eq!(String::from_utf8_lossy(&f[1].1), "objects 1\n-\tDT_Costume\tDataTable\t#?PC1/Costumes/#?52/Base/Mesh\t/Game/Xrd777/Her/Bones.Bones\n-\tDT_Costume\tDataTable\t#?PC1/Costumes/#?52/Costume/Mesh\t/Game/Xrd777/Her/Dress.Dress\n");
        let _ = std::fs::remove_dir_all(&d);
        let _ = std::fs::remove_dir_all(&d);
    }

    #[test]
    fn a_set_of_pictures_alone_and_the_second_storys_aigis() {
        let d = there("pictures");
        let put = |n: &str, b: &[u8]| put(&d, &format!("UnrealEssentials/P3R/Content/Costumes/{n}"), b);
        put("Ken/P3D/allout-normal.uasset", &package(1, &[], 9));
        put("Ken/P3D/allout-normal-mask.uasset", &package(1, &[], 9));
        put("AigisReal/True/costume-mesh.uasset", &named("/Game/Costumes/AigisReal/True/costume-mesh", ""));
        let all = look(&d).unwrap();
        assert_eq!(all.iter().map(|m| (m.name.as_str(), m.clothes.clone().unwrap().0, m.part)).collect::<Vec<_>>(), [("P3D, Ken", 8, false), ("True, Episode Aigis", 12, false)]);
        let lines = |k: usize| String::from_utf8(make(&all[k]).unwrap().into_iter().find(|f| f.0 == "objects.txt").unwrap().1).unwrap();
        assert!(lines(0).lines().skip(1).all(|l| l.contains("DT_BtlAlloutFinishTexture") && l.contains("#PC8/")) && lines(0).lines().count() == 3, "{}", lines(0));
        assert_eq!(lines(1).lines().filter(|l| l.contains("#?PC12/Costumes/#?5")).count(), 3);
        let _ = std::fs::remove_dir_all(&d);
    }

    #[test]
    fn a_mod_that_is_nothing_but_a_change_of_the_program() {
        let d = there("program");
        put(&d, "inabapatches/patch.expatch", b"[patch]");
        put(&d, "ModConfig.json", br#"{"ModId": "P3R.AlwaysCutin", "ModName": "Always Cutin", "ModVersion": "1.0.2"}"#);
        let all = look(&d).unwrap();
        assert_eq!((all.len(), all[0].part, all[0].name.as_str()), (1, false, "Always Cutin"));
        let f = make(&all[0]).unwrap();
        assert_eq!(f.iter().map(|x| x.0.as_str()).collect::<Vec<_>>(), ["mod.ini", "patches.txt"]);
        assert!(text(&f[1].1).starts_with("patch = main+0x"));
        // what the port does itself, and the music that goes with it, brought in an older way
        put(&d, "ModConfig.json", br#"{"ModId": "P3R.PlayLevelUpBGM", "ModName": "Level UP BGM"}"#);
        put(&d, "BGME/P3R/1101.hca", &sound::tests::hca(2, false));
        let f = make(&look(&d).unwrap()[0]).unwrap();
        assert_eq!(f.iter().map(|x| x.0.as_str()).collect::<Vec<_>>(), ["mod.ini", "patches.txt", "sound.bin", "sound.txt"]);
        assert!(text(&f[1].1) == "own = level 1101\n" && text(&f[3].1).lines().nth(1).unwrap().starts_with("bgm\tlink_1101\t0\t"));
        // (a script of the mod speaks of it by its number: then it is not the game's)
        put(&d, "music.pme", b"// nothing");
        assert!(!make(&look(&d).unwrap()[0]).unwrap().iter().any(|x| x.0 == "sound.txt"));
        std::fs::remove_dir_all(d.join("BGME")).unwrap();
        std::fs::remove_file(d.join("music.pme")).unwrap();
        // nobody has said anything of this one
        put(&d, "ModConfig.json", br#"{"ModId": "P3R.Another", "ModName": "Another"}"#);
        assert_eq!(look(&d), Err(Wrong::OnlyPc));
        let _ = std::fs::remove_dir_all(&d);
    }

    #[test]
    fn a_zip_packed_with_lzma_is_read() {
        let d = there("lzma");
        let hex = "504b03043f0002000e00ca53215e7017c0c0180000005a00000010000000612f4d6f64436f6e6669672e6a736f6e090405005d0000800000379b88e4f62f0bf6fffffde09000504b03043f0002000e00ca53215e60f0eb081d000000200300002b000000612f556e7265616c457373656e7469616c732f5033522f436f6e74656e742f5872643737372f412e747874090405005d00008000003a1dca1d19b8e95d39ebd5d33fffffee9a0000504b01023f003f0002000e00ca53215e7017c0c0180000005a000000100000000000000000000000800100000000612f4d6f64436f6e6669672e6a736f6e504b01023f003f0002000e00ca53215e60f0eb081d000000200300002b0000000000000000000000800146000000612f556e7265616c457373656e7469616c732f5033522f436f6e74656e742f5872643737372f412e747874504b0506000000000200020097000000ac0000000000";
        put(&d, "a.zip", &(0..hex.len()).step_by(2).map(|i| u8::from_str_radix(&hex[i..i + 2], 16).unwrap()).collect::<Vec<u8>>());
        let t = Tree::open(&d.join("a.zip")).unwrap();
        let all: Vec<(&str, Vec<u8>)> = t.files.iter().enumerate().map(|(i, f)| (f.0.as_str(), t.read(i).unwrap())).collect();
        assert_eq!(all, [("a/ModConfig.json", b"one".repeat(30)), ("a/UnrealEssentials/P3R/Content/Xrd777/A.txt", b"two ".repeat(200))]);
        let _ = std::fs::remove_dir_all(&d);
    }

    #[test]
    fn a_7z_is_read() {
        let d = there("seven");
        let hex = "377abcaf271c0004d50b7ac5c5000000000000002200000000000000a7266533e00019000d5d00379b88d4aae9650adfd94fb800000000813307ae0fcf4b6f8c07c8437f41b1fafdf13e4c0523900ed102c8999d2047570a5fc186d4783086b9b64dd3b5c799199ffce992f3fb592e0facb75b119931668cd9ef05f07e95c685021e2ad036c64c7221b95d69241017594f4ac464bbefa843076a4f8605509571015c06afc4666f4a38b98d1acaedcdb46bb37dcaea3529df3ad1dfd93266990e6529ae024045994e03d71b17d9ad44022895f03be06e6305ef9a0c0c6b620f1fe39bb66200170615010980b000070b01000123030101055d001000000c81c60a01ecf155950000";
        put(&d, "a.7z", &(0..hex.len()).step_by(2).map(|i| u8::from_str_radix(&hex[i..i + 2], 16).unwrap()).collect::<Vec<u8>>());
        let t = Tree::open(&d.join("a.7z")).unwrap();
        let all: Vec<(&str, Vec<u8>)> = t.files.iter().enumerate().map(|(i, f)| (f.0.as_str(), t.read(i).unwrap())).collect();
        assert_eq!(all, [("ModConfig.json", b"one".to_vec()), ("UnrealEssentials/P3R/Content/Xrd777/A.txt", b"two two two two two two".to_vec())]);
        // the names alone, out of its two ends, as if much more lay between them
        let b = std::fs::read(d.join("a.7z")).unwrap();
        let names = names_far("A.7Z", &b[..32], &b[32..], b.len() as u64).unwrap();
        assert_eq!(names, ["ModConfig.json", "UnrealEssentials/P3R/Content/Xrd777/A.txt"]);
        let hex = "377abcaf271c00049239387607000000000000006a000000000000001519a7360100026f6e65000104060001090700070b010001212101000c0300080a01f1866c7a000005020e01801909000000000000000000112d00470065006e006500720061006c000000470065006e006500720061006c002f0041002e00750073006d000000150a010010000000200000000000";
        let b: Vec<u8> = (0..hex.len()).step_by(2).map(|i| u8::from_str_radix(&hex[i..i + 2], 16).unwrap()).collect();
        let far = 5u64 << 30;
        let mut moved = b[..32].to_vec();
        let list = u64_at(&b, 12) + far;
        moved[12..20].copy_from_slice(&list.to_le_bytes());
        let crc = !moved[12..32].iter().fold(!0u32, |c, x| (0..8).fold(c ^ u32::from(*x), |c, _| if c & 1 == 1 { c >> 1 ^ 0xEDB8_8320 } else { c >> 1 }));
        moved[8..12].copy_from_slice(&crc.to_le_bytes());
        assert_eq!(names_far("a.7z", &moved, &b[32..], b.len() as u64 + far).unwrap(), ["General/A.usm"]);
        assert!(names_far("a.7z", &b[..32], &b[40..], b.len() as u64).is_none() && names_far("a.7z", &b[..32], &[0; 90], 1 << 40).is_none() && names_far("a.7z", &[], &[], 0).is_none());
        // and a .zip, which has its list at the end
        let two = |v: u16| v.to_le_bytes().to_vec();
        let four = |v: u32| v.to_le_bytes().to_vec();
        let (name, held) = ("A/P3R/Content/B.uasset", b"some bytes");
        let own = [b"PK\x03\x04".to_vec(), two(20), two(0), two(0), four(0), four(0), four(10), four(10), two(22), two(0), name.into(), held.to_vec()].concat();
        let list = [b"PK\x01\x02".to_vec(), two(20), two(20), two(0), two(0), four(0), four(0), four(10), four(10), two(22), two(0), two(0), two(0), two(0), four(0), four(0), name.into()].concat();
        let end = [b"PK\x05\x06".to_vec(), four(0), two(1), two(1), four(list.len() as u32), four(own.len() as u32), two(0)].concat();
        let b = [&own[..], &list, &end].concat();
        put(&d, "a.zip", &b);
        let t = Tree::open(&d.join("a.zip")).unwrap();
        assert_eq!((t.files[0].0.as_str(), t.read(0).unwrap()), (name, held.to_vec()));
        assert_eq!(names_far("a.zip", &b[..32], &b[own.len()..], b.len() as u64).unwrap(), [name]);
        assert!(names_far("a.zip", &b[..32], &b[own.len() + 1..], b.len() as u64).is_none());
        put(&d, "b.7z", b"7z but not really");
        assert!(matches!(Tree::open(&d.join("b.7z")), Err(Wrong::Damaged)));
        let _ = std::fs::remove_dir_all(&d);
    }

    #[test]
    fn what_is_no_mod_is_told_so() {
        let d = there("wrong");
        put(&d, "a/readme.txt", b"hello");
        assert_eq!(look(&d), Err(Wrong::Nothing));
        put(&d, "a/mod.rar", b"Rar!");
        assert_eq!(look(&d), Err(Wrong::Archive));
        put(&d, "a/code.dll", b"MZ");
        assert_eq!(look(&d), Err(Wrong::OnlyPc));
        put(&d, "P3R/Content/Xrd777/X.uasset", &[0xC1, 0x83, 0x2A, 0x9E].iter().copied().chain([0; 100]).collect::<Vec<u8>>());
        assert_eq!(make(&look(&d).unwrap()[0]), Err(Wrong::OtherEngine));
        let _ = std::fs::remove_dir_all(&d);
        assert_eq!(plain("  ..\\Big: mod_v2!!  ", 48), "Big mod v2");
    }
}
