//! The colours a mod's program has for the interface: the first values of its settings, read out of the program (.NET) in the user's own download.
//! names.txt beside this says which of the game's colours each of its names stands for, fields.txt which field of the game's tables.

use std::collections::{BTreeMap, HashMap, HashSet};
use std::fmt::Write;

use super::net::{FIELD, Net, byte, long};

/// A number the code puts there, and how long that takes.
fn number(b: &[u8], at: usize) -> Option<(i64, usize)> {
    Some(match byte(b, at)? {
        op @ 0x15..=0x1E => (op as i64 - 0x16, 1),
        0x1F => (byte(b, at + 1)? as u8 as i8 as i64, 2),
        0x20 => (long(b, at + 1)? as u32 as i32 as i64, 5),
        _ => return None,
    })
}

/// Every setting that is made with four numbers of a byte each, by its name: red, green, blue, alpha.
pub fn values(dll: &[u8]) -> Option<BTreeMap<String, [u8; 4]>> {
    let net = Net::of(dll)?;
    let mut out = BTreeMap::new();
    let mut makers: HashMap<usize, Vec<(String, [u8; 4])>> = HashMap::new();
    for start in (0..dll.len()).filter(|&i| dll[i] == 0x02) {
        let one = || {
            let (mut at, mut c) = (start + 1, [0; 4]);
            for v in &mut c {
                let (n, long) = number(dll, at)?;
                *v = u8::try_from(n).ok()?;
                at += long;
            }
            // this one's new object of four, into the field
            if byte(dll, at)? != 0x73 || byte(dll, at + 5)? != 0x7D || byte(dll, at + 9)? != 0x04 {
                return None;
            }
            let name = net.name(FIELD, long(dll, at + 6)? & 0xFF_FFFF, 1)?;
            Some((long(dll, at + 1)?, name.strip_prefix('<').and_then(|n| n.split_once('>')).map_or(name, |n| n.0).to_string(), c))
        };
        if let Some((maker, name, c)) = one() {
            makers.entry(maker).or_default().push((name, c));
        }
    }
    for (name, c) in makers.into_values().max_by_key(Vec::len)? {
        out.entry(name).or_insert(c);
    }
    Some(out)
}

/// What a mod's program does with its colours: colours.txt, the game's colour and the mod's (whatever else is blue turns pink), and lines for objects.txt, colours that lie in the game's own tables.
#[derive(Clone, Debug, PartialEq)]
pub struct Colours {
    pub list: String,
    pub objects: String,
}

/// Whether the port's rule for what is blue takes this one (o2n_tint in the runtime): from cyan to violet, and not grey.
fn turns(c: &[u8; 4]) -> bool {
    let [r, g, b] = [c[0], c[1], c[2]].map(|v| f32::from(v) / 255.0);
    let (most, d) = (r.max(g).max(b), r.max(g).max(b) - r.min(g).min(b));
    if b < r || most != g.max(b) || d < 0.06 * most || d <= 0.0 {
        return false;
    }
    let hue = if most == b { 240.0 + 60.0 * (r - g) / d } else { 120.0 + 60.0 * (b - r) / d };
    (160.0..=262.0).contains(&hue)
}

/// Of the mod whose program is `dll`. None: it has none of the names.
pub fn colours(dll: &[u8]) -> Option<Colours> {
    let have = values(dll)?;
    let mut out = Colours { list: String::from("colours 1\nrule\t1\n"), objects: String::new() };
    let (mut done, mut stays) = (HashSet::new(), Vec::new());
    for l in include_str!("names.txt").lines().filter(|l| !l.starts_with('#')) {
        let mut p = l.split_whitespace();
        let Some(n) = p.next() else { continue };
        if n == "=" {
            stays = p.collect();
            continue;
        }
        let Some(c) = have.get(n) else { continue };
        for was in p {
            let (was, only) = was.strip_suffix('*').map_or((was, ""), |w| (w, "\tmenu"));
            if done.insert(was.to_string()) {
                let _ = writeln!(out.list, "{was}\t{:02X}{:02X}{:02X}{only}", c[0], c[1], c[2]);
            }
        }
    }
    if !done.is_empty() {
        // the port turns whatever is blue and in no line, and a blue of hers is meant
        let hers = have.values().filter(|c| turns(c)).map(|c| format!("{:02X}{:02X}{:02X}", c[0], c[1], c[2]));
        for c in stays.iter().map(|c| c.to_string()).chain(hers) {
            if done.insert(c.clone()) {
                let _ = writeln!(out.list, "{c}\t{c}");
            }
        }
    }
    for l in include_str!("fields.txt").lines().filter(|l| !l.starts_with('#')) {
        let p: Vec<&str> = l.split_whitespace().collect();
        let [thing, way, form, name] = p[..] else { continue };
        let Some(c) = have.get(name) else { continue };
        for (part, v) in ["R", "G", "B"].iter().zip(c) {
            // her program divides by 256
            let v = if form == "bytes" { v.to_string() } else { format!("{:.6}", f32::from(*v) / 256.0) };
            let _ = writeln!(out.objects, "-\t{thing}\tDataTable\t{way}/{part}\t{v}");
        }
    }
    (!done.is_empty() || !out.objects.is_empty()).then_some(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A program with nothing in it but fields and the code that fills them.
    fn program(settings: &[(&str, [u8; 4])], wide: bool) -> Vec<u8> {
        let mut names = vec![0];
        let mut rows = Vec::new();
        let mut code = vec![0x2A];
        for (i, (n, c)) in settings.iter().enumerate() {
            rows.extend([1, 0]);
            rows.extend(&(names.len() as u32).to_le_bytes()[..if wide { 4 } else { 2 }]);
            rows.extend([0, 0]);
            names.extend(format!("<{n}>k__BackingField\0").bytes());
            code.push(0x02);
            for &v in c {
                match v {
                    0..=8 => code.push(0x16 + v),
                    9..=127 => code.extend([0x1F, v]),
                    _ => code.extend([0x20, v, 0, 0, 0]),
                }
            }
            code.extend([0x73, 7, 0, 0, 0x06, 0x7D]);
            code.extend(&(i as u32 + 1 | 0x0400_0000).to_le_bytes());
        }
        names.resize(names.len().next_multiple_of(4), 0);
        let mut t = vec![0, 0, 0, 0, 2, 0, u8::from(wide), 1];
        t.extend((1u64 | 1 << 2 | 1 << 4).to_le_bytes());
        t.extend(0u64.to_le_bytes());
        for n in [1, 2, settings.len() as u32] {
            t.extend(n.to_le_bytes());
        }
        let text = if wide { 4 } else { 2 };
        t.resize(t.len() + 2 + text + 6 + 2 * (4 + 2 * text + 6), 0);
        t.extend(rows);
        t.resize(t.len().next_multiple_of(4), 0);
        let mut meta = b"BSJB\x01\0\x01\0\0\0\0\0\x0c\0\0\0v4.0.30319\0\0\0\0\x02\0".to_vec();
        let head = meta.len() + 12 + 20;
        for (n, from, long) in [(&b"#~\0\0"[..], head, t.len()), (b"#Strings\0\0\0\0", head + t.len(), names.len())] {
            meta.extend((from as u32).to_le_bytes());
            meta.extend((long as u32).to_le_bytes());
            meta.extend(n);
        }
        meta.extend(t);
        meta.extend(names);
        let mut b = vec![0; 0x200];
        let put = |b: &mut Vec<u8>, at: usize, v: u32| b[at..at + 4].copy_from_slice(&v.to_le_bytes());
        put(&mut b, 0x3C, 0x80);
        b[0x80..0x84].copy_from_slice(b"PE\0\0");
        b[0x86] = 1;
        b[0x94] = 224;
        b[0x98..0x9A].copy_from_slice(&[0x0B, 0x01]);
        put(&mut b, 0x98 + 96 + 112, 0x2000);
        let s = 0x98 + 224;
        put(&mut b, s + 12, 0x2000);
        put(&mut b, s + 16, 0x100000);
        put(&mut b, s + 20, 0x200);
        b.resize(0x200 + 72, 0);
        put(&mut b, 0x208, 0x2000 + 72 + code.len() as u32);
        b.extend(code);
        b.extend(meta);
        b
    }

    #[test]
    fn the_settings_of_a_program() {
        let s = [("TextBoxSpeakerName", [0xFF, 0xE6, 0xBF, 0xFF]), ("Nobody", [1, 8, 9, 127]), ("CampColorTransition", [128, 0, 255, 0])];
        for wide in [false, true] {
            let b = program(&s, wide);
            let v = values(&b).unwrap();
            assert_eq!(v.len(), 3);
            for (n, c) in s {
                assert_eq!(v[n], c);
            }
            let t = colours(&b).unwrap();
            assert!(t.list.starts_with("colours 1\nrule\t1\n") && t.list.contains("08EFEC\tFFE6BF\n"), "{t:?}");
            assert_eq!(t.objects, "");
        }
        assert!(colours(&program(&s[1..2], false)).is_none());
        let t = colours(&program(&[("CampHighColor", [0xFF, 0x9B, 0xCE, 0xFF]), ("EditRootFillColor", [0xE5, 0x5E, 0x84, 0xFF])], false)).unwrap();
        assert!(t.objects.starts_with("-\tDT_CampParamCommon\tDataTable\t#NewRow/AoItaColorHigh/R\t255\n-\tDT_CampParamCommon\tDataTable\t#NewRow/AoItaColorHigh/G\t155\n"), "{t:?}");
        assert!(t.objects.contains("#NewRow/Edit_Root_FillColor/R\t0.894531\n"), "{t:?}");
        // her own blue stays, the red mark is the menu's alone
        let t = colours(&program(&[("CampRootHighlightedColor1", [0, 0xF9, 0xFF, 0xFF]), ("CampHighlightedLowerColor", [0, 0xD8, 0xFF, 0xFF]), ("MailIconColor", [0xFF, 0, 0x50, 0xFF])], false)).unwrap();
        assert!(["FF0000\t00F9FF\tmenu\n", "EE0000\t00D8FF\n", "\n00F9FF\t00F9FF\n", "\n00D8FF\t00D8FF\n", "\n3FBDF2\t3FBDF2\n"].iter().all(|l| t.list.contains(l)) && !t.list.contains("FF0050"), "{t:?}");
    }

    #[test]
    fn nothing_breaks_on_what_is_broken() {
        let b = program(&[("TextBoxSpeakerName", [255, 230, 191, 255]), ("CampColorTransition", [128, 0, 255, 0])], false);
        for n in 0..b.len() {
            let _ = colours(&b[..n]);
            for v in [0, 0x7F, 0xFF] {
                let mut c = b.clone();
                c[n] = v;
                let _ = colours(&c);
            }
        }
        assert!(colours(b"").is_none() && colours(&[0xFF; 4096]).is_none());
    }

    #[test]
    fn the_names_are_whole() {
        let mut seen = HashSet::new();
        for l in include_str!("names.txt").lines().filter(|l| !l.starts_with('#')) {
            let p: Vec<&str> = l.split_whitespace().collect();
            assert!(p.len() > 1, "{l}");
            for c in &p[1..] {
                let c = &c.trim_end_matches('*');
                assert!(c.len() == 6 && c.bytes().all(|b| b.is_ascii_digit() || (b'A'..=b'F').contains(&b)) && seen.insert(*c), "{l}");
            }
        }
        assert!(seen.len() <= 160, "the port takes 192, hers come on top");
        for l in include_str!("fields.txt").lines().filter(|l| !l.starts_with('#')) {
            let p: Vec<&str> = l.split_whitespace().collect();
            assert!(p.len() == 4 && ["bytes", "parts"].contains(&p[2]), "{l}");
        }
    }
}
