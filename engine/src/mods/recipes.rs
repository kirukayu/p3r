//! What the programs of some mods do with the folders beside them (recipes.txt; program.rs reads it out of a program nobody has written anything down of).

use std::fmt;

/// One of the things a mod brings to choose from.
#[derive(Clone, Debug, PartialEq, Default)]
pub struct Choice {
    /// Of those in one group that stand in each other's way only one is taken; a group may have no name.
    pub group: String,
    pub name: String,
    /// The folders it is made of, in small letters, each with '/' at its end; a later one over an earlier.
    pub folders: Vec<String>,
    /// It lies in the mod itself, and is seen as long as no other of its group is taken.
    pub within: bool,
    /// Its group is only a heading: it stands in nobody's way.
    pub alone: bool,
}

#[derive(Clone, Debug, PartialEq)]
pub enum Step {
    With(String),
    More { group: String, name: String, on: bool, folders: Vec<String>, alone: bool },
    One { folder: String, group: String, first: String },
    Of { group: String, name: String, first: bool, folders: Vec<String> },
    /// A folder of scripts and texts of the game, and for which of its two stories.
    Scripts { folder: String, main: bool, second: bool },
    Words(String),
    /// A folder nobody uses.
    Not,
    Instead(String, String),
    Leave(String),
    Colours,
    /// A name in its packages that the game does not know, and one it knows.
    Name(String, String),
    /// A line for the list of changes, as it is.
    Line(String),
    /// Words of the game's program, as they are written in the port's own list, or something the port has of its own.
    Code(String),
}

/// A line of recipes.txt.
impl fmt::Display for Step {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        let plain = |s: &str| s.replace('|', "/").trim_end_matches('/').split_whitespace().collect::<Vec<_>>().join(" ");
        let on = |b: bool| if b { "on" } else { "off" };
        let all = |l: &[String]| l.iter().map(|s| format!(" | {}", plain(s))).collect::<String>();
        match self {
            Step::With(a) => write!(f, "with | {}", plain(a)),
            Step::More { group, name, on: o, folders, alone } => write!(f, "{} | {} | {} | {}{}", if *alone { "any" } else { "more" }, plain(group), plain(name), on(*o), all(folders)),
            Step::Of { group, name, first, folders } => write!(f, "of | {} | {} | {}{}", plain(group), plain(name), on(*first), all(folders)),
            Step::Scripts { folder, main, second } => write!(f, "scripts | {} | {}", plain(folder), ["main", "astrea", "both"][usize::from(*second) + usize::from(*main && *second)]),
            _ => Ok(()),
        }
    }
}

fn folder(s: &str) -> String {
    s.to_lowercase() + "/"
}

/// The steps for the program of that name.
pub fn of(program: &str) -> Option<Vec<Step>> {
    if program.to_ascii_lowercase().ends_with(".dll") { steps(program) } else { None }
}

/// The steps for a mod without a program, by the name it goes by on the PC.
pub fn of_mod(id: &str) -> Option<Vec<Step>> {
    if id.is_empty() { None } else { steps(&format!("mod {id}")) }
}

fn steps(head: &str) -> Option<Vec<Step>> {
    let mut lines = include_str!("recipes.txt").lines().map(str::trim).skip_while(|l| !l.eq_ignore_ascii_case(head));
    lines.next()?;
    let mut out = Vec::new();
    for l in lines.take_while(|l| !l.is_empty() && !l.to_ascii_lowercase().ends_with(".dll") && !l.starts_with("mod ")).filter(|l| !l.starts_with('#')) {
        let p: Vec<&str> = l.split('|').map(str::trim).collect();
        let at = |i: usize| p.get(i).copied().unwrap_or("");
        let from = |i: usize| p.iter().skip(i).map(|s| folder(s)).collect();
        out.push(match p[0] {
            "with" => Step::With(folder(at(1))),
            "more" | "any" => Step::More { group: at(1).into(), name: at(2).into(), on: at(3) == "on", folders: from(4), alone: p[0] == "any" },
            "one" => Step::One { folder: folder(at(1)), group: at(2).into(), first: at(3).to_lowercase() },
            "of" => Step::Of { group: at(1).into(), name: at(2).into(), first: at(3) == "on", folders: from(4) },
            "scripts" => Step::Scripts { folder: folder(at(1)), main: at(2) != "astrea", second: at(2) != "main" },
            "words" => Step::Words(folder(at(1))),
            "instead" => Step::Instead(at(1).into(), at(2).into()),
            "leave" => Step::Leave(at(1).to_lowercase()),
            "colours" => Step::Colours,
            "name" => Step::Name(at(1).into(), at(2).into()),
            "line" => Step::Line(p[1..].join("\t") + "\n"),
            "code" => Step::Code(format!("patch = {}\n", p[1..].join(" ").trim())),
            "own" => Step::Code(format!("own = {}\n", p[1..].join(" ").trim())),
            _ => Step::Not,
        });
    }
    Some(out)
}

/// Every program there is a recipe for.
#[cfg(test)]
pub fn programs() -> Vec<&'static str> {
    include_str!("recipes.txt").lines().map(str::trim).filter(|l| !l.starts_with('#') && l.to_ascii_lowercase().ends_with(".dll") && !l.contains('|')).collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::HashSet;

    #[test]
    fn every_recipe_can_be_read() {
        let text = include_str!("recipes.txt");
        assert!(!programs().is_empty());
        for p in programs() {
            let steps = of(p).unwrap();
            assert!(!steps.is_empty(), "{p}");
            // of a group one is the first, and nothing has two names
            let mut names = HashSet::new();
            for s in &steps {
                if let Step::More { group, name, folders, .. } | Step::Of { group, name, folders, .. } = s {
                    assert!(!folders.is_empty() && !name.is_empty() && names.insert((group.clone(), name.clone())), "{p}: {name}");
                }
            }
            let groups: HashSet<&String> = steps.iter().filter_map(|s| if let Step::Of { group, .. } = s { Some(group) } else { None }).collect();
            for g in groups {
                assert_eq!(steps.iter().filter(|s| matches!(s, Step::Of { group, first: true, .. } if group == g)).count(), 1, "{p}: {g}");
            }
        }
        let known = ["with", "more", "one", "of", "words", "not", "instead", "leave", "colours", "name", "line", "any", "scripts", "code", "own"];
        for l in text.lines().filter(|l| l.contains('|')) {
            assert!(known.contains(&l.split('|').next().unwrap().trim()), "{l}");
        }
        for l in text.lines().filter_map(|l| l.strip_prefix("mod ")) {
            let steps = of_mod(l).unwrap();
            assert!(!steps.is_empty(), "{l}");
            for s in &steps {
                // "main+0x<where> 0x<is> 0x<becomes>", whole words of the program; or what own.c of the runtime knows, and how many numbers
                let Step::Code(c) = s else { panic!("{l}") };
                let w: Vec<&str> = c.split_whitespace().collect();
                if w[0] == "own" {
                    let n = [("guard", 4), ("level", 1), ("menu", 1), ("points", 0)].into_iter().find(|x| x.0 == w[2]).unwrap().1;
                    assert!(w.len() == 3 + n && w[3..].iter().all(|x| x.parse::<u32>().is_ok()), "{c}");
                    continue;
                }
                assert!(w[0] == "patch" && w[1] == "=", "{c}");
                let n: Vec<u32> = [w[2].strip_prefix("main+").unwrap(), w[3], w[4]].iter().map(|x| u32::from_str_radix(x.strip_prefix("0x").unwrap(), 16).unwrap()).collect();
                assert!(n[0] % 4 == 0 && n[1] != n[2], "{c}");
            }
        }
        assert!(of_mod("").is_none() && of_mod("nobody").is_none() && of("P3R.AlwaysCutin").is_none() && of_mod("p3r.alwayscutin").is_some());
        assert!(of("nobody.dll").is_none() && of("").is_none() && of("# What a mod's own program does with").is_none());
    }
}
