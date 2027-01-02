//! What a mod's own program hands to the game by the player's settings. Its code is gone through the way a PC would, without any of it being run: numbers, words
//! and folders are followed, of everything else it is only known that it is there. So a mod nobody has written down anything of is asked about in its maker's words.

use std::collections::{BTreeMap, BTreeSet, HashMap, HashSet};

use super::net::{CONSTANT, FIELD, MADE, MEMBER, METHOD, Net, OWNS, PROPERTY, SAID, TYPE, TYPE_REF, byte, long, packed, word};
use super::recipes::Step;

/// The mod's own folder, as the front of a path.
const OWN: char = '\u{1}';

/// Programs of the PC whose work the port does: to one that asks they are there.
const WITHIN: [&str; 9] = ["unrealessentials", "ryo.reloaded", "p3r.costumeframework", "bgme.framework", "bgme.battlethemes", "unreal.atlusscript.reloaded", "ue.toolkit.reloaded", "unreal.objectsemitter.reloaded", "reloaded.hooks.reloadedii"];

/// What some others are called.
const MODS: [(&str, &str); 2] = [("p3rpc.femc", "FemC Reloaded"), ("p3rpc.classconstructor", "Class Constructor")];

#[derive(Clone, Debug, PartialEq)]
enum V {
    /// It is there; what it is nobody knows.
    Some,
    Null,
    Int(i64),
    Text(String),
    /// A number that still knows its type.
    Boxed(usize, i64),
    /// A type.
    Kind(usize),
    /// The place where something lies.
    At(usize),
    List(usize),
    /// On its way through a list: which, and where the count of the steps lies.
    Walk(usize, usize),
    /// Words being put together; nothing once one of them is not known.
    Built(Option<String>),
    /// A method to be called by somebody else.
    Way(usize),
}

/// What the program gave away: by which call, and its place in the mod.
#[derive(Clone, Debug, PartialEq)]
struct Handed {
    how: String,
    what: String,
    mode: i64,
}

struct Called<'a> {
    name: &'a str,
    owner: &'a str,
    /// Its own method, if it is the program's.
    own: Option<usize>,
    shape: &'a [u8],
    /// The first of the types it was made for.
    made: Option<usize>,
}

/// Whether there is a "this", how many more it takes, and the kind of what comes back.
fn shape(s: &[u8]) -> Option<(bool, usize, usize)> {
    let first = byte(s, 0)?;
    let mut at = 1;
    if first & 0x10 != 0 {
        at += packed(s, at)?.1;
    }
    let (n, long) = packed(s, at)?;
    at += long;
    while matches!(byte(s, at)?, 0x1F | 0x20) {
        at += 1 + packed(s, at + 1)?.1;
    }
    Some((first & 0x20 != 0, n.min(64), byte(s, at)?))
}

/// The program's own type at this place of a description.
fn type_at(s: &[u8], at: usize) -> Option<usize> {
    let v = if matches!(byte(s, at)?, 0x11 | 0x12) { packed(s, at + 1)?.0 } else { return None };
    (v & 3 == 0).then_some(v >> 2)
}

fn slashed(s: &str) -> String {
    s.replace('\\', "/")
}

struct Run<'a, 'n> {
    net: &'n Net<'a>,
    there: &'n dyn Fn(&str) -> bool,
    numbers: &'n HashMap<usize, i64>,
    cells: Vec<V>,
    fields: HashMap<usize, usize>,
    lists: Vec<Vec<usize>>,
    begun: HashSet<usize>,
    handed: Vec<Handed>,
    /// Other mods it looks for, and the one that is there.
    others: BTreeSet<String>,
    beside: Option<&'n str>,
    left: usize,
}

/// "p3rpc.femc": what mods are called among themselves.
fn of_a_mod(s: &str) -> bool {
    s.len() > 4 && s.contains('.') && !s.starts_with('.') && !s.ends_with('.') && s.bytes().all(|b| b.is_ascii_alphanumeric() || b"._-".contains(&b)) && ![".dll", ".yaml", ".json", ".xml", ".txt"].iter().any(|e| s.to_ascii_lowercase().ends_with(e))
}

impl<'a> Run<'a, '_> {
    fn cell(&mut self, v: V) -> usize {
        self.cells.push(v);
        self.cells.len() - 1
    }

    fn list(&mut self, all: Vec<V>) -> V {
        let l = all.into_iter().map(|v| self.cell(v)).collect();
        self.lists.push(l);
        V::List(self.lists.len() - 1)
    }

    fn inside(&self, v: &V) -> V {
        if let V::At(c) = v { self.cells.get(*c).cloned().unwrap_or(V::Some) } else { v.clone() }
    }

    fn set(&mut self, at: &V, v: V) {
        if let V::At(c) = at {
            if let Some(c) = self.cells.get_mut(*c) {
                *c = v;
            }
        }
    }

    /// The program looks for a mod: is it there?
    fn finds(&mut self, name: &str) -> bool {
        let low = name.to_ascii_lowercase();
        if WITHIN.contains(&low.as_str()) {
            return true;
        }
        let it = of_a_mod(name) && self.beside == Some(low.as_str());
        if of_a_mod(name) {
            self.others.insert(low);
        }
        it
    }

    /// Where a field lies. One that nobody has filled holds what the machine puts there.
    fn field(&mut self, token: usize, deep: usize) -> usize {
        if let Some(&c) = self.fields.get(&token) {
            return c;
        }
        let mut v = V::Some;
        if token >> 24 == FIELD {
            let row = token & 0xFF_FFFF;
            // the type's own first steps fill what belongs to all of it
            let shared = self.net.get(FIELD, row, 0).is_some_and(|f| f & 0x10 != 0);
            if shared {
                if let Some(t) = self.net.owner(4, row).filter(|t| self.begun.insert(*t)) {
                    if let Some(m) = self.net.owned(TYPE, t, 5, METHOD).find(|&m| self.net.name(METHOD, m, 3) == Some(".cctor")) {
                        let _ = self.run(m, Vec::new(), deep + 1);
                    }
                    if let Some(&c) = self.fields.get(&token) {
                        return c;
                    }
                }
            }
            v = match self.net.blob(FIELD, row, 2).and_then(|b| byte(b, 1).map(|k| (b, k))) {
                Some((_, 0x02..=0x0D)) => V::Int(0),
                Some((b, 0x11)) if type_at(b, 1).is_some() => V::Int(0),
                _ if shared => V::Null,
                _ => V::Some,
            };
        } else if self.net.name(MEMBER, token & 0xFF_FFFF, 1) == Some("Empty") {
            v = V::Text(String::new());
        }
        let c = self.cell(v);
        self.fields.insert(token, c);
        c
    }

    fn called(&self, token: usize) -> Option<Called<'a>> {
        let (mut table, mut row, mut made) = (token >> 24, token & 0xFF_FFFF, None);
        if table == MADE {
            let b = self.net.blob(MADE, row, 1)?;
            made = packed(b, 1).and_then(|(_, n)| type_at(b, 1 + n));
            (table, row) = self.net.one_of(MADE, row, 0)?;
        }
        if table == METHOD {
            let owner = self.net.owner(5, row).and_then(|t| self.net.name(TYPE, t, 1)).unwrap_or("");
            return Some(Called { name: self.net.name(METHOD, row, 3)?, owner, own: Some(row).filter(|&r| self.net.code(r).is_some()), shape: self.net.blob(METHOD, row, 4)?, made });
        }
        let owner = match self.net.one_of(MEMBER, row, 0)? {
            (t @ (TYPE | TYPE_REF), r) => self.net.name(t, r, 1)?,
            // made of a type with others in it: "List of words"
            (0x1B, r) => self.net.blob(0x1B, r, 0).filter(|b| byte(b, 0) == Some(0x15)).and_then(|b| packed(b, 2)).and_then(|(v, _)| self.net.name([TYPE, TYPE_REF].get(v & 3).copied()?, v >> 2, 1)).unwrap_or(""),
            _ => "",
        };
        Some(Called { name: self.net.name(MEMBER, row, 1)?, owner, own: None, shape: self.net.blob(MEMBER, row, 2)?, made })
    }

    /// What a value of this type is called.
    fn value(&self, kind: usize, n: i64) -> Option<String> {
        self.net.owned(TYPE, kind, 4, FIELD).find(|f| self.numbers.get(f) == Some(&n)).and_then(|f| self.net.name(FIELD, f, 1)).map(str::to_string)
    }

    fn words(&self, v: &V, kind: Option<usize>) -> Option<String> {
        match self.inside(v) {
            V::Text(s) => Some(s),
            V::Null => Some(String::new()),
            V::Boxed(k, n) => self.value(k, n).or(Some(n.to_string())),
            V::Int(n) => kind.and_then(|k| self.value(k, n)).or(Some(n.to_string())),
            V::Built(s) => s,
            _ => None,
        }
    }

    fn items(&self, v: &V) -> Option<Vec<V>> {
        if let V::List(l) = self.inside(v) { self.lists.get(l).map(|l| l.iter().map(|&c| self.cells[c].clone()).collect()) } else { None }
    }

    /// A call of somebody else's: what comes back, as far as it can be told.
    fn ask(&mut self, c: &Called, args: &[V], of: Option<usize>, deep: usize) -> V {
        let (owner, back) = (c.owner.split('`').next().unwrap_or(""), shape(c.shape).map_or(0, |s| s.2));
        let text = |r: &Self, i: usize| args.get(i).and_then(|v| r.words(v, None));
        let known = |r: &Self, i: usize| match args.get(i).map(|v| r.inside(v)) {
            Some(V::Text(s)) => Some(s),
            _ => None,
        };
        let yes = |b: bool| V::Int(i64::from(b));
        // several words as one: given one by one, or as a list
        let all = |r: &Self, from: usize| -> Option<Vec<String>> {
            let l: Vec<V> = args.iter().skip(from).flat_map(|v| r.items(v).unwrap_or_else(|| vec![v.clone()])).collect();
            l.iter().map(|v| r.words(v, None)).collect()
        };
        match (owner, c.name) {
            ("Path", "Combine" | "Join") => {
                return all(self, 0).map_or(V::Some, |p| V::Text(p.iter().filter(|s| !s.is_empty()).map(|s| slashed(s).trim_end_matches('/').to_string()).collect::<Vec<_>>().join("/")));
            }
            ("Path", "GetFileName" | "GetFileNameWithoutExtension") => {
                return known(self, 0).map_or(V::Some, |p| {
                    let n = slashed(&p).rsplit('/').next().unwrap_or("").to_string();
                    V::Text(if c.name == "GetFileName" { n } else { n.rsplit_once('.').map_or(n.clone(), |x| x.0.to_string()) })
                });
            }
            ("Path", "GetDirectoryName") => return known(self, 0).and_then(|p| slashed(&p).rsplit_once('/').map(|x| x.0.to_string())).map_or(V::Some, V::Text),
            ("Path", "GetFullPath") => return args.first().cloned().unwrap_or(V::Some),
            ("Directory" | "File", "Exists") => return yes(known(self, 0).is_some_and(|p| slashed(&p).strip_prefix(OWN).is_some_and(|p| (self.there)(p.trim_matches('/'))))),
            ("Directory", "GetFiles" | "GetDirectories" | "EnumerateFiles" | "EnumerateDirectories") => return self.list(Vec::new()),
            ("String", "Concat") => return all(self, 0).map_or(V::Some, |p| V::Text(p.concat())),
            ("String", "Join") => return text(self, 0).zip(all(self, 1)).map_or(V::Some, |(by, p)| V::Text(p.join(&by))),
            ("String", "op_Equality" | "Equals" | "op_Inequality") if args.len() > 1 => {
                let same = match (known(self, 0), known(self, 1)) {
                    (Some(a), Some(b)) => a == b,
                    (Some(a), None) | (None, Some(a)) => self.finds(&a),
                    _ => false,
                };
                return yes(same == (c.name != "op_Inequality"));
            }
            ("String", "IsNullOrEmpty" | "IsNullOrWhiteSpace") => return yes(args.first().is_some_and(|v| self.words(v, None).is_some_and(|s| s.trim().is_empty()))),
            ("String", "Replace") => return text(self, 0).zip(text(self, 1).filter(|s| !s.is_empty())).zip(text(self, 2)).map_or(V::Some, |((s, a), b)| V::Text(s.replace(&a, &b))),
            ("String", "ToLower" | "ToLowerInvariant") => return text(self, 0).map_or(V::Some, |s| V::Text(s.to_lowercase())),
            ("String", "ToUpper" | "ToUpperInvariant") => return text(self, 0).map_or(V::Some, |s| V::Text(s.to_uppercase())),
            ("String", "Trim") if args.len() == 1 => return text(self, 0).map_or(V::Some, |s| V::Text(s.trim().into())),
            ("String", "StartsWith" | "EndsWith" | "Contains") => {
                return yes(known(self, 0).zip(known(self, 1)).is_some_and(|(s, p)| match c.name {
                    "StartsWith" => s.starts_with(&p),
                    "EndsWith" => s.ends_with(&p),
                    _ => s.contains(&p),
                }));
            }
            ("Type", "GetTypeFromHandle") => return args.first().cloned().unwrap_or(V::Some),
            ("Enum", "GetName") => {
                let n = args.last().map(|v| self.inside(v));
                let kind = match args.first() {
                    Some(V::Kind(k)) => Some(*k),
                    _ => c.made,
                };
                return match (n, kind) {
                    (Some(V::Boxed(k, n)), _) | (Some(V::Int(n)), Some(k)) => self.value(k, n).map_or(V::Null, V::Text),
                    _ => V::Some,
                };
            }
            (_, "ToString") if args.len() == 1 => return self.words(&args[0], of.filter(|t| t >> 24 == TYPE).map(|t| t & 0xFF_FFFF)).map_or(V::Some, V::Text),
            ("DefaultInterpolatedStringHandler", n) => {
                let was = args.first().map(|v| self.inside(v));
                let add = match n {
                    ".ctor" => {
                        self.set(&args[0], V::Built(Some(String::new())));
                        return V::Some;
                    }
                    "AppendLiteral" => text(self, 1),
                    "AppendFormatted" => match (args.get(1).map(|v| self.inside(v)), args.get(2).map(|v| self.inside(v))) {
                        (Some(V::Int(n)), Some(V::Text(f))) if !f.is_empty() && f.bytes().all(|b| b == b'0') => Some(format!("{n:0w$}", w = f.len().min(16))),
                        (Some(_), Some(V::Text(_))) => None,
                        (Some(v), _) => self.words(&v, c.made),
                        _ => None,
                    },
                    _ => return if let Some(V::Built(Some(s))) = was { V::Text(s) } else { V::Some },
                };
                if let (Some(V::Built(s)), Some(at)) = (was, args.first()) {
                    self.set(at, V::Built(s.zip(add).map(|(a, b)| a + &b)));
                }
                return V::Some;
            }
            ("List", ".ctor") => return V::List(if let V::List(l) = self.list(Vec::new()) { l } else { 0 }),
            (_, "Add" | "AddRange") if matches!(args.first(), Some(V::List(_))) => {
                let more = if c.name == "Add" { args.get(1).map(|v| vec![v.clone()]) } else { args.get(1).and_then(|v| self.items(v)) };
                if let Some(&V::List(l)) = args.first() {
                    for v in more.unwrap_or_default() {
                        let n = self.cell(v);
                        self.lists[l].push(n);
                    }
                }
                return V::Some;
            }
            (_, "ToArray" | "ToList" | "AsEnumerable") if args.first().is_some_and(|v| self.items(v).is_some()) => return args[0].clone(),
            (_, "get_Count" | "get_Length" | "Count") if args.first().is_some_and(|v| self.items(v).is_some()) => return V::Int(self.items(&args[0]).map_or(0, |l| l.len() as i64)),
            (_, "get_Item") if args.first().is_some_and(|v| self.items(v).is_some()) => {
                let at = if let Some(V::Int(i)) = args.get(1) { usize::try_from(*i).ok() } else { None };
                return at.and_then(|i| self.items(&args[0]).and_then(|l| l.get(i).cloned())).unwrap_or(V::Some);
            }
            (_, "GetEnumerator") => {
                if let Some(V::List(l)) = args.first().map(|v| self.inside(v)) {
                    let n = self.cell(V::Int(0));
                    return V::Walk(l, n);
                }
            }
            (_, "MoveNext" | "get_Current") => {
                let Some(V::Walk(l, n)) = args.first().map(|v| self.inside(v)) else { return if c.name == "MoveNext" { V::Int(0) } else { V::Some } };
                let V::Int(i) = self.cells[n] else { return V::Int(0) };
                let list = &self.lists[l];
                if c.name == "MoveNext" {
                    self.cells[n] = V::Int(i + 1);
                    return yes((i as usize) < list.len());
                }
                return (i as usize).checked_sub(1).and_then(|i| list.get(i)).map_or(V::Some, |&c| self.cells[c].clone());
            }
            (_, "GetDirectoryForModId") => return V::Text(OWN.to_string()),
            _ => {}
        }
        // others get something out of it: only now it is there
        for v in args.iter().filter(|v| matches!(v, V::At(_))) {
            if matches!(self.inside(v), V::Null | V::Some) {
                self.set(v, V::Some);
            }
        }
        if let Some(what) = args.iter().skip(1).find_map(|v| if let V::Text(s) = self.inside(v) { slashed(&s).strip_prefix(OWN).map(|s| s.trim_matches('/').to_string()) } else { None }) {
            if c.name.starts_with("Add") && self.handed.len() < 4096 {
                let mode = args.iter().skip(2).find_map(|v| if let V::Int(n) = v { Some(*n) } else { None }).unwrap_or(0);
                self.handed.push(Handed { how: c.name.into(), what, mode });
            }
        }
        // somebody else's way back into the program
        if matches!(c.name, "Run" | "StartNew" | "Invoke" | "add_OnModLoaderInitialized") {
            for m in args.iter().filter_map(|v| if let V::Way(m) = v { Some(*m) } else { None }) {
                let Some((this, n, _)) = self.net.blob(METHOD, m, 4).and_then(shape) else { continue };
                let _ = self.run(m, vec![V::Some; n + usize::from(this)], deep + 1);
            }
        }
        if back != 0x02 {
            return V::Some;
        }
        // "is there any that ...": one thing of a list nobody knows is enough to tell what is asked for
        let asked = args.iter().filter_map(|v| if let V::Way(m) = v { Some(*m) } else { None }).next();
        if let (Some(m), "Any" | "All" | "Exists") = (asked, c.name) {
            let Some((this, n, _)) = self.net.blob(METHOD, m, 4).and_then(shape) else { return yes(false) };
            return yes(self.run(m, vec![V::Some; n + usize::from(this)], deep + 1).is_some_and(|v| truth(&v) && v != V::Some));
        }
        let names: Vec<String> = args.iter().filter_map(|v| if let V::Text(s) = self.inside(v) { Some(s) } else { None }).collect();
        yes(c.name == "TryGetTarget" || names.iter().any(|n| self.finds(n)))
    }

    /// Goes through a method. None: this far and no farther.
    fn run(&mut self, method: usize, args: Vec<V>, deep: usize) -> Option<V> {
        let code = self.net.code(method)?.0;
        if deep > 32 {
            return None;
        }
        let args: Vec<usize> = args.into_iter().map(|v| self.cell(v)).collect();
        let mut own: HashMap<usize, usize> = HashMap::new();
        let mut st: Vec<V> = Vec::new();
        let (mut at, mut of) = (0, None);
        loop {
            self.left = self.left.checked_sub(1)?;
            let mut op = byte(code, at)?;
            at += 1;
            if op == 0xFE {
                op = 0x100 | byte(code, at)?;
                at += 1;
            }
            let long_by = match op {
                0x0E..=0x13 | 0x1F | 0x2B..=0x37 | 0xDE | 0x112 | 0x119 => 1,
                0x109..=0x10E => 2,
                0x21 | 0x23 => 8,
                0x20 | 0x22 | 0x27..=0x29 | 0x38..=0x45 | 0x6F..=0x75 | 0x79 | 0x7B..=0x81 | 0x8C | 0x8D | 0x8F | 0xA3..=0xA5 | 0xC2 | 0xC6 | 0xD0 | 0xDD | 0x106 | 0x107 | 0x115 | 0x116 | 0x11C => 4,
                _ => 0,
            };
            let n = match long_by {
                0 => 0,
                1 => byte(code, at)?,
                2 => word(code, at)?,
                _ => long(code, at)?,
            };
            let next = at + long_by;
            at = next;
            let signed = if long_by == 1 { i64::from(n as u8 as i8) } else { i64::from(n as u32 as i32) };
            let goal = usize::try_from(next as i64 + signed).ok();
            macro_rules! pop {
                () => {
                    st.pop().unwrap_or(V::Some)
                };
            }
            macro_rules! local {
                ($i:expr) => {{
                    let i = $i;
                    match own.get(&i) {
                        Some(&c) => c,
                        None => {
                            let c = self.cell(V::Some);
                            own.insert(i, c);
                            c
                        }
                    }
                }};
            }
            match op {
                0x02..=0x05 | 0x0E | 0x109 => {
                    let i = if op < 6 { op - 2 } else { n };
                    st.push(args.get(i).map_or(V::Some, |&c| self.cells[c].clone()));
                }
                0x0F | 0x10A => st.push(args.get(n).map_or(V::Some, |&c| V::At(c))),
                0x10 | 0x10B => {
                    let v = pop!();
                    if let Some(&c) = args.get(n) {
                        self.cells[c] = v;
                    }
                }
                0x06..=0x09 | 0x11 | 0x10C => {
                    let c = local!(if op < 0x0A { op - 6 } else { n });
                    st.push(self.cells[c].clone());
                }
                0x12 | 0x10D => st.push(V::At(local!(n))),
                0x0A..=0x0D | 0x13 | 0x10E => {
                    let v = pop!();
                    let c = local!(if op < 0x0E { op - 0x0A } else { n });
                    self.cells[c] = v;
                }
                0x14 => st.push(V::Null),
                0x15..=0x1E => st.push(V::Int(op as i64 - 0x16)),
                0x1F | 0x20 => st.push(V::Int(signed)),
                0x21 => st.push(V::Int((n as u64 | (long(code, next - 4)? as u64) << 32) as i64)),
                0x22 | 0x23 => st.push(V::Some),
                0x25 => st.push(st.last().cloned().unwrap_or(V::Some)),
                0x26 => drop(pop!()),
                0x2A => return Some(pop!()),
                0x7A | 0x11A => return Some(V::Some),
                0x2B..=0x37 | 0x38..=0x44 => {
                    let way = if op < 0x38 { op - 0x2B } else { op - 0x38 };
                    let go = match way {
                        0 => true,
                        1 | 2 => truth(&pop!()) == (way == 2),
                        _ => {
                            let b = pop!();
                            let a = pop!();
                            against(way, &a, &b)
                        }
                    };
                    if go {
                        at = goal?;
                    }
                }
                0x45 => {
                    let end = next.checked_add(n.checked_mul(4)?)?;
                    at = end;
                    if let V::Int(i) = plain(pop!()) {
                        if let Some(i) = usize::try_from(i).ok().filter(|&i| i < n) {
                            at = usize::try_from(end as i64 + i64::from(long(code, next + 4 * i)? as u32 as i32)).ok()?;
                        }
                    }
                }
                0xDD | 0xDE => {
                    st.clear();
                    at = goal?;
                }
                0xDC => {}
                0x28 | 0x6F | 0x73 => {
                    let c = self.called(n)?;
                    let (this, count, back) = shape(c.shape)?;
                    let count = count + usize::from(this && op != 0x73);
                    let mut a: Vec<V> = (0..count).map(|_| pop!()).collect();
                    a.reverse();
                    let made = op == 0x73;
                    let v = if let Some(m) = c.own {
                        if made {
                            a.insert(0, V::Some);
                        }
                        self.run(m, a, deep + 1)?
                    } else if made {
                        match a.last() {
                            Some(V::Way(m)) => V::Way(*m),
                            _ if c.owner.starts_with("List`") => {
                                let from = a.first().and_then(|v| self.items(v)).unwrap_or_default();
                                self.list(from)
                            }
                            _ => V::Some,
                        }
                    } else {
                        self.ask(&c, &a, of, deep)
                    };
                    if made {
                        st.push(if c.own.is_some() { V::Some } else { v });
                    } else if back != 0x01 {
                        st.push(v);
                    }
                }
                0x72 => st.push(self.net.text(n & 0xFF_FFFF).map_or(V::Some, V::Text)),
                0x46..=0x50 | 0x71 => {
                    let v = pop!();
                    st.push(self.inside(&v));
                }
                0x51..=0x57 | 0x81 | 0xDF => {
                    let v = pop!();
                    let to = pop!();
                    self.set(&to, v);
                }
                0x115 => {
                    let to = pop!();
                    self.set(&to, if n >> 24 == TYPE { V::Int(0) } else { V::Some });
                }
                0x58..=0x64 | 0xD6..=0xDB => {
                    let b = plain(pop!());
                    let a = plain(pop!());
                    st.push(match (a, b) {
                        (V::Int(a), V::Int(b)) => sum(op, a, b),
                        _ => V::Some,
                    });
                }
                0x65 | 0x66 => {
                    let v = plain(pop!());
                    st.push(if let V::Int(a) = v { V::Int(if op == 0x65 { a.wrapping_neg() } else { !a }) } else { V::Some });
                }
                0x101..=0x105 => {
                    let b = pop!();
                    let a = pop!();
                    let way = [3, 5, 10, 7, 12][op - 0x101];
                    st.push(V::Int(i64::from(against(way, &a, &b))));
                }
                0x8C => {
                    let v = pop!();
                    st.push(match v {
                        V::Int(i) if n >> 24 == TYPE => V::Boxed(n & 0xFF_FFFF, i),
                        v => v,
                    });
                }
                0xA5 | 0x79 => {
                    let v = pop!();
                    st.push(plain(v));
                }
                0xD0 => st.push(if n >> 24 == TYPE { V::Kind(n & 0xFF_FFFF) } else { V::Some }),
                0x106 | 0x107 => {
                    if op == 0x107 {
                        pop!();
                    }
                    st.push(if n >> 24 == METHOD { V::Way(n & 0xFF_FFFF) } else { V::Some });
                }
                0x7B | 0x7C => {
                    pop!();
                    let c = self.field(n, deep);
                    st.push(if op == 0x7B { self.cells[c].clone() } else { V::At(c) });
                }
                0x7E | 0x7F => {
                    let c = self.field(n, deep);
                    st.push(if op == 0x7E { self.cells[c].clone() } else { V::At(c) });
                }
                0x7D | 0x80 => {
                    let v = pop!();
                    if op == 0x7D {
                        pop!();
                    }
                    let c = self.field(n, deep);
                    self.cells[c] = v;
                }
                0x8D => {
                    let many = if let V::Int(i) = plain(pop!()) { usize::try_from(i).unwrap_or(0).min(4096) } else { 0 };
                    let v = self.list(vec![V::Null; many]);
                    st.push(v);
                }
                0x8E => {
                    let v = pop!();
                    st.push(self.items(&v).map_or(V::Int(0), |l| V::Int(l.len() as i64)));
                }
                0x8F | 0x90..=0x9A | 0xA3 => {
                    let i = plain(pop!());
                    let l = pop!();
                    let c = if let (V::List(l), V::Int(i)) = (self.inside(&l), i) { usize::try_from(i).ok().and_then(|i| self.lists[l].get(i).copied()) } else { None };
                    st.push(match c {
                        Some(c) if op == 0x8F => V::At(c),
                        Some(c) => self.cells[c].clone(),
                        None => V::Some,
                    });
                }
                0x9B..=0xA2 | 0xA4 => {
                    let v = pop!();
                    let i = plain(pop!());
                    let l = pop!();
                    if let (V::List(l), V::Int(i)) = (self.inside(&l), i) {
                        if let Some(&c) = usize::try_from(i).ok().and_then(|i| self.lists[l].get(i)) {
                            self.cells[c] = v;
                        }
                    }
                }
                0x11C => st.push(V::Some),
                0x70 => {
                    let v = pop!();
                    let to = pop!();
                    let v = self.inside(&v);
                    self.set(&to, v);
                }
                // what only changes how wide a number is, and what means nothing here
                0x00 | 0x01 | 0x67..=0x6E | 0x74..=0x76 | 0x82..=0x8B | 0xB3..=0xBA | 0xC3 | 0xD1..=0xD5 | 0xE0 | 0x112..=0x114 | 0x116 | 0x119 | 0x11E => {}
                _ => return None,
            }
            of = (op == 0x116).then_some(n);
            if self.cells.len() > 1 << 20 || st.len() > 1 << 12 {
                return None;
            }
        }
    }
}

fn plain(v: V) -> V {
    if let V::Boxed(_, n) = v { V::Int(n) } else { v }
}

fn truth(v: &V) -> bool {
    !matches!(v, V::Null | V::Int(0) | V::Boxed(_, 0))
}

/// Two against each other: 3 the same, 4 not less, 5 more, 6 not more, 7 less, 8 not the same, and from 9 on the same without a sign.
fn against(way: usize, a: &V, b: &V) -> bool {
    let (a, b) = (plain(a.clone()), plain(b.clone()));
    if let (V::Int(a), V::Int(b)) = (&a, &b) {
        let (x, y) = (*a as u64, *b as u64);
        return match way {
            3 => a == b,
            4 => a >= b,
            5 => a > b,
            6 => a <= b,
            7 => a < b,
            8 => a != b,
            9 => x >= y,
            10 => x > y,
            11 => x <= y,
            _ => x < y,
        };
    }
    let same = match (&a, &b) {
        (V::Null, V::Null) => true,
        (V::Text(a), V::Text(b)) => a == b,
        _ => false,
    };
    match way {
        3 => same,
        // "is there anything" is asked this way too
        8 | 10 => !same,
        _ => false,
    }
}

fn sum(op: usize, a: i64, b: i64) -> V {
    V::Int(match op {
        0x58 | 0xD6 | 0xD7 => a.wrapping_add(b),
        0x59 | 0xDA | 0xDB => a.wrapping_sub(b),
        0x5A | 0xD8 | 0xD9 => a.wrapping_mul(b),
        0x5B | 0x5C if b != 0 => a.wrapping_div(b),
        0x5D | 0x5E if b != 0 => a.wrapping_rem(b),
        0x5F => a & b,
        0x60 => a | b,
        0x61 => a ^ b,
        0x62 => a.wrapping_shl(b as u32),
        0x63 | 0x64 => a.wrapping_shr(b as u32),
        _ => return V::Some,
    })
}

/// One of the things the program asks its player.
#[derive(Debug)]
struct Setting {
    /// The field it lies in.
    field: usize,
    name: String,
    group: String,
    /// What it can be, and what that is called. Nothing: yes or no.
    values: Vec<(i64, String)>,
}

/// Words in a remark: how many letters, and the letters.
fn said(b: &[u8], at: usize) -> Option<(String, usize)> {
    if byte(b, at)? == 0xFF {
        return Some((String::new(), at + 1));
    }
    let (n, long) = packed(b, at)?;
    let end = (at + long).checked_add(n)?;
    Some((String::from_utf8_lossy(b.get(at + long..end)?).into_owned(), end))
}

/// "ArmbandUniform1" as words.
fn spaced(name: &str) -> String {
    let c: Vec<char> = name.chars().collect();
    let mut out = String::new();
    for (i, &x) in c.iter().enumerate() {
        let new = i > 0 && (x.is_uppercase() && (c[i - 1].is_lowercase() || c.get(i + 1).is_some_and(|n| n.is_lowercase())) || x.is_ascii_digit() && c[i - 1].is_lowercase());
        if new && !out.ends_with([' ', '_']) {
            out.push(' ');
        }
        out.push(if x == '_' { ' ' } else { x });
    }
    out.split_whitespace().collect::<Vec<_>>().join(" ")
}

fn settings(net: &Net, numbers: &HashMap<usize, i64>, config: usize) -> Vec<Setting> {
    // who made which remark
    let mut remarks: HashMap<(usize, usize), Vec<(&str, &[u8])>> = HashMap::new();
    for r in 1..=net.count(SAID) {
        let one = || {
            let who = net.one_of(SAID, r, 0).filter(|w| matches!(w.0, FIELD | PROPERTY))?;
            let (MEMBER, maker) = net.one_of(SAID, r, 1)? else { return None };
            let (TYPE_REF, kind) = net.one_of(MEMBER, maker, 0)? else { return None };
            Some((who, (net.name(TYPE_REF, kind, 1)?, net.blob(SAID, r, 2)?)))
        };
        if let Some((who, what)) = one() {
            remarks.entry(who).or_default().push(what);
        }
    }
    let first = |who: (usize, usize), kind: &str| remarks.get(&who).and_then(|l| l.iter().find(|x| x.0 == kind)).and_then(|x| said(x.1, 2)).map(|x| x.0.trim().to_string()).filter(|s| !s.is_empty());
    // [Display(Name = "...")]: by the names of its parts
    let shown = |field: usize| {
        let b = remarks.get(&(FIELD, field))?.iter().find(|x| x.0 == "DisplayAttribute")?.1;
        let mut at = 4;
        for _ in 0..word(b, 2)?.min(8) {
            if byte(b, at + 1)? != 0x0E {
                return None;
            }
            let (name, to) = said(b, at + 2)?;
            let (value, to) = said(b, to)?;
            if name == "Name" && !value.trim().is_empty() {
                return Some(value.trim().to_string());
            }
            at = to;
        }
        None
    };
    let properties: HashMap<&str, usize> = (1..=net.count(OWNS)).filter(|&r| net.get(OWNS, r, 0) == Some(config)).flat_map(|r| net.owned(OWNS, r, 1, PROPERTY)).filter_map(|p| Some((net.name(PROPERTY, p, 1)?, p))).collect();
    let mut out = Vec::new();
    for f in net.owned(TYPE, config, 4, FIELD) {
        let Some(name) = net.name(FIELD, f, 1).and_then(|n| n.strip_prefix('<')).and_then(|n| n.split_once('>')).map(|n| n.0) else { continue };
        let Some(b) = net.blob(FIELD, f, 2) else { continue };
        let values: Vec<(i64, String)> = match byte(b, 1) {
            Some(0x02) => Vec::new(),
            Some(0x11) => {
                let Some(kind) = type_at(b, 1) else { continue };
                net.owned(TYPE, kind, 4, FIELD).filter_map(|v| Some((*numbers.get(&v)?, shown(v).unwrap_or_else(|| spaced(net.name(FIELD, v, 1).unwrap_or("")))))).collect()
            }
            _ => continue,
        };
        if values.is_empty() != (byte(b, 1) == Some(0x02)) || values.len() > 64 {
            continue;
        }
        let who = properties.get(name).map(|&p| (PROPERTY, p));
        let asked = who.and_then(|w| first(w, "DisplayNameAttribute")).unwrap_or_else(|| spaced(name));
        out.push(Setting { field: f, name: asked, group: who.and_then(|w| first(w, "CategoryAttribute")).unwrap_or_default(), values });
    }
    out
}

/// What the program of this mod does with the folders beside it. `there`: is there such a file or folder in the mod? None: it cannot be told.
pub fn steps(dll: &[u8], there: &dyn Fn(&str) -> bool) -> Option<Vec<Step>> {
    let net = Net::of(dll)?;
    let called = |n: &str| (1..=net.count(TYPE)).find(|&t| net.name(TYPE, t, 1) == Some(n));
    let numbers: HashMap<usize, i64> = (1..=net.count(CONSTANT))
        .filter_map(|r| {
            let (FIELD, f) = net.one_of(CONSTANT, r, 1)? else { return None };
            let b = net.blob(CONSTANT, r, 2).filter(|b| matches!(b.len(), 1 | 2 | 4 | 8))?;
            let n = b.iter().rev().fold(0u64, |n, &x| n << 8 | u64::from(x));
            let by = 64 - 8 * b.len() as u32;
            Some((f, ((n << by) as i64) >> by))
        })
        .collect();
    let begins = |t: usize| net.owned(TYPE, t, 5, METHOD).filter(|&m| net.name(METHOD, m, 3) == Some(".ctor")).filter_map(|m| Some((m, net.blob(METHOD, m, 4).and_then(shape)?.1)));
    let (start, count) = begins(called("Mod")?).max_by_key(|m| m.1).filter(|m| m.1 > 0)?;
    let config = called("Config");
    let all = config.map(|c| settings(&net, &numbers, c)).unwrap_or_default();
    // what it hands out as it comes, or with one setting changed, or beside another mod
    let first = |set: Option<(usize, i64)>, beside: Option<&str>| {
        let mut r = Run { net: &net, there, numbers: &numbers, cells: Vec::new(), fields: HashMap::new(), lists: Vec::new(), begun: HashSet::new(), handed: Vec::new(), others: BTreeSet::new(), beside, left: 400_000 };
        if let Some((m, _)) = config.and_then(|c| begins(c).find(|m| m.1 == 0)) {
            let _ = r.run(m, vec![V::Some], 0);
        }
        let lie: Vec<usize> = all.iter().map(|s| r.field(FIELD << 24 | s.field, 0)).collect();
        let now: Vec<i64> = lie.iter().map(|&c| if let V::Int(n) = r.cells[c] { n } else { 0 }).collect();
        if let Some((k, v)) = set {
            let c = r.field(FIELD << 24 | all[k].field, 0);
            r.cells[c] = V::Int(v);
        }
        let _ = r.run(start, vec![V::Some; count + 1], 0);
        (r.handed, now, r.others)
    };
    let (usual, now, others) = first(None, None);
    let mut told: BTreeMap<String, [bool; 2]> = BTreeMap::new();
    let mut tell = |l: &[Handed]| {
        for h in l.iter().filter(|h| h.how == "AddAssetsFolder") {
            let t = told.entry(h.what.to_lowercase() + "/").or_default();
            (t[0], t[1]) = (t[0] || h.mode != 1, t[1] || h.mode > 0);
        }
    };
    tell(&usual);
    // (a folder once, where it comes last; files one by one are for others)
    let tidy = |l: &[Handed]| {
        let mut out: Vec<String> = Vec::new();
        for h in l.iter().filter(|h| !h.what.is_empty() && !h.what.rsplit('/').next().is_some_and(|n| n.ends_with(".yaml") || n.ends_with(".yml") || n.ends_with(".json"))) {
            out.retain(|o| !o.eq_ignore_ascii_case(&h.what));
            out.push(h.what.clone());
        }
        out
    };
    let usual = tidy(&usual);
    let less = |a: &[String], b: &[String]| a.iter().filter(|x| !b.iter().any(|y| y.eq_ignore_ascii_case(x))).map(|x| x.to_lowercase() + "/").collect::<Vec<_>>();
    let mut out: Vec<(usize, Step)> = Vec::new();
    let mut asked: HashSet<String> = HashSet::new();
    // (another mod is one more thing to say yes or no to)
    let others: Vec<(&str, Setting)> = others
        .iter()
        .map(|o| {
            let name = MODS.iter().find(|m| m.0 == o).map_or(o.as_str(), |m| m.1);
            (o.as_str(), Setting { field: 0, name: format!("Together with {name}"), group: String::new(), values: Vec::new() })
        })
        .collect();
    for (k, (other, s)) in all.iter().map(|s| (None, s)).chain(others.iter().map(|(o, s)| (Some(*o), s))).enumerate() {
        let values: Vec<(i64, String)> = if s.values.is_empty() { vec![(1, "On".into()), (0, "Off".into())] } else { s.values.clone() };
        let usually = now.get(k).copied().unwrap_or(0);
        let runs: Vec<Vec<String>> = values
            .iter()
            .map(|(v, _)| {
                if *v == usually {
                    return usual.clone();
                }
                let l = if other.is_some() { first(None, other).0 } else { first(Some((k, *v)), None).0 };
                tell(&l);
                tidy(&l)
            })
            .collect();
        // of each value what not all of them have
        let own: Vec<Vec<String>> = runs.iter().map(|r| r.iter().filter(|x| !runs.iter().all(|o| o.iter().any(|y| y.eq_ignore_ascii_case(x)))).map(|x| x.to_lowercase() + "/").collect()).collect();
        let real = own.iter().filter(|o| !o.is_empty()).count();
        if real == 0 {
            continue;
        }
        asked.extend(own.iter().flatten().cloned());
        let place = |i: usize| own[i].first().and_then(|f| runs[i].iter().position(|x| x.len() + 1 == f.len() && f.starts_with(&x.to_lowercase()))).unwrap_or(usize::MAX);
        for (i, (v, name)) in values.iter().enumerate().filter(|(i, _)| !own[*i].is_empty()) {
            let (on, folders) = (*v == usually, own[i].clone());
            let yes = ["on", "enabled", "enable", "yes", "true"].contains(&name.to_lowercase().as_str());
            let step = if real == values.len() {
                Step::Of { group: s.name.clone(), name: name.clone(), first: on, folders }
            } else if real == 1 && yes {
                Step::More { group: s.group.clone(), name: s.name.clone(), on, folders, alone: true }
            } else if real == 1 {
                Step::More { group: s.group.clone(), name: format!("{}: {name}", s.name), on, folders, alone: true }
            } else {
                Step::More { group: s.name.clone(), name: name.clone(), on, folders, alone: false }
            };
            out.push((place(i), step));
        }
    }
    for (i, f) in less(&usual, &[]).into_iter().enumerate().filter(|f| !asked.contains(&f.1)) {
        out.push((i, Step::With(f)));
    }
    out.sort_by_key(|x| x.0);
    let mut out: Vec<Step> = out.into_iter().map(|x| x.1).collect();
    out.extend(told.into_iter().map(|(folder, t)| Step::Scripts { folder, main: t[0], second: t[1] }));
    (!out.is_empty()).then_some(out)
}

#[cfg(test)]
mod tests {
    use super::super::net::Made;
    use super::*;

    /// A program that asks for less fog (yes at first) and for one of three kinds (the third at first), looks for another mod, and has a folder of scripts.
    fn program() -> Vec<u8> {
        let mut m = Made::new();
        let op = |op: u8, token: u32| [&[op][..], &token.to_le_bytes()].concat();
        let types: Vec<usize> = ["IModLoaderV2", "IUnrealEssentials", "Path", "DisplayNameAttribute", "CategoryAttribute", "IAtlusAssets", "Enumerable"]
            .iter()
            .map(|n| {
                let n = m.name(n);
                m.row(TYPE_REF, &[0, n, 0]) as usize & 0xFF
            })
            .collect();
        let member = |m: &mut Made, of: usize, name: &str, sig: &[u8]| {
            let (n, s) = (m.name(name), m.blob(sig));
            m.row(MEMBER, &[types[of] << 3 | 1, n, s])
        };
        let own = member(&mut m, 0, "GetDirectoryForModId", &[0x20, 1, 0x0E, 0x0E]);
        let add = member(&mut m, 1, "AddFromFolder", &[0x20, 1, 0x01, 0x0E]);
        let join = member(&mut m, 2, "Combine", &[0, 2, 0x0E, 0x0E, 0x0E]);
        let shown = member(&mut m, 3, ".ctor", &[0x20, 1, 0x01, 0x0E]);
        let group = member(&mut m, 4, ".ctor", &[0x20, 1, 0x01, 0x0E]);
        let scripts = member(&mut m, 5, "AddAssetsFolder", &[0x20, 2, 0x01, 0x0E, 0x08]);
        let holds = member(&mut m, 6, "Contains", &[0x10, 1, 2, 0x02, 0x1C, 0x1E, 0]);
        // the fields of the three types, in their order
        for (n, sig) in [("_c", &[6, 0x1C][..]), ("<Fog>k__BackingField", &[6, 2]), ("<WhichKind>k__BackingField", &[6, 0x11, 4 << 2]), ("value__", &[6, 8]), ("First", &[6, 0x11, 4 << 2]), ("Second", &[6, 0x11, 4 << 2]), ("Third", &[6, 0x11, 4 << 2])] {
            let (n, s) = (m.name(n), m.blob(sig));
            m.row(FIELD, &[0, n, s]);
        }
        for (v, f) in [(0, 5), (1, 6), (2, 7)] {
            let b = m.blob(&[v, 0, 0, 0]);
            m.row(CONSTANT, &[8, f << 2, b]);
        }
        let field = |i: u32| 0x0400_0000 | i;
        let method = |i: u32| 0x0600_0000 | i;
        let ask = |i: u32| [vec![2], op(0x7B, field(1)), op(0x28, method(i))].concat();
        let give = |m: &mut Made, folder: &str, by: &[u8]| {
            let t = m.text(folder);
            [vec![0x14, 0x14, 0x14], op(0x6F, own), op(0x72, t), op(0x28, join), by.to_vec()].concat()
        };
        let fog = give(&mut m, "Config\\Fog", &op(0x6F, add));
        let (first, third) = (give(&mut m, "Kinds/First", &op(0x6F, add)), give(&mut m, "Kinds/Third", &op(0x6F, add)));
        let (her, him) = (give(&mut m, "FEMALE", &op(0x6F, add)), give(&mut m, "MALE", &op(0x6F, add)));
        let told = give(&mut m, "Reap", &[vec![0x18], op(0x6F, scripts)].concat());
        let femc = m.text("p3rpc.femc");
        let mut code = [vec![2, 3], op(0x7D, field(1))].concat();
        code.extend([ask(3), vec![0x2C, fog.len() as u8], fog].concat());
        // one way for each kind: the first, nothing, the third
        let end = (first.len() + 2 + third.len()) as u32;
        code.extend([ask(4), vec![0x45, 3, 0, 0, 0], [2, end + 2, first.len() as u32 + 4].map(u32::to_le_bytes).concat(), vec![0x2B, end as u8], first, vec![0x2B, third.len() as u8], third].concat());
        code.extend([vec![0x14], op(0x72, femc), op(0x28, holds), vec![0x2C, her.len() as u8 + 2], her, vec![0x2B, him.len() as u8], him, told, vec![0x2A]].concat());
        let all = [(".ctor", &[0x20, 1, 1, 0x1C][..], code), (".ctor", &[0x20, 0, 1], [vec![2, 0x17], op(0x7D, field(2)), vec![2, 0x18], op(0x7D, field(3)), vec![0x2A]].concat()), ("get_Fog", &[0x20, 0, 2], [vec![2], op(0x7B, field(2)), vec![0x2A]].concat()), ("get_WhichKind", &[0x20, 0, 0x11, 4 << 2], [vec![2], op(0x7B, field(3)), vec![0x2A]].concat())];
        for (n, sig, code) in all {
            let (at, n, s) = (m.steps(&code), m.name(n), m.blob(sig));
            m.row(METHOD, &[at, 0, 0, n, s, 1]);
        }
        for (n, f, k) in [("<Module>", 1, 1), ("Mod", 1, 1), ("Config", 2, 2), ("Kind", 4, 5)] {
            let n = m.name(n);
            m.row(TYPE, &[0, n, 0, 0, f, k]);
        }
        m.row(OWNS, &[3, 1]);
        for n in ["Fog", "WhichKind"] {
            let (n, s) = (m.name(n), m.blob(&[0x28, 0, 2]));
            m.row(PROPERTY, &[0, n, s]);
        }
        for (by, what) in [(shown, "Less fog"), (group, "Look")] {
            let b = m.blob(&[&[1, 0, what.len() as u8][..], what.as_bytes(), &[0, 0]].concat());
            m.row(SAID, &[1 << 5 | 9, (by as usize & 0xFF) << 3 | 3, b]);
        }
        m.whole()
    }

    #[test]
    fn a_program_is_asked_what_it_asks() {
        let lines = |there: bool| steps(&program(), &|_| there).unwrap().iter().map(|s| s.to_string()).collect::<Vec<_>>();
        let want = [
            "any | Look | Less fog | on | config/fog",
            "more | Which Kind | First | off | kinds/first",
            "more | Which Kind | Third | on | kinds/third",
            "of | Together with FemC Reloaded | On | off | female",
            "of | Together with FemC Reloaded | Off | on | male",
            "with | reap",
            "scripts | reap | both",
        ];
        for there in [false, true] {
            let mut got = lines(there);
            got.sort_unstable();
            let mut want = want.to_vec();
            want.sort_unstable();
            assert_eq!(got, want);
        }
    }

    #[test]
    fn nothing_breaks_on_what_is_broken() {
        let b = program();
        for n in 0..b.len() {
            let _ = steps(&b[..n], &|_| true);
            for v in [0, 0x7F, 0xFF] {
                let mut c = b.clone();
                c[n] = v;
                let _ = steps(&c, &|_| true);
            }
        }
        assert!(steps(b"", &|_| true).is_none() && steps(&[0xFF; 4096], &|_| true).is_none());
    }

    #[test]
    fn names_get_their_spaces() {
        for (a, b) in [("ArmbandUniform1", "Armband Uniform 1"), ("EnemyAmbush", "Enemy Ambush"), ("UISwap", "UI Swap"), ("P3P", "P3P"), ("Gekkoukan_High_Uniform", "Gekkoukan High Uniform"), ("none", "none")] {
            assert_eq!(spaced(a), b);
        }
    }
}
