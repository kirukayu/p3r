//! One package as the engine's last step has written it: its names, what is in it, and the few changes that are made to one here.

use std::collections::HashSet;

use super::pack::{Head, city64, class, known, number_of, wide};
use crate::{u32_at, u64_at};

/// The first numbers of a package: where its names lie and how long they are, their numbers, what it needs, what is in it.
fn part(b: &[u8], k: usize) -> usize {
    u32_at(b, 24 + 4 * k) as usize
}
const NAMES: usize = 0;
const NAMES_LONG: usize = 1;
const HASHES: usize = 2;
const IMPORTS: usize = 4;
const EXPORTS: usize = 5;
const BUNDLES: usize = 6;
const GRAPH: usize = 7;
const GRAPH_LONG: usize = 8;
/// One line for each thing in it.
const LINE: usize = 72;

/// Where the things themselves begin.
pub fn body(b: &[u8]) -> usize {
    part(b, GRAPH) + part(b, GRAPH_LONG)
}

pub fn exports(b: &[u8]) -> usize {
    (part(b, BUNDLES) - part(b, EXPORTS)) / LINE
}

/// Where the line of its nth thing is.
pub fn export(b: &[u8], n: usize) -> usize {
    part(b, EXPORTS) + LINE * n
}

pub fn names(b: &[u8]) -> Option<Vec<String>> {
    let (from, long, hashes, imports) = (part(b, NAMES), part(b, NAMES_LONG), part(b, HASHES), part(b, IMPORTS));
    if b.len() < 64 || !(from + long <= hashes && hashes + 8 <= imports && imports <= part(b, EXPORTS) && part(b, EXPORTS) <= part(b, BUNDLES) && part(b, BUNDLES) <= b.len()) {
        return None;
    }
    let mut list = Vec::new();
    let mut o = from;
    while o < from + long {
        let h = u16::from_be_bytes(b.get(o..o + 2)?.try_into().ok()?);
        o += 2;
        let (n, two) = ((h & 0x7FFF) as usize, h >> 15 == 1);
        let s = if two {
            o += o & 1;
            let s: Vec<u16> = b.get(o..o + 2 * n)?.chunks(2).map(|c| u16::from_le_bytes([c[0], c[1]])).collect();
            o += 2 * n;
            String::from_utf16(&s).ok()?
        } else {
            o += n;
            b.get(o - n..o)?.iter().map(|&c| c as char).collect()
        };
        list.push(s);
    }
    Some(list)
}

/// The same package with other names in the same places, and how much farther on everything behind them lies.
fn relabel(b: &[u8], list: &[String]) -> (Vec<u8>, i64) {
    let (hashes_at, rest) = (part(b, HASHES), part(b, IMPORTS));
    let (mut text, mut hashes) = (Vec::new(), b[hashes_at..hashes_at + 8].to_vec());
    for s in list {
        if s.is_ascii() {
            text.extend((s.len() as u16).to_be_bytes());
            text.extend(s.as_bytes());
            hashes.extend(city64(s.to_ascii_lowercase().as_bytes()).to_le_bytes());
        } else {
            let w = wide(s);
            text.extend((w.len() as u16 / 2 | 0x8000).to_be_bytes());
            text.resize(text.len().next_multiple_of(2), 0);
            text.extend(&w);
            hashes.extend(city64(&wide(&s.to_lowercase())).to_le_bytes());
        }
    }
    let mut out = b[..64].to_vec();
    out.extend(&text);
    out.resize(out.len().next_multiple_of(8), 0);
    let new = [64, text.len(), out.len(), hashes.len(), out.len() + hashes.len()];
    out.extend(&hashes);
    let on = new[4] as i64 - rest as i64;
    for (k, n) in new.iter().enumerate() {
        out[24 + 4 * k..28 + 4 * k].copy_from_slice(&(*n as u32).to_le_bytes());
    }
    for k in EXPORTS..=GRAPH {
        out[24 + 4 * k..28 + 4 * k].copy_from_slice(&((part(b, k) as i64 + on) as u32).to_le_bytes());
    }
    out.extend(&b[rest..]);
    (out, on)
}

/// The same package with other names for these: flags that only a program of the PC knows, as ones the game has and nobody uses. None: it has none of them.
pub fn renamed(b: &[u8], all: &[(String, String)]) -> Option<Vec<u8>> {
    let mut list = names(b)?;
    let mut any = false;
    for n in &mut list {
        // ("EFlag::NAME" is one, too)
        let Some((_, to)) = all.iter().find(|(from, _)| n.strip_suffix(from.as_str()).is_some_and(|r| r.is_empty() || r.ends_with("::"))) else { continue };
        let top = n.rfind("::").map_or(0, |i| i + 2);
        *n = format!("{}{to}", &n[..top]);
        any = true;
    }
    any.then(|| relabel(b, &list).0)
}

/// The languages of the game. Each has a folder of its own, and in it what stands in for things outside.
const LANGUAGES: [&str; 13] = ["de", "en", "es", "fr", "it", "ja", "ko", "pl", "pt", "ru", "tr", "zh-hans", "zh-hant"];

/// Some tools write down a thing that is needed and beside it the same in every language. They all answer to the number of the thing itself, and the game
/// would show whichever came last. It puts in the one for its language by itself: only the thing itself is left.
pub fn one_language(b: &[u8], needs: &mut Vec<u64>) {
    let number = |s: &str| u64::from_le_bytes(number_of(s));
    let mut stems: Vec<String> = names(b).unwrap_or_default().iter().filter_map(|n| n.to_lowercase().strip_prefix("/game/").map(String::from)).collect();
    stems.retain(|s| !s.starts_with("l10n/") && needs.contains(&number(s)));
    if stems.len() < needs.len() {
        let others: HashSet<u64> = stems.iter().flat_map(|s| LANGUAGES.iter().map(move |l| number(&format!("l10n/{l}/{s}")))).collect();
        needs.retain(|n| !others.contains(n));
    }
}

/// The same package with another in the place of one that it needs.
pub fn instead(b: &mut [u8], from: &str, to: &str) {
    let thing = |p: &str| known(&format!("/Game/{p}/{}", p.rsplit('/').next().unwrap_or(p)));
    let (was, is) = (thing(from), thing(to));
    for at in (part(b, IMPORTS)..part(b, EXPORTS)).step_by(8) {
        if u64_at(b, at) == was {
            b[at..at + 8].copy_from_slice(&is.to_le_bytes());
        }
    }
    let (was, is) = (number_of(from), number_of(to));
    let mut o = part(b, GRAPH) + 4;
    for _ in 0..u32_at(b, part(b, GRAPH)) {
        if b[o..o + 8] == was {
            b[o..o + 8].copy_from_slice(&is);
        }
        o += 12 + 8 * u32_at(b, o + 8) as usize;
    }
}

/// A material brings its shaders along, and those of a mod are made for the graphics of a PC: here it would be a grey nothing in the place of the game's own.
/// So is a variant of one that has shaders of its own.
pub fn only_pc(b: &[u8]) -> bool {
    if Head::read(b).is_err() {
        return false;
    }
    let (material, variant) = (class("/Script/Engine/Material"), class("/Script/Engine/MaterialInstanceConstant"));
    (0..exports(b)).any(|n| {
        let c = u64_at(b, export(b, n) + 32);
        c == material || c == variant && names(b).is_some_and(|l| l.iter().any(|s| s == "bHasStaticPermutationResource"))
    })
}

/// The numbers and colours such a material was made with, by their names: most of them differ from the game's in these alone, and the port can feed them to the
/// game's own of the same name.
pub fn values(b: &[u8]) -> Vec<(String, Vec<f32>)> {
    let kinds = [class("/Script/Engine/Material"), class("/Script/Engine/MaterialInstanceConstant")];
    let (Some(names), count) = (names(b), exports(b)) else { return Vec::new() };
    let names: Vec<&str> = names.iter().map(String::as_str).collect();
    // one thing lies behind the other, and each says where it did before the engine's last step
    let at = |n: usize| u64_at(b, export(b, n));
    let first = (0..count).map(at).min().unwrap_or(0);
    let own = (0..count).find(|&n| kinds.contains(&u64_at(b, export(b, n) + 32)));
    let data = own.and_then(|n| b.get(body(b)..)?.get((at(n) - first) as usize..));
    let mut all = data.and_then(|d| super::mat::values(&names, d)).unwrap_or_default();
    // (what the editor marks things with)
    all.retain(|v| !v.0.eq_ignore_ascii_case("SelectionColor") && !v.0.contains(['\t', '\r', '\n']));
    all
}

/// The unpacked kind of picture, four bytes a point: the package again, with what `make` gives in its place. It gets the width, the height and the points, and
/// gives the kind's name and the pictures, the largest first: width, height, bytes.
pub fn picture(b: &[u8], make: &dyn Fn(usize, usize, &[u8], bool) -> Option<(&'static str, Vec<(usize, usize, Vec<u8>)>)>) -> Option<Vec<u8>> {
    const RAW: &str = "PF_B8G8R8A8";
    if Head::read(b).is_err() || exports(b) != 1 || u64_at(b, export(b, 0) + 32) != class("/Script/Engine/Texture2D") {
        return None;
    }
    let from = body(b);
    let mark: Vec<u8> = [&12u32.to_le_bytes()[..], RAW.as_bytes(), &[0]].concat();
    let m = from + memchr::memmem::find(b.get(from..(from + 4096).min(b.len()))?, &mark)?;
    if m < from + 28 {
        return None;
    }
    // before it: the kind's name, where all this ends, width, height, how many pictures; behind it: how many are left out, how many follow
    let old = names(b)?;
    let k = u32_at(b, m - 28) as usize;
    let (w, h, layers) = (u32_at(b, m - 12) as usize, u32_at(b, m - 8) as usize, u32_at(b, m - 4));
    let o = m + mark.len();
    let head = b.get(o..o + 32)?;
    let n = u32_at(head, 16) as usize;
    let inline = u32_at(head, 12) & 0x40 != 0;
    if old.get(k)? != RAW || layers != 1 || [u32_at(head, 0), u32_at(head, 4), u32_at(head, 8)] != [0, 1, 1] || !inline || w * h == 0 || Some(n) != w.checked_mul(h)?.checked_mul(4) {
        return None;
    }
    let data = o + 32;
    let points = b.get(data..data + n)?;
    let end = data + n + 12;
    if b.len() < end + 4 || [u32_at(b, end - 12) as usize, u32_at(b, end - 8) as usize, u32_at(b, end - 4) as usize] != [w, h, 1] {
        return None;
    }
    // (a picture of colours unless it says that it is not)
    let (kind, all) = make(w, h, points, !old.iter().any(|s| s == "SRGB"))?;
    let mut list = old.clone();
    list[k] = kind.to_string();
    let (new, on) = relabel(b, &list);
    let at = |i: usize| (i as i64 + on) as usize;
    let mut out = new[..at(m)].to_vec();
    out.extend((kind.len() as u32 + 1).to_le_bytes());
    out.extend(kind.as_bytes());
    out.push(0);
    out.extend([0u32, all.len() as u32].iter().flat_map(|v| v.to_le_bytes()));
    for (w, h, d) in &all {
        out.extend(1u32.to_le_bytes());
        out.extend(&head[12..16]);
        out.extend([d.len() as u32, d.len() as u32].iter().flat_map(|v| v.to_le_bytes()));
        out.extend(&head[24..32]);
        out.extend(d);
        out.extend([*w as u32, *h as u32, 1].iter().flat_map(|v| v.to_le_bytes()));
    }
    out.extend(&new[at(end)..]);
    // where all this ends, and how long the thing is
    let more = out.len() as i64 - new.len() as i64;
    let skip = at(m) - 20;
    let v = (u64_at(&out, skip) as i64 + more) as u64;
    out[skip..skip + 8].copy_from_slice(&v.to_le_bytes());
    let e = export(&out, 0) + 8;
    let v = (u64_at(&out, e) as i64 + more) as u64;
    out[e..e + 8].copy_from_slice(&v.to_le_bytes());
    Some(out)
}
