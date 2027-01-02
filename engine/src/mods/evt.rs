//! Scenes and places a mod adds to the game. A scene of its own (or a changed one) is told by a file beside it, PRE_Event_<kind>_<number>_<number>_<rank>.yml: which places it loads and when it happens. On a PC a
//! framework puts that into the game's list of scenes, EvtPreDataAsset; here these are lines of objects.txt, and the port puts them in when the list has been loaded. A place the game does not know (a map the mod brings)
//! has to be known to the world before anything can ask for it: a line for each map, those the game has are passed over by the port.
//!
//! The file is YAML, of which modders use little: lists and tables in brackets, or a line for each.

use std::fmt::Write;

#[derive(Debug, Clone, PartialEq)]
enum Yaml {
    Word(String),
    List(Vec<Yaml>),
    Table(Vec<(String, Yaml)>),
}

impl Yaml {
    fn get(&self, name: &str) -> Option<&Yaml> {
        let Yaml::Table(t) = self else { return None };
        t.iter().find(|(k, _)| k == name).map(|(_, v)| v)
    }
    fn word(&self) -> Option<&str> {
        if let Yaml::Word(w) = self { Some(w) } else { None }
    }
    fn list(&self) -> &[Yaml] {
        if let Yaml::List(l) = self { l } else { &[] }
    }
}

const DEEP: u32 = 32;

/// What stands in brackets, or one word, from `s` on: it and what follows.
fn inside(s: &str, deep: u32) -> Option<(Yaml, &str)> {
    let s = s.trim_start();
    if deep > DEEP {
        return None;
    }
    let (end, table) = match s.chars().next()? {
        '[' => (']', false),
        '{' => ('}', true),
        q @ ('"' | '\'') => {
            let end = s[1..].find(q)? + 1;
            return Some((Yaml::Word(s[1..end].to_string()), &s[end + 1..]));
        }
        _ => {
            let end = s.char_indices().find(|&(i, c)| matches!(c, ',' | ']' | '}' | '[' | '{') || (c == ':' && s[i + 1..].chars().next().is_none_or(char::is_whitespace))).map_or(s.len(), |(i, _)| i);
            return (end > 0).then(|| (Yaml::Word(s[..end].trim().to_string()), &s[end..]));
        }
    };
    let (mut list, mut pairs, mut s) = (Vec::new(), Vec::new(), s[1..].trim_start());
    while !s.starts_with(end) {
        let (v, rest) = inside(s, deep + 1)?;
        s = rest.trim_start();
        if table {
            s = s.strip_prefix(':')?.trim_start();
            let (w, rest) = if s.starts_with([',', '}']) { (Yaml::Word(String::new()), s) } else { inside(s, deep + 1)? };
            pairs.push((v.word()?.to_string(), w));
            s = rest.trim_start();
        } else {
            list.push(v);
        }
        s = s.strip_prefix(',').unwrap_or(s).trim_start();
    }
    Some((if table { Yaml::Table(pairs) } else { Yaml::List(list) }, &s[1..]))
}

/// The text's lines without remarks, each with how far in it stands; what is in brackets over several lines is one.
fn cut(text: &str) -> Vec<(usize, String)> {
    let mut out: Vec<(usize, String)> = Vec::new();
    let mut open = 0;
    for l in text.lines() {
        let (mut quote, mut end) = (None, l.len());
        let was = open;
        for (i, c) in l.char_indices() {
            match (quote, c) {
                (Some(q), c) if c == q => quote = None,
                (Some(_), _) => {}
                (None, '"' | '\'') => quote = Some(c),
                (None, '[' | '{') => open += 1,
                (None, ']' | '}') => open = i32::max(open - 1, 0),
                (None, '#') if l[..i].chars().next_back().is_none_or(char::is_whitespace) => {
                    end = i;
                    break;
                }
                _ => {}
            }
        }
        let t = l[..end].trim_end();
        if t.trim().is_empty() || t.starts_with("---") {
            continue;
        }
        match out.last_mut().filter(|_| was > 0) {
            Some((_, w)) => {
                w.push(' ');
                w.push_str(t.trim());
            }
            None => out.push((t.len() - t.trim_start().len(), t.trim().to_string())),
        }
    }
    out
}

/// "name: what follows", and nothing that is in brackets.
fn named(l: &str) -> Option<(String, &str)> {
    let (k, rest) = inside(l, 0)?;
    (!l.starts_with(['[', '{'])).then_some(())?;
    Some((k.word()?.to_string(), rest.trim_start().strip_prefix(':')?.trim()))
}

/// What begins in line `i`: a list or a table with a line for each, all as far in as the first one, or one thing.
fn block(l: &mut Vec<(usize, String)>, i: &mut usize, deep: u32) -> Option<Yaml> {
    let at = l.get(*i)?.0;
    if deep > DEEP {
        return None;
    }
    let item = |l: &[(usize, String)], i: usize| l.get(i).is_some_and(|(a, t)| *a == at && (t == "-" || t.starts_with("- ")));
    if item(l, *i) {
        let mut out = Vec::new();
        while item(l, *i) {
            let rest = l[*i].1[1..].trim_start().to_string();
            if rest.is_empty() {
                *i += 1;
                out.push(if l.get(*i).is_some_and(|n| n.0 > at) { block(l, i, deep + 1)? } else { Yaml::Word(String::new()) });
            } else {
                // the rest of the line stands where it stands, and what is under it belongs to it
                l[*i] = (at + l[*i].1.len() - rest.len(), rest);
                out.push(block(l, i, deep + 1)?);
            }
        }
        return Some(Yaml::List(out));
    }
    if named(&l[*i].1).is_none() {
        *i += 1;
        return inside(&l[*i - 1].1, 0).map(|(v, _)| v);
    }
    let mut out = Vec::new();
    while l.get(*i).is_some_and(|(a, _)| *a == at) && !item(l, *i) {
        let (k, rest) = named(&l[*i].1)?;
        let v = if rest.is_empty() { None } else { Some(inside(rest, 0)?.0) };
        *i += 1;
        let v = match v {
            Some(v) => v,
            None if l.get(*i).is_some_and(|n| n.0 > at) || item(l, *i) => block(l, i, deep + 1)?,
            None => Yaml::Word(String::new()),
        };
        out.push((k, v));
    }
    Some(Yaml::Table(out))
}

fn clean(s: &str) -> Option<&str> {
    (!s.contains(['\t', '\n', '\r'])).then_some(s)
}

/// The lines of a scene's file for objects.txt. path: where it lies, from the game's Content folder on ("Xrd777/Events/Cinema/Event_.../PRE_Event_....yml"). None: it is no such file, or nobody can read it.
pub fn scene(path: &str, text: &str) -> Option<String> {
    let parts: Vec<&str> = path.split(['/', '\\']).collect();
    let [story, .., folder, file] = parts[..] else { return None };
    let name = file.rsplit_once('.').filter(|(_, e)| e.eq_ignore_ascii_case("yml") || e.eq_ignore_ascii_case("yaml"))?.0;
    let name = name.get(..4).filter(|p| p.eq_ignore_ascii_case("PRE_")).map(|_| &name[4..])?;
    if !name.eq_ignore_ascii_case(folder) {
        return None;
    }
    let [_, kind, major, minor, rank] = name.split('_').collect::<Vec<_>>()[..] else { return None };
    let number = match kind {
        "Main" | "Qest" | "Extr" => 0,
        "Cmmu" => 1,
        "Fild" => 4,
        _ => return None,
    };
    let (major, minor) = (major.parse::<u32>().ok()?, minor.parse::<u32>().ok()?);
    let y = block(&mut cut(text.trim_start_matches('\u{feff}')), &mut 0, 0)?;
    let story = if story.eq_ignore_ascii_case("Astrea") { "Astrea" } else { "Xrd777" };
    let head = format!("-\t/Game/{story}/Events/Data/DataAsset/EvtPreDataAsset.EvtPreDataAsset\tAtlEvtPreDataAsset\tData/#=EventCategoryTypeID={number},EventMajorID={major},EventMinorID={minor}");
    let mut out = String::new();
    let mut put = |way: &str, v: &str| clean(v).map(|v| writeln!(out, "{head}/{way}\t{v}").unwrap_or(()));
    put("EventRank", rank)?;
    put("EventCategory", kind)?;
    if let Some(l) = y.get("EventLevel") {
        put("EventLevel", l.word()?)?;
    }
    if let Some(l) = y.get("EventSublevels") {
        put("EventSublevels", "")?;
        for (i, s) in l.list().iter().enumerate() {
            let at = format!("EventSublevels/#{}", i + 1);
            let mut field = None;
            for (k, g) in s.get("EventBGLevels").map_or(&[][..], Yaml::list).iter().enumerate() {
                let g = g.word()?;
                put(&format!("{at}/EventBGLevels/#{}", k + 1), g)?;
                // "LV_F101_102_004_BG": the field 101, 102
                let p: Vec<&str> = g.rsplit('/').next()?.split('_').collect();
                field = p.get(1).and_then(|m| m.get(1..)?.parse::<u32>().ok()).zip(p.get(2).and_then(|m| m.parse::<u32>().ok())).or(field);
            }
            if let Some((a, b)) = field {
                put(&format!("{at}/BGFieldMajorID"), &a.to_string())?;
                put(&format!("{at}/BGFieldMinorID"), &b.to_string())?;
            }
            for k in ["BGFieldSeasonSubLevel", "BGFieldSoundSubLevel"] {
                if let Some(w) = s.get(k).and_then(Yaml::word).filter(|w| !w.is_empty()) {
                    put(&format!("{at}/{k}"), w)?;
                }
            }
        }
    }
    if let Some(l) = y.get("LightScenarioSublevels") {
        put("LightScenarioSublevels", "")?;
        for (i, w) in l.list().iter().enumerate() {
            put(&format!("LightScenarioSublevels/#{}", i + 1), w.word()?)?;
        }
    }
    if let Some(d) = y.get("DungeonSublevel") {
        for k in ["EventBGFloorLevel", "BGEnvironmentSubLevel"] {
            if let Some(w) = d.get(k).and_then(Yaml::word).filter(|w| !w.is_empty()) {
                put(&format!("DungeonSublevel/{k}"), w)?;
            }
        }
    }
    for k in ["bDisableAutoLoadFirstLightingScenarioLevel", "bForceDisableUseCurrentTimeZone", "ForcedCldTimeZoneValue", "ForceMonth", "ForceDay"] {
        if let Some(w) = y.get(k).and_then(Yaml::word).filter(|w| !w.is_empty()) {
            put(k, w)?;
        }
    }
    Some(out)
}

/// The line for a map the mod brings; path as above ("Xrd777/Events/Cinema/.../LV_X.umap").
pub fn place(path: &str) -> Option<String> {
    let p = path.replace('\\', "/");
    let p = p.strip_suffix(".umap").or_else(|| p.strip_suffix(".UMAP"))?;
    let story = if p.get(..7).is_some_and(|s| s.eq_ignore_ascii_case("Astrea/")) { "LV_Astrea_P" } else { "LV_Xrd777_P" };
    clean(p).filter(|p| p.rsplit('/').next().is_some_and(|n| n.len() > 3)).map(|p| format!("-\t{story}\tWorld\tStreamingLevels\t+/Game/{p}\n"))
}

#[cfg(test)]
mod tests {
    use super::*;

    const A: &str = "EventLevel: \"/Game/X/LV_Event_Main_120_450_C\"\r\nEventSublevels: [\r\n  {\r\n    EventBGLevels: [ \r\n        \"/Game/F/LV_F101_102_004_BG\",\r\n        \"/Game/F/LV_F101_102_003_BG\"\r\n    ],\r\n    BGFieldSeasonSubLevel: \"\",\r\n    BGFieldSoundSubLevel: \"/Game/S/LV_F101_102_Sound\"\r\n  }\r\n]\r\nLightScenarioSublevels: [\r\n  \"/Game/F/LV_F101_102_BG_Night_Only\"\r\n]\r\nForceMonth: 8 # August\r\n";
    const B: &str = "# the same, a line for each\n---\nEventLevel: /Game/X/LV_Event_Main_120_450_C\nEventSublevels:\n  - EventBGLevels:\n      - /Game/F/LV_F101_102_004_BG\n      - /Game/F/LV_F101_102_003_BG\n    BGFieldSeasonSubLevel:\n    BGFieldSoundSubLevel: '/Game/S/LV_F101_102_Sound'\nLightScenarioSublevels:\n- /Game/F/LV_F101_102_BG_Night_Only\n\nForceMonth: 8\n";

    #[test]
    fn a_scene() {
        let p = "Xrd777/Events/Cinema/Event_Main_120_450_C/PRE_Event_Main_120_450_C.yml";
        let t = scene(p, A).unwrap();
        let h = "-\t/Game/Xrd777/Events/Data/DataAsset/EvtPreDataAsset.EvtPreDataAsset\tAtlEvtPreDataAsset\tData/#=EventCategoryTypeID=0,EventMajorID=120,EventMinorID=450/";
        let want = ["EventRank\tC", "EventCategory\tMain", "EventLevel\t/Game/X/LV_Event_Main_120_450_C", "EventSublevels\t", "EventSublevels/#1/EventBGLevels/#1\t/Game/F/LV_F101_102_004_BG", "EventSublevels/#1/EventBGLevels/#2\t/Game/F/LV_F101_102_003_BG",
            "EventSublevels/#1/BGFieldMajorID\t101", "EventSublevels/#1/BGFieldMinorID\t102", "EventSublevels/#1/BGFieldSoundSubLevel\t/Game/S/LV_F101_102_Sound", "LightScenarioSublevels\t", "LightScenarioSublevels/#1\t/Game/F/LV_F101_102_BG_Night_Only", "ForceMonth\t8"];
        assert_eq!(t, want.iter().map(|w| format!("{h}{w}\n")).collect::<String>());
        assert_eq!(scene(p, B).unwrap(), t);
        let d = scene("Astrea/Events/Cinema/Event_Fild_501_001_C/PRE_EVENT_Fild_501_001_C.yaml", "DungeonSublevel: {\n  EventBGFloorLevel: \"/Game/D/LV_1\",\n  BGEnvironmentSubLevel: \"/Game/D/LV_2\"\n}\n").unwrap();
        assert!(d.contains("/Game/Astrea/Events/") && d.contains("EventCategoryTypeID=4,EventMajorID=501,EventMinorID=1/DungeonSublevel/BGEnvironmentSubLevel\t/Game/D/LV_2\n"), "{d}");
        assert!(scene("Xrd777/Events/Cinema/Other/PRE_Event_Main_120_450_C.yml", A).is_none());
        assert!(scene("Xrd777/Events/Cinema/Event_Main_120_450_C/PRE_Event_Main_120_450_C.txt", A).is_none());
    }

    #[test]
    fn a_place() {
        assert_eq!(place("Xrd777\\Maps\\LV_A.umap").unwrap(), "-\tLV_Xrd777_P\tWorld\tStreamingLevels\t+/Game/Xrd777/Maps/LV_A\n");
        assert!(place("Astrea/Maps/LV_A.umap").unwrap().starts_with("-\tLV_Astrea_P\t"));
        assert!(place("Xrd777/Maps/LV_A.uasset").is_none());
    }

    #[test]
    fn any_text() {
        let p = "Xrd777/Events/Cinema/Event_Main_120_450_C/PRE_Event_Main_120_450_C.yml";
        for t in [A, B] {
            for i in 0..t.len() {
                let _ = scene(p, &t[..i]);
                let _ = scene(p, &t[i..]);
            }
        }
        let words = ["- ", "-", "\n", "  ", "a", ": ", ":", "[", "]", "{", "}", ",", "\"", "'", "#", " ", "EventSublevels", "EventLevel", "---", "\t", "é"];
        let mut seed = 5u32;
        for _ in 0..40000 {
            let mut t = String::new();
            for _ in 0..14 {
                seed = seed.wrapping_mul(1664525).wrapping_add(1013904223);
                t += words[(seed >> 16) as usize % words.len()];
            }
            let _ = scene(p, &t);
        }
        for s in ["[", "{a: ", "- ", "a:\n ", "- - "] {
            let _ = scene(p, &s.repeat(20_000));
        }
    }
}
