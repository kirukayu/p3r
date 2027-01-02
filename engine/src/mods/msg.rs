//! The game's texts (BMD), made out of what mods bring: whole files in the form that the community's tools write them in (*.msg).
//!
//!   [msg NAME [Speaker]]            a window; a number instead of the speaker: one that the script names
//!   text[n]more text[uf 1 2 3][e]   n: a new line; f, uf: a mark of the game with its numbers; x: a byte; e: the end of a page
//!   [sel NAME top]                  a choice, each page one of its lines
//!
//! The file: a head of 32 bytes, a list of windows, the speakers, the windows, the speakers' names, and a table of all places in it that hold an address. Numbers with the high byte first, letters in UTF-8.

const TEXT_MOST: usize = 8 << 20;
const HEAD: usize = 32;
const NAME: usize = 24;

/// The texts as the game has them.
pub fn texts(text: &str) -> Result<Vec<u8>, String> {
    if text.len() > TEXT_MOST {
        return Err("the file is too long".into());
    }
    let mut r = Reader { b: text.strip_prefix('\u{FEFF}').unwrap_or(text), at: 0 };
    let mut all: Vec<Window> = Vec::new();
    while r.to_mark()? {
        let from = r.at;
        all.push(r.window().map_err(|e| format!("line {}: {e}", text[..from.min(text.len())].bytes().filter(|&c| c == b'\n').count() + 1))?);
        if all.len() > 0xFFFF {
            return Err("too many texts".into());
        }
    }
    if all.is_empty() {
        return Err("no texts in it".into());
    }
    file(&all)
}

struct Window {
    name: String,
    /// The speaker: nobody, one with a name, one the script sets.
    speaker: Speaker,
    /// A choice: how it stands.
    choice: Option<u16>,
    pages: Vec<Vec<u8>>,
    end: bool,
}

enum Speaker {
    Nobody,
    Named(Vec<u8>, bool),
    Set(u16),
}

struct Reader<'a> {
    b: &'a str,
    at: usize,
}

impl<'a> Reader<'a> {
    fn rest(&self) -> &'a str {
        &self.b[self.at..]
    }

    /// Text between the windows is nothing. False: there is no further one.
    fn to_mark(&mut self) -> Result<bool, String> {
        while let Some(c) = self.rest().chars().next() {
            match c {
                '[' => return Ok(true),
                '\\' if self.rest().len() > 1 && self.rest().is_char_boundary(2) => self.at += 2,
                c => self.at += c.len_utf8(),
            }
        }
        Ok(false)
    }

    fn blank(&mut self) {
        let r = self.rest();
        self.at += r.len() - r.trim_start_matches([' ', '\t', '\r', '\n']).len();
    }

    fn take(&mut self, c: char) -> bool {
        self.blank();
        let yes = self.rest().starts_with(c);
        self.at += yes as usize;
        yes
    }

    fn word(&mut self) -> Option<&'a str> {
        self.blank();
        let r = self.rest();
        if let Some(q) = r.strip_prefix("``") {
            let n = q.find("``")?;
            self.at += n + 4;
            return Some(&q[..n]);
        }
        let n = r.find(|c: char| !(c.is_ascii_alphanumeric() || c == '_')).unwrap_or(r.len());
        if n == 0 || r.as_bytes()[0].is_ascii_digit() {
            return None;
        }
        self.at += n;
        Some(&r[..n])
    }

    fn number(&mut self) -> Result<Option<i64>, String> {
        self.blank();
        let r = self.rest();
        let s = r.strip_prefix(['-', '+']).unwrap_or(r);
        let sign = r.len() - s.len();
        let hex = s.starts_with("0x") || s.starts_with("0X");
        let d = if hex { &s[2..] } else { s };
        let n = d.find(|c: char| !(c.is_ascii_digit() || (hex && c.is_ascii_hexdigit()))).unwrap_or(d.len());
        if n == 0 {
            return Ok(None);
        }
        let v = i64::from_str_radix(&d[..n], if hex { 16 } else { 10 }).map_err(|_| "a number is too large")?;
        self.at += sign + 2 * hex as usize + n;
        Ok(Some(if r.starts_with('-') { -v } else { v }))
    }

    fn window(&mut self) -> Result<Window, String> {
        if !self.take('[') {
            return Err("a window is missing".into());
        }
        let kind = self.word().ok_or("a window without a kind")?;
        let choice = match kind {
            "msg" | "dlg" => None,
            "sel" => Some(0),
            _ => return Err(format!("{}: no window", short(kind))),
        };
        let name = self.word().ok_or("a window without a name")?.to_string();
        let mut w = Window { name, speaker: Speaker::Nobody, choice, pages: Vec::new(), end: true };
        let mut share = false;
        let mut said: Option<(Vec<u8>, bool)> = None;
        loop {
            if self.take(']') {
                break;
            }
            if choice.is_none() && self.take('[') {
                let (pages, marks) = self.pages(true)?;
                said = pages.into_iter().next().filter(|p| !p.is_empty()).map(|p| (p, marks));
                continue;
            }
            if choice.is_some()
                && let Some(v) = self.number()?
            {
                w.choice = Some(v as u16);
                continue;
            }
            match self.word() {
                Some("noterm") => w.end = false,
                Some("sharespeaker") => share = true,
                Some("top") if choice.is_some() => w.choice = Some(0),
                Some("bottom") if choice.is_some() => w.choice = Some(1),
                _ => return Err(format!("{}: what stands behind its name", short(&w.name))),
            }
        }
        if let Some((name, marks)) = said {
            let digits = std::str::from_utf8(&name).ok().filter(|_| !marks).and_then(|s| s.trim().parse::<u16>().ok());
            w.speaker = match digits {
                Some(v) => Speaker::Set(v & 0x7FFF),
                None => Speaker::Named(name, !marks || share),
            };
        }
        w.pages = self.pages(false)?.0;
        Ok(w)
    }

    /// Text and marks, up to the next window or, within a head, to its bracket. The pages, and whether there was a mark in them.
    fn pages(&mut self, inside: bool) -> Result<(Vec<Vec<u8>>, bool), String> {
        let mut out = Vec::new();
        let mut page: Option<Vec<u8>> = None;
        let mut marks = false;
        loop {
            let r = self.rest();
            let n = r.char_indices().scan(false, |skip, (i, c)| {
                /* a bracket behind a \ is a letter */
                let stop = !*skip && matches!(c, '[' | ']');
                *skip = !*skip && c == '\\' && r[i + 1..].starts_with(['[', ']']);
                Some((i, stop))
            });
            let n = n.filter(|x| x.1).map(|x| x.0).next().unwrap_or(r.len());
            if n > 0 {
                let t: String = r[..n].chars().filter(|c| !matches!(c, '\r' | '\n')).collect();
                if !t.is_empty() {
                    page.get_or_insert_default().extend(t.replace("\\[", "[").replace("\\]", "]").bytes());
                }
                self.at += n;
            }
            if self.rest().is_empty() {
                if inside {
                    return Err("a bracket is not closed".into());
                }
                break;
            }
            if self.rest().starts_with(']') {
                if !inside {
                    return Err("a bracket that nothing has opened".into());
                }
                self.at += 1;
                break;
            }
            let from = self.at;
            self.at += 1;
            let mark = self.word().ok_or("a mark without a name")?;
            if matches!(mark, "msg" | "sel" | "dlg") && !inside {
                self.at = from;
                break;
            }
            let mut v = Vec::new();
            while !self.take(']') {
                v.push(self.number()?.ok_or_else(|| format!("[{}]: a number is missing", short(mark)))?);
                if v.len() > 64 {
                    return Err(format!("[{}]: too many numbers", short(mark)));
                }
            }
            let (table, no) = match mark.to_ascii_lowercase().as_str() {
                "e" => {
                    out.push(page.take().unwrap_or_default());
                    continue;
                }
                "n" => {
                    page.get_or_insert_default().push(b'\n');
                    continue;
                }
                "x" => {
                    let p = page.get_or_insert_default();
                    for v in v {
                        p.push(u8::try_from(v).map_err(|_| "[x]: no byte")?);
                    }
                    continue;
                }
                "f" | "uf" => {
                    if v.len() < 2 {
                        return Err("[f]: which?".into());
                    }
                    let k = (v[0], v[1]);
                    v.drain(..2);
                    k
                }
                "clr" => (0, 1),
                "w" => (1, 1),
                "vp" => (3, 1),
                "nl" => (4, 1),
                "nf" => (4, 2),
                "bup" => (4, 5),
                "cut" => (4, 17),
                _ => return Err(format!("[{}]: not known", short(mark))),
            };
            marks = true;
            let p = page.get_or_insert_default();
            p.extend([0xFE, 0xF0 | ((v.len() + 1) & 15) as u8, ((table & 7) << 5 | no & 31) as u8]);
            for v in v {
                let v = u16::try_from(v).or(i16::try_from(v).map(|v| v as u16)).map_err(|_| format!("[{}]: a number is too large", short(mark)))?;
                p.extend([(v as u8).wrapping_add(1), ((v >> 8) as u8).wrapping_add(1)]);
            }
        }
        out.extend(page);
        Ok((out, marks))
    }
}

fn short(s: &str) -> String {
    s.chars().take(40).collect()
}

fn file(all: &[Window]) -> Result<Vec<u8>, String> {
    let mut o = vec![0u8; HEAD + 8 * all.len() + 16];
    let mut places = Vec::new(); /* where an address stands */
    let be = |o: &mut Vec<u8>, at: usize, v: usize| -> Result<(), String> {
        o[at..at + 4].copy_from_slice(&u32::try_from(v).map_err(|_| "too much text")?.to_be_bytes());
        Ok(())
    };
    let align = |o: &mut Vec<u8>| o.resize(o.len().next_multiple_of(4), 0);
    let mut speakers: Vec<(Vec<u8>, bool)> = Vec::new();
    let mut first: std::collections::HashMap<&str, (usize, Vec<usize>)> = std::collections::HashMap::new();
    for (i, w) in all.iter().enumerate() {
        be(&mut o, HEAD + 8 * i, w.choice.is_some() as usize)?;
        align(&mut o);
        let at = o.len();
        places.push(HEAD + 8 * i + 4);
        /* of windows of one name the first is shown, with its pages */
        let shown = first.entry(&w.name).or_insert((at - HEAD, Vec::new()));
        be(&mut o, HEAD + 8 * i + 4, shown.0)?;
        let mut name = w.name.as_bytes()[..w.name.len().min(NAME)].to_vec();
        name.resize(NAME, 0);
        o.extend(name);
        let n = u16::try_from(w.pages.len()).map_err(|_| "too many pages")?;
        let mut body = Vec::new();
        let head;
        match w.choice {
            None => {
                let speaker = match &w.speaker {
                    Speaker::Nobody => if n == 0 { 0 } else { 0xFFFF },
                    Speaker::Set(v) => 0x8000 | v,
                    Speaker::Named(name, share) => {
                        let k = speakers.iter().position(|s| *share && s.0 == *name);
                        let k = k.unwrap_or_else(|| {
                            speakers.push((name.clone(), true));
                            speakers.len() - 1
                        });
                        u16::try_from(k).map_err(|_| "too many speakers")?
                    }
                };
                o.extend(n.to_be_bytes());
                o.extend(speaker.to_be_bytes());
                if n == 0 {
                    continue;
                }
                head = 0x1C;
            }
            Some(how) => {
                for v in [0, n, how, 0] {
                    o.extend(v.to_be_bytes());
                }
                head = 0x20;
            }
        }
        let text = at + head + 4 * w.pages.len() + 4;
        for (k, p) in w.pages.iter().enumerate() {
            places.push(o.len());
            if k == shown.1.len() {
                shown.1.push(text - HEAD + body.len());
            }
            o.extend(u32::try_from(shown.1[k]).map_err(|_| "too much text")?.to_be_bytes());
            body.extend(p);
            if w.choice.is_some() {
                body.push(0);
            }
        }
        if w.end {
            body.push(0);
        }
        if w.pages.len() == shown.1.len() {
            shown.1.push((text - HEAD + body.len()).saturating_sub(1)); /* a further page of another one of the name: nothing */
        }
        o.extend(u32::try_from(body.len()).map_err(|_| "too much text")?.to_be_bytes());
        o.extend(body);
    }
    align(&mut o);
    let table = HEAD + 8 * all.len();
    places.push(table);
    let names = o.len();
    be(&mut o, table, names - HEAD)?;
    be(&mut o, table + 4, speakers.len())?;
    o.resize(names + 4 * speakers.len(), 0);
    for (i, s) in speakers.iter().enumerate() {
        places.push(names + 4 * i);
        let at = o.len() - HEAD;
        be(&mut o, names + 4 * i, at)?;
        o.extend(&s.0);
        o.push(0);
    }
    align(&mut o);
    places.sort_unstable();
    let list = steps(&places);
    let at = o.len();
    o.extend(&list);
    o[0] = 7;
    let size = o.len();
    be(&mut o, 4, size)?;
    o[8..12].copy_from_slice(b"1GSM");
    be(&mut o, 16, at)?;
    be(&mut o, 20, list.len())?;
    be(&mut o, 24, all.len())?;
    o[30..32].copy_from_slice(&2u16.to_be_bytes());
    Ok(o)
}

/// How far it is from each address to the next: in half bytes of two, in two bytes when it is far, or how many follow at once.
fn steps(places: &[usize]) -> Vec<u8> {
    let mut out = Vec::new();
    let mut last = HEAD;
    let mut i = 0;
    while i < places.len() {
        let run = (0..places.len() - i).take_while(|&k| places[i + k] == last + 4 * (k + 1)).count();
        if run >= 2 {
            let n = run.min(33);
            out.push(((n - 2) << 3) as u8 | 7);
            last += 4 * n;
            i += n;
            continue;
        }
        let d = places[i] - last;
        if d & 1 == 0 && d >> 1 <= 255 { out.push((d >> 1) as u8) } else { out.extend([(d as u8).wrapping_add(1), (d >> 8) as u8]) }
        last = places[i];
        i += 1;
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    fn be(b: &[u8], at: usize) -> usize {
        u32::from_be_bytes(b[at..at + 4].try_into().unwrap()) as usize
    }

    #[test]
    fn a_file_of_two_windows() {
        let b = texts("[msg FIRST [Aigis]]\n[uf 0 5 65278]Hey![n]You\\[x\\][e]\nSecond page[e]\n\n[sel CHOICE bottom]\nYes[e]\nNo[e]\n[msg THIRD [3]]\nя[e]").unwrap();
        assert_eq!((b[0], be(&b, 4), &b[8..12], be(&b, 24), &b[30..32]), (7, b.len(), &b"1GSM"[..], 3, &[0, 2][..]));
        let w = |i: usize| (be(&b, 32 + 8 * i), 32 + be(&b, 36 + 8 * i));
        let (k, at) = w(0);
        assert_eq!((k, &b[at..at + 6], &b[at + 24..at + 28]), (0, &b"FIRST\0"[..], &[0, 2, 0, 0][..]));
        let page = 32 + be(&b, at + 28);
        assert_eq!(&b[page..page + 16], b"\xFE\xF2\x05\xFF\xFFHey!\nYou[x]");
        let second = 32 + be(&b, at + 32);
        assert_eq!(&b[second..second + 12], b"Second page\0");
        let (k, at) = w(1);
        assert_eq!((k, &b[at + 24..at + 32]), (1, &[0, 0, 0, 2, 0, 1, 0, 0][..]));
        assert_eq!(&b[32 + be(&b, at + 32)..][..7], b"Yes\0No\0");
        let (_, at) = w(2);
        assert_eq!(&b[at + 24..at + 28], &[0, 1, 0x80, 3]);
        assert_eq!(&b[32 + be(&b, at + 28)..][..3], "я\0".as_bytes());
        /* the speakers: one, and its name */
        let list = 32 + be(&b, 56);
        assert_eq!((be(&b, 60), &b[32 + be(&b, list)..][..6]), (1, &b"Aigis\0"[..]));
        /* every place that holds an address is in the table at the end */
        let (table, n) = (be(&b, 16), be(&b, 20));
        assert_eq!(table + n, b.len());
        let (mut at, mut i, mut places) = (32, table, Vec::new());
        while i < b.len() {
            let v = b[i] as usize;
            i += 1;
            if v & 7 == 7 {
                for _ in 0..(v >> 3) + 2 {
                    at += 4;
                    places.push(at);
                }
            } else if v & 1 == 1 {
                at += (v - 1) | (b[i] as usize) << 8;
                i += 1;
                places.push(at);
            } else {
                at += v * 2;
                places.push(at);
            }
        }
        assert_eq!(places.len(), 3 + 1 + 2 + 2 + 1 + 1);
        assert!(places.iter().all(|&p| 32 + be(&b, p) < b.len()));
    }

    #[test]
    fn what_cannot_be_read_is_said() {
        for (s, e) in [
            ("", "no texts in it"),
            ("[msg]", "line 1: a window without a name"),
            ("[msg A]\n[nope 1]", "line 1: [nope]: not known"),
            ("[msg A]\n[f 1]", "line 1: [f]: which?"),
            ("x\n[msg A [B]", "line 2: A: what stands behind its name"),
            ("[thing A]", "line 1: thing: no window"),
        ] {
            assert_eq!(texts(s).unwrap_err(), e, "{s}");
        }
    }

    #[test]
    fn any_text() {
        let whole = "[msg A [Fuuka[f 1 2 3]] sharespeaker]\n[uf 0 5 65278]a[n]b\\[[x 0x41 7][clr 2][e]\n[sel B top noterm]\né[e]x[e][msg ``odd name`` []]\n[bup 1 2 3 4 5 6]z";
        assert!(texts(whole).is_ok(), "{:?}", texts(whole).err());
        let marks: Vec<usize> = whole.char_indices().map(|c| c.0).chain([whole.len()]).collect();
        for &i in &marks {
            let _ = texts(&whole[..i]);
            let _ = texts(&whole[i..]);
        }
        let words = ["[", "]", "msg ", "sel ", "A ", "f ", "uf ", "n", "e", "x ", "1 ", "0x", "65535 ", "-1 ", "\\", "``", "é", "\n", "top ", "noterm ", "[msg A]", "[e]"];
        let mut seed = 3u32;
        for _ in 0..30000 {
            let mut t = String::new();
            for _ in 0..16 {
                seed = seed.wrapping_mul(1664525).wrapping_add(1013904223);
                t += words[(seed >> 16) as usize % words.len()];
            }
            let _ = texts(&t);
        }
        let _ = texts(&"[msg A [".repeat(20_000));
        let _ = texts(&("[msg A]".to_string() + &"\\[".repeat(100_000)));
    }
}
