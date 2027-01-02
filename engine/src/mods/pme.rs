//! What a mod says about its music: the PC's small scripts (*.pme) of battle themes and of songs that stand for others.
//! They come out of a download, so nothing in them is taken for granted.
//!
//! Out come lines for the port's list of sounds, all for the cue sheet "bgm":
//!   "link_07"                  the game's own cue 7, wherever it is asked for
//!   "battle <whose> <when>"    the song of a battle; only the port knows these
//! whose: normal (a battle without a song of its own), own (one that has), s31 (whose own song is 31), e701 (this very battle)
//! when:  usual, advantage (the player's), ambush, won

use std::collections::HashMap;

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Song {
    /// One of the names given.
    File(usize),
    /// Another cue of the game.
    Game(u32),
    Silence,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Line {
    pub cue: String,
    pub song: Song,
    /// Songs of one number belong together: what is played after a battle is of the theme that was played in it. 0: of none.
    pub theme: u16,
}

#[derive(Debug, Default, PartialEq, Eq)]
pub struct Read {
    pub lines: Vec<Line>,
    /// What could not be understood, each in a few words.
    pub left: Vec<String>,
}

const TEXT_MOST: usize = 1 << 20;
const DEEP: usize = 24;
const LINES_MOST: usize = 8192;
const THEME: &str = "BATTLE_THEME";
/// A name used again costs what it stands for: a script must not grow without end out of a few lines.
const PARTS_MOST: usize = 1 << 19;
const WHEN: [&str; 3] = ["usual", "advantage", "ambush"];

/// texts: the scripts of a mod, in the order of their names; what one of them gives a name to the others may use.
/// songs: what the mod's songs are called, without their endings.
pub fn read(texts: &[&str], songs: &[&str]) -> Read {
    let mut out = Read::default();
    let mut cuts = Vec::new();
    for text in texts {
        if text.len() > TEXT_MOST || cuts.len() == 1000 {
            out.left.push("the script is too long".into());
            continue;
        }
        match cut(text, songs) {
            Ok(t) => cuts.push(t),
            Err(why) => out.left.push(why),
        }
    }
    let mut shared = HashMap::new();
    let mut parts = 0;
    for _ in 0..if cuts.len() > 1 { 3 } else { 0 } {
        for t in &cuts {
            let mut p = Reader { tokens: t, at: 0, songs, names: HashMap::new(), shared: &shared, parts };
            let (mut nowhere, mut theme) = (Read::default(), 1);
            p.all(&mut nowhere, &mut theme);
            parts = p.parts;
            let mut names = p.names;
            names.remove(THEME);
            shared.extend(names);
        }
    }
    let mut theme = 1;
    for t in &cuts {
        let mut p = Reader { tokens: t, at: 0, songs, names: HashMap::new(), shared: &shared, parts };
        p.all(&mut out, &mut theme);
        if let Some(v) = p.names.get(THEME).cloned() {
            match p.music(v) {
                Ok(m) => themes(&m, "normal", &mut theme, &mut out.lines),
                Err(why) => out.left.push(why),
            }
        }
        parts = p.parts;
    }
    out.lines.sort_by(|a, b| a.cue.cmp(&b.cue)); /* the lines of one cue together, in their order */
    out.lines.truncate(LINES_MOST);
    out
}

#[derive(Clone, Debug, PartialEq)]
enum Token<'a> {
    Sign(char),
    Number(u32),
    Text(&'a str),
    Word(&'a str),
    Song(usize),
}

fn of_word(c: char) -> bool {
    c.is_alphanumeric() || c == '_'
}

/// A song's name is found before anything else: it may hold whatever a file's name may.
fn cut<'a>(text: &'a str, songs: &[&str]) -> Result<Vec<Token<'a>>, String> {
    let mut by_first: HashMap<char, Vec<usize>> = HashMap::new();
    for (i, s) in songs.iter().enumerate() {
        if let Some(c) = s.chars().next() {
            by_first.entry(c).or_default().push(i);
        }
    }
    for v in by_first.values_mut() {
        v.sort_by_key(|&i| std::cmp::Reverse(songs[i].len()));
    }
    let mut out = Vec::new();
    let mut rest = text;
    let mut before = ' ';
    while let Some(c) = rest.chars().next() {
        let mut n = c.len_utf8();
        if c.is_whitespace() || c == '\u{FEFF}' {
        } else if rest.starts_with("//") {
            n = rest.find('\n').unwrap_or(rest.len());
        } else if rest.starts_with("/*") {
            n = rest.find("*/").map_or(rest.len(), |e| e + 2);
        } else if c == '"' {
            let e = rest[1..].find('"').ok_or("a text without its end")?;
            out.push(Token::Text(&rest[1..1 + e]));
            n = e + 2;
        } else if let Some(&i) = by_first.get(&c).into_iter().flatten().find(|&&i| {
            let s = songs[i];
            rest.starts_with(s) && !(of_word(before) && of_word(c)) && !(s.ends_with(of_word) && rest[s.len()..].starts_with(of_word))
        }) {
            n = songs[i].len();
            out.push(match songs[i].parse() {
                Ok(v) if songs[i].bytes().all(|b| b.is_ascii_digit()) => Token::Number(v),
                _ => Token::Song(i),
            });
        } else if of_word(c) {
            n = rest.find(|k: char| !of_word(k)).unwrap_or(rest.len());
            let w = &rest[..n];
            if c.is_ascii_digit() && w.bytes().all(|b| b.is_ascii_digit()) {
                out.push(Token::Number(w.parse().map_err(|_| format!("the number {w}"))?));
            } else {
                /* a song that is not there: its name to the end */
                n = rest.find(|k: char| !of_word(k) && !matches!(k, '-' | '.' | '\'')).unwrap_or(rest.len());
                out.push(Token::Word(&rest[..n]));
            }
        } else {
            out.push(Token::Sign(c));
        }
        before = rest[..n].chars().next_back().unwrap_or(' ');
        rest = &rest[n..];
    }
    Ok(out)
}

#[derive(Clone, Debug)]
enum Value {
    Number(u32),
    Text(String),
    List(Vec<Value>),
    Music(Music),
}

#[derive(Clone, Debug)]
enum Music {
    /// One of them by chance.
    Songs(Vec<Song>),
    /// One of them by chance, each a theme of its own.
    Any(Vec<Music>),
    /// Usual, the player's advantage, ambush.
    Battle([Option<Box<Music>>; 3]),
    /// The battle's, and what comes after it.
    Set(Box<Music>, Box<Music>),
}

fn parts(v: &Value) -> usize {
    fn of(m: &Music) -> usize {
        1 + match m {
            Music::Songs(s) => s.len(),
            Music::Any(l) => l.iter().map(of).sum(),
            Music::Battle(b) => b.iter().flatten().map(|m| of(m)).sum(),
            Music::Set(a, b) => of(a) + of(b),
        }
    }
    match v {
        Value::Number(_) | Value::Text(_) => 1,
        Value::List(l) => 1 + l.iter().map(parts).sum::<usize>(),
        Value::Music(m) => of(m),
    }
}

struct Reader<'a> {
    tokens: &'a [Token<'a>],
    at: usize,
    songs: &'a [&'a str],
    names: HashMap<String, Value>,
    /// Of the other scripts.
    shared: &'a HashMap<String, Value>,
    parts: usize,
}

impl<'a> Reader<'a> {
    fn next(&mut self) -> Option<&'a Token<'a>> {
        let t = self.tokens.get(self.at);
        self.at += 1;
        t
    }

    fn sign(&mut self, c: char) -> bool {
        let yes = self.tokens.get(self.at) == Some(&Token::Sign(c));
        self.at += yes as usize;
        yes
    }

    fn must(&mut self, c: char) -> Result<(), String> {
        if self.sign(c) { Ok(()) } else { Err(format!("'{c}' is missing before {}", self.here())) }
    }

    fn here(&self) -> String {
        match self.tokens.get(self.at) {
            None => "the end".into(),
            Some(Token::Sign(c)) => format!("'{c}'"),
            Some(Token::Number(n)) => n.to_string(),
            Some(Token::Text(s) | Token::Word(s)) => s.chars().take(40).collect(),
            Some(Token::Song(i)) => self.songs[*i].chars().take(40).collect(),
        }
    }

    fn all(&mut self, out: &mut Read, theme: &mut u16) {
        while self.at < self.tokens.len() {
            let from = self.at;
            if let Err(why) = self.statement(&mut out.lines, theme) {
                out.left.push(why);
                self.at = self.at.max(from + 1);
                while self.at < self.tokens.len() && !self.begins() {
                    self.at += 1;
                }
            }
        }
    }

    /// Whether something new begins here.
    fn begins(&self) -> bool {
        match self.tokens.get(self.at) {
            Some(Token::Word("const")) => true,
            Some(Token::Word(_)) => self.tokens.get(self.at + 1) == Some(&Token::Sign('[')),
            _ => false,
        }
    }

    fn statement(&mut self, out: &mut Vec<Line>, theme: &mut u16) -> Result<(), String> {
        let Some(Token::Word(w)) = self.next() else {
            self.at -= 1;
            return Err(format!("nothing begins with {}", self.here()));
        };
        if *w == "const" {
            let Some(Token::Word(name)) = self.next() else {
                return Err("a constant without a name".into());
            };
            self.must('=')?;
            let v = self.value(0)?;
            self.names.insert(name.to_string(), v);
            return Ok(());
        }
        self.must('[')?;
        let whose = self.value(0)?;
        self.must(']')?;
        self.must(':')?;
        let mut said: Vec<(&str, Value)> = Vec::new();
        loop {
            match self.next() {
                Some(Token::Word("end")) => break,
                Some(Token::Word(name)) => {
                    self.must('=')?;
                    said.push((*name, self.value(0)?));
                }
                _ => {
                    self.at -= 1;
                    return Err(format!("{w}: {} where a line should be", self.here()));
                }
            }
        }
        match *w {
            "global_bgm" => {
                let no = match &whose {
                    Value::Number(n) => *n,
                    Value::Text(s) => cue_of(s).ok_or_else(|| format!("no song of the game is known as {}", short(s)))?,
                    _ => return Err("global_bgm: of what?".into()),
                };
                let cue = format!("link_{no:02}");
                for (name, v) in said {
                    if name != "music" {
                        return Err(format!("global_bgm: {}", short(name)));
                    }
                    let m = self.music(v)?;
                    let mut all = Vec::new();
                    gather(&m, 0, &mut all);
                    out.retain(|l| l.cue != cue);
                    out.extend(all.into_iter().map(|song| Line { cue: cue.clone(), song, theme: 0 }));
                }
                Ok(())
            }
            "encounter" => {
                let whose: Vec<String> = match &whose {
                    Value::Number(n) => vec![format!("e{n}")],
                    Value::Text(s) => battles_of(s).ok_or_else(|| format!("no battles are known as {}", short(s)))?,
                    _ => return Err("encounter: of what?".into()),
                };
                let mut parts: [Option<Box<Music>>; 6] = Default::default();
                let (mut whole, mut after) = (None, None);
                for (name, v) in said {
                    if name == "music" && matches!(&v, Value::Text(s) if s == "default") {
                        whole = None;
                        continue;
                    }
                    let m = self.music(v)?;
                    match name {
                        "music" => whole = Some(m),
                        "victory_music" => after = Some(m),
                        _ => {
                            let k = ["normal_bgm", "advantage_bgm", "disadvantage_bgm", "victory_normal_bgm", "victory_advantage_bgm", "victory_disadvantage_bgm"];
                            let i = k.iter().position(|x| *x == name).ok_or_else(|| format!("encounter: {}", short(name)))?;
                            parts[i] = Some(Box::new(m));
                        }
                    }
                }
                let [a, b, c, d, e, f] = parts;
                if a.is_some() || b.is_some() || c.is_some() {
                    whole = Some(Music::Battle([a, b, c]));
                }
                if d.is_some() || e.is_some() || f.is_some() {
                    after = Some(Music::Battle([d, e, f]));
                }
                for who in whose {
                    let mine = format!("battle {who} ");
                    out.retain(|l| !l.cue.starts_with(&mine));
                    let from = out.len();
                    if let Some(m) = &whole {
                        themes(m, &who, theme, out);
                    }
                    if let Some(m) = &after {
                        /* a set has its own; every other theme gets this one */
                        let mut numbers: Vec<u16> = out[from..].iter().map(|l| l.theme).collect();
                        numbers.dedup();
                        let has: Vec<u16> = out[from..].iter().filter(|l| l.cue.ends_with(" won")).map(|l| l.theme).collect();
                        if numbers.is_empty() {
                            numbers.push(0);
                        }
                        let mut all = Vec::new();
                        gather(m, 0, &mut all);
                        for n in numbers.into_iter().filter(|n| !has.contains(n)) {
                            out.extend(all.iter().map(|song| Line { cue: format!("{mine}won"), song: song.clone(), theme: n }));
                        }
                    }
                    if out.len() > LINES_MOST {
                        return Err("the script has too many songs".into());
                    }
                }
                Ok(())
            }
            _ => Err(format!("{}: the game has no such thing", short(w))),
        }
    }

    fn value(&mut self, deep: usize) -> Result<Value, String> {
        if deep > DEEP {
            return Err("too many brackets".into());
        }
        match self.next() {
            Some(Token::Number(n)) => Ok(Value::Number(*n)),
            Some(Token::Text(s)) => Ok(Value::Text(s.to_string())),
            Some(Token::Song(i)) => Ok(Value::Music(Music::Songs(vec![Song::File(*i)]))),
            Some(Token::Sign('[')) => Ok(Value::List(self.list(']', deep)?)),
            Some(Token::Word(w)) if self.sign('(') => {
                let of = self.list(')', deep)?;
                self.call(w, of)
            }
            Some(Token::Word(w)) => {
                let v = self.names.get(*w).or_else(|| self.shared.get(*w)).ok_or_else(|| format!("{} is neither a song of this mod nor a name", short(w)))?;
                self.parts += parts(v);
                if self.parts > PARTS_MOST { Err("the script has too many songs".into()) } else { Ok(v.clone()) }
            }
            _ => {
                self.at -= 1;
                Err(format!("{} where a song should be", self.here()))
            }
        }
    }

    /// Up to its closing bracket. A song that is not there is left out of a list, the others stay.
    fn list(&mut self, end: char, deep: usize) -> Result<Vec<Value>, String> {
        let mut out = Vec::new();
        let mut missing = None;
        while !self.sign(end) {
            let one = self.at;
            match self.value(deep + 1) {
                Ok(v) => out.push(v),
                Err(why) if end == ']' && self.at == one + 1 && matches!(self.tokens.get(one), Some(Token::Word(_))) => missing = Some(why),
                Err(why) => return Err(why),
            }
            if !self.sign(',') {
                self.must(end)?;
                break;
            }
        }
        match missing {
            Some(why) if out.is_empty() => Err(why),
            _ => Ok(out),
        }
    }

    fn song(&self, n: u32) -> Song {
        if n == 0 {
            return Song::Silence;
        }
        let name = n.to_string();
        self.songs.iter().position(|s| *s == name).map_or(Song::Game(n), Song::File)
    }

    fn music(&self, v: Value) -> Result<Music, String> {
        match v {
            Value::Number(n) => Ok(Music::Songs(vec![self.song(n)])),
            Value::Music(m) => Ok(m),
            Value::Text(_) | Value::List(_) => Err("no music where music should be".into()),
        }
    }

    fn call(&self, name: &str, of: Vec<Value>) -> Result<Value, String> {
        let n = of.len();
        let mut of = of.into_iter();
        let mut one = || of.next();
        let wrong = || format!("{}: not with {n} things in its brackets", short(name));
        Ok(Value::Music(match (name, n) {
            ("song", 1) => match one() {
                Some(Value::Text(s)) => Music::Songs(vec![self.song(cue_of(&s).ok_or_else(|| format!("no song of the game is known as {}", short(&s)))?)]),
                Some(v) => self.music(v)?,
                None => return Err(wrong()),
            },
            ("sound", 2..=4) => self.music(one().ok_or_else(wrong)?)?,
            ("random_song", 1) => {
                let Some(Value::List(l)) = one() else { return Err(wrong()) };
                let mut all = Vec::new();
                for v in l {
                    gather(&self.music(v)?, 0, &mut all);
                }
                if all.is_empty() {
                    return Err("random_song: no songs".into());
                }
                Music::Songs(all)
            }
            ("random_song", 2) => match (one(), one()) {
                (Some(Value::Number(a)), Some(Value::Number(b))) if a <= b && b - a < 1000 => Music::Songs((a..=b).map(|n| self.song(n)).collect()),
                _ => return Err(wrong()),
            },
            ("random_music", 1) => {
                let Some(Value::List(l)) = one() else { return Err(wrong()) };
                let all = l.into_iter().map(|v| self.music(v)).collect::<Result<Vec<_>, _>>()?;
                if all.is_empty() {
                    return Err("random_music: no music".into());
                }
                Music::Any(all)
            }
            ("battle_bgm", 2 | 3) => {
                let mut part = || one().map(|v| self.music(v).map(Box::new)).transpose();
                Music::Battle([part()?, part()?, part()?])
            }
            ("battle_victory_set", 2) => match (one(), one()) {
                (Some(a), Some(b)) => Music::Set(Box::new(self.music(a)?), Box::new(self.music(b)?)),
                _ => return Err(wrong()),
            },
            _ => return Err(wrong()),
        }))
    }
}

/// Every song a music may come to in a battle of this kind (0 usual, 1 the player's advantage, 2 ambush).
fn gather(m: &Music, when: usize, out: &mut Vec<Song>) {
    match m {
        Music::Songs(s) => out.extend_from_slice(&s[..s.len().min(LINES_MOST.saturating_sub(out.len()))]),
        Music::Any(l) => l.iter().for_each(|m| gather(m, when, out)),
        Music::Battle(b) => {
            /* an ambush without a song of its own is a usual battle */
            if let Some(m) = b[when].as_ref().or(if when == 2 { b[0].as_ref() } else { None }) {
                gather(m, when, out)
            }
        }
        Music::Set(b, _) => gather(b, when, out),
    }
}

/// A battle's music as lines, each theme in it with a number of its own.
fn themes(m: &Music, whose: &str, theme: &mut u16, out: &mut Vec<Line>) {
    let one = [m];
    let all: Vec<&Music> = if let Music::Any(l) = m { l.iter().collect() } else { one.to_vec() };
    let mut of: [Vec<Line>; 4] = Default::default();
    for m in all {
        let mut put = |i: usize, m: &Music, when: usize| {
            let mut s = Vec::new();
            if of.iter().map(Vec::len).sum::<usize>() < LINES_MOST {
                gather(m, when, &mut s);
            }
            let cue = format!("battle {whose} {}", WHEN.get(i).unwrap_or(&"won"));
            of[i].extend(s.into_iter().map(|song| Line { cue: cue.clone(), song, theme: *theme }));
        };
        (0..3).for_each(|i| put(i, m, i));
        if let Music::Set(_, after) = m {
            put(3, after, 0);
        }
        *theme = theme.saturating_add(1);
    }
    out.extend(of.into_iter().flatten()); /* the lines of one cue together */
}

/// The names the PC's scripts have for battles, as the game's own table of battles has them.
fn battles_of(name: &str) -> Option<Vec<String>> {
    let k: &[&str] = match name.to_lowercase().as_str() {
        "normal battles" => &["normal"],
        "special battles" => &["own"],
        "minibosses" => &["s31"],
        "full moon bosses" => &["s27", "s129", "e719"],
        "strega" => &["e715", "e716", "e717", "e718", "e719"],
        "nyx avatar" => &["e709"],
        "nyx" => &["e710"],
        "takaya and jin" => &["e715"],
        "chidori" => &["e716"],
        "jin" => &["e717"],
        "takaya" => &["e718"],
        "elizabeth" => &["e725"],
        "the reaper" => &["e727"],
        _ => return None,
    };
    Some(k.iter().map(|s| s.to_string()).collect())
}

/// The names scripts have for the songs of the tower. The others are known to nobody but the program they were written for.
fn cue_of(name: &str) -> Option<u32> {
    Some(match name.to_lowercase().as_str() {
        "tartarus_0d01" => 1,
        "tartarus_0d02" => 70,
        "tartarus_0d03" => 81,
        "tartarus_0d04" => 72,
        "tartarus_0d05" => 73,
        "tartarus_0d06 (tartarus)" => 74,
        "tartarus_0d06 (story)" => 75,
        "mass destruction -reload-" => 26,
        "it's going down now" => 128,
        "after the battle" => 60,
        "master of tartarus -reload-" => 31,
        "unavoidable battle" => 28,
        "color your night" => 97,
        "deep breath, deep breath -reload-" => 20,
        "basement" => 21,
        "deep mentality -reload-" => 22,
        _ => return None,
    })
}

fn short(s: &str) -> String {
    s.chars().take(40).collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn lines(r: &Read) -> Vec<String> {
        r.lines
            .iter()
            .map(|l| {
                let s = match l.song {
                    Song::File(i) => format!("f{i}"),
                    Song::Game(n) => format!("g{n}"),
                    Song::Silence => "-".into(),
                };
                format!("{} {s} {}", l.cue, l.theme)
            })
            .collect()
    }

    fn one(text: &str, songs: &[&str]) -> Read {
        read(&[text], songs)
    }

    fn sorted(mut l: Vec<&str>) -> Vec<&str> {
        l.sort_by_key(|x| x.rsplitn(3, ' ').nth(2).unwrap().to_string());
        l
    }

    #[test]
    fn a_theme_of_one_list() {
        let r = one("\u{FEFF}const x_bgm = [Aaa, Bbb]\r\nconst BATTLE_THEME = random_song(x_bgm)\r\n", &["Aaa", "Bbb"]);
        assert_eq!(r.left, Vec::<String>::new());
        assert_eq!(lines(&r), sorted(vec!["battle normal usual f0 1", "battle normal usual f1 1", "battle normal advantage f0 1", "battle normal advantage f1 1", "battle normal ambush f0 1", "battle normal ambush f1 1"]));
    }

    #[test]
    fn names_as_files_have_them() {
        let songs = ["Rules", "Rules-of-nature", "It has (to) be.this", "4000", "end_theme", "constant"];
        let r = one("const a = [Rules-of-nature, Rules, constant]\nconst BATTLE_THEME = battle_bgm (random_song(a), It has (to) be.this, 4000)", &songs);
        assert_eq!(r.left, Vec::<String>::new());
        assert_eq!(lines(&r), sorted(vec!["battle normal usual f1 1", "battle normal usual f0 1", "battle normal usual f5 1", "battle normal advantage f2 1", "battle normal ambush f3 1"]));
    }

    #[test]
    fn a_set_and_no_ambush() {
        let r = one("const BATTLE_THEME = battle_victory_set(battle_bgm(a, b), c)", &["a", "b", "c"]);
        assert_eq!(lines(&r), sorted(vec!["battle normal usual f0 1", "battle normal advantage f1 1", "battle normal ambush f0 1", "battle normal won f2 1"]));
    }

    #[test]
    fn themes_by_chance() {
        let r = read(&["const BATTLE_THEME = a", "const BATTLE_THEME = random_music([a, battle_victory_set(b, c)])"], &["a", "b", "c"]);
        assert_eq!(lines(&r), sorted(vec!["battle normal usual f0 1", "battle normal usual f0 2", "battle normal usual f1 3", "battle normal advantage f0 1", "battle normal advantage f0 2", "battle normal advantage f1 3", "battle normal ambush f0 1", "battle normal ambush f0 2", "battle normal ambush f1 3", "battle normal won f2 3"]));
    }

    #[test]
    fn songs_for_others() {
        let r = one("global_bgm[\"tartarus_0d01\"]:\n  music = 0\nend\n// x\nglobal_bgm[97]: music = random_song(4000, 4001) end /* y */ global_bgm[\"Nobody\"]: music = 1 end global_bgm[5]: music = 26 end", &["4001", "4000"]);
        assert_eq!(lines(&r), sorted(vec!["link_01 - 0", "link_97 f1 0", "link_97 f0 0", "link_05 g26 0"]));
        assert_eq!(r.left, ["no song of the game is known as Nobody"]);
    }

    #[test]
    fn battles_by_name_and_number() {
        let r = one("encounter[\"Normal Battles\"]: music = a victory_music = b end encounter[701]: normal_bgm = a advantage_bgm = b end encounter[\"Strega\"]: music = \"default\" victory_music = b end encounter[701]: music = b end", &["a", "b"]);
        assert_eq!(r.left, Vec::<String>::new());
        assert_eq!(
            lines(&r),
            sorted(vec![
                "battle normal usual f0 1",
                "battle normal advantage f0 1",
                "battle normal ambush f0 1",
                "battle normal won f1 1",
                "battle e715 won f1 0",
                "battle e716 won f1 0",
                "battle e717 won f1 0",
                "battle e718 won f1 0",
                "battle e719 won f1 0",
                "battle e701 usual f1 3",
                "battle e701 advantage f1 3",
                "battle e701 ambush f1 3"
            ])
        );
    }

    #[test]
    fn names_of_other_scripts() {
        let r = read(&["global_bgm[7]: music = one end const mine = a const BATTLE_THEME = mine", "const one = two const mine = b const BATTLE_THEME = mine", "const two = random_song([a, b])"], &["a", "b"]);
        assert_eq!(r.left, Vec::<String>::new());
        assert_eq!(
            lines(&r),
            sorted(vec!["battle normal usual f0 1", "battle normal usual f1 2", "battle normal advantage f0 1", "battle normal advantage f1 2", "battle normal ambush f0 1", "battle normal ambush f1 2", "link_07 f0 0", "link_07 f1 0"])
        );
    }

    #[test]
    fn what_is_missing_is_left_out() {
        let r = one("const l = [a, not-there.x, b]\nconst BATTLE_THEME = random_song(l)", &["a", "b"]);
        assert_eq!(r.lines.len(), 6);
        let r = one("const BATTLE_THEME = random_song([not-there])", &["a"]);
        assert_eq!((r.lines.len(), r.left.len()), (0, 1));
        let r = one("nonsense ( = [ const BATTLE_THEME = a", &["a"]);
        assert_eq!((r.lines.len(), r.left.len()), (3, 1));
        assert_eq!(one("event_frame[5]: x = 1 end const BATTLE_THEME = a", &["a"]).lines.len(), 3);
    }

    /// Whatever the text is, it ends, and nothing falls.
    #[test]
    fn any_text() {
        let whole = "const l = [a, b, \"x\"] /* c */ const BATTLE_THEME = battle_victory_set(battle_bgm(random_song(l), a, song(26)), random_music([a, b]))\nencounter[\"Strega\"]: music = a end global_bgm[3]: music = 0 end // é\n";
        for n in 0..=whole.len() {
            if whole.is_char_boundary(n) {
                one(&whole[..n], &["a", "b"]);
                one(&whole[n..], &["a", "é", ""]);
            }
        }
        let mut seed = 1u32;
        let signs = ["const ", "BATTLE_THEME", "=", "[", "]", "(", ")", ",", ":", "end", "encounter", "global_bgm", "\"", "a", "7", "music", "random_song", "random_music", " ", "/*", "*/", "//", "\n", "battle_bgm", "é"];
        for _ in 0..20000 {
            let mut t = String::new();
            for _ in 0..24 {
                seed = seed.wrapping_mul(1664525).wrapping_add(1013904223);
                t += signs[(seed >> 16) as usize % signs.len()];
            }
            one(&t, &["a", "b"]);
        }
        one(&"[".repeat(100_000), &[]);
        one(&("const x = ".to_string() + &"[".repeat(100_000)), &[]);
        let mut big = String::from("const a0 = [a, a, a, a, a, a, a, a, a, a]\n");
        for i in 0..30 {
            big += &format!("const a{} = random_song([random_song(a{i}), random_song(a{i})])\n", i + 1);
        }
        assert!(one(&(big + "const BATTLE_THEME = a5"), &["a"]).lines.len() <= LINES_MOST);
        for way in ["[@, @]", "random_music([@, @])", "battle_bgm(@, @, @)", "battle_victory_set(@, @)", "random_song([@, @])"] {
            let mut big = String::from("const a0 = a\n");
            for i in 0..60 {
                big += &format!("const a{} = {}\n", i + 1, way.replace('@', &format!("a{i}")));
            }
            assert!(one(&(big.clone() + "const BATTLE_THEME = a60"), &["a"]).lines.len() <= LINES_MOST);
            assert!(one(&(big + "const BATTLE_THEME = a12"), &["a"]).lines.len() <= LINES_MOST);
        }
    }
}
