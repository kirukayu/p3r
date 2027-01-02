//! What gamebanana.com answers is JSON: this much of it is read, and nothing is ever written.

#[derive(Clone, PartialEq, Debug)]
pub enum Json {
    Null,
    Bool(bool),
    Number(f64),
    Text(String),
    List(Vec<Json>),
    Map(Vec<(String, Json)>),
}

static NONE: Json = Json::Null;

impl Json {
    pub fn read(s: &str) -> Option<Json> {
        let mut r = Reader { b: s.as_bytes(), at: 0 };
        let v = r.value(0)?;
        r.space();
        (r.at == r.b.len()).then_some(v)
    }

    /// What stands behind a name; nothing at all behind one that is not there.
    pub fn get(&self, name: &str) -> &Json {
        match self {
            Json::Map(m) => m.iter().find(|p| p.0 == name).map_or(&NONE, |p| &p.1),
            _ => &NONE,
        }
    }

    pub fn list(&self) -> &[Json] {
        if let Json::List(l) = self { l } else { &[] }
    }

    pub fn text(&self) -> &str {
        if let Json::Text(t) = self { t } else { "" }
    }

    pub fn number(&self) -> u64 {
        if let Json::Number(n) = self { *n as u64 } else { 0 }
    }

    pub fn yes(&self) -> bool {
        *self == Json::Bool(true)
    }
}

struct Reader<'a> {
    b: &'a [u8],
    at: usize,
}

impl Reader<'_> {
    fn space(&mut self) {
        while self.b.get(self.at).is_some_and(|c| b" \t\r\n".contains(c)) {
            self.at += 1;
        }
    }

    fn word(&mut self, w: &str, v: Json) -> Option<Json> {
        self.b[self.at..].starts_with(w.as_bytes()).then(|| self.at += w.len())?;
        Some(v)
    }

    fn sign(&mut self, c: u8) -> bool {
        self.space();
        let is = self.b.get(self.at) == Some(&c);
        self.at += is as usize;
        is
    }

    fn value(&mut self, deep: usize) -> Option<Json> {
        self.space();
        if deep > 64 {
            return None;
        }
        match *self.b.get(self.at)? {
            b'{' => {
                self.at += 1;
                let mut m = Vec::new();
                if self.sign(b'}') {
                    return Some(Json::Map(m));
                }
                loop {
                    self.space();
                    let name = self.string()?;
                    if !self.sign(b':') {
                        return None;
                    }
                    m.push((name, self.value(deep + 1)?));
                    if self.sign(b'}') {
                        return Some(Json::Map(m));
                    }
                    if !self.sign(b',') {
                        return None;
                    }
                }
            }
            b'[' => {
                self.at += 1;
                let mut l = Vec::new();
                if self.sign(b']') {
                    return Some(Json::List(l));
                }
                loop {
                    l.push(self.value(deep + 1)?);
                    if self.sign(b']') {
                        return Some(Json::List(l));
                    }
                    if !self.sign(b',') {
                        return None;
                    }
                }
            }
            b'"' => self.string().map(Json::Text),
            b't' => self.word("true", Json::Bool(true)),
            b'f' => self.word("false", Json::Bool(false)),
            b'n' => self.word("null", Json::Null),
            _ => {
                let from = self.at;
                while self.b.get(self.at).is_some_and(|c| c.is_ascii_digit() || b"+-.eE".contains(c)) {
                    self.at += 1;
                }
                std::str::from_utf8(&self.b[from..self.at]).ok()?.parse().ok().map(Json::Number)
            }
        }
    }

    fn string(&mut self) -> Option<String> {
        if self.b.get(self.at) != Some(&b'"') {
            return None;
        }
        self.at += 1;
        let mut out = Vec::new();
        loop {
            let c = *self.b.get(self.at)?;
            self.at += 1;
            match c {
                b'"' => return String::from_utf8(out).ok(),
                b'\\' => {
                    let c = *self.b.get(self.at)?;
                    self.at += 1;
                    let c = match c {
                        b'n' => '\n',
                        b't' => '\t',
                        b'r' => '\r',
                        b'b' | b'f' => ' ',
                        b'u' => self.sixteen()?,
                        c => c as char,
                    };
                    out.extend_from_slice(c.encode_utf8(&mut [0; 4]).as_bytes());
                }
                c => out.push(c),
            }
        }
    }

    fn four(&mut self) -> Option<u32> {
        let v = u32::from_str_radix(std::str::from_utf8(self.b.get(self.at..self.at + 4)?).ok()?, 16).ok()?;
        self.at += 4;
        Some(v)
    }

    /// Behind \u: one letter, or the first half of one.
    fn sixteen(&mut self) -> Option<char> {
        let a = self.four()?;
        if !(0xD800..0xDC00).contains(&a) {
            return Some(char::from_u32(a).unwrap_or('\u{FFFD}'));
        }
        if !self.b[self.at..].starts_with(b"\\u") {
            return Some('\u{FFFD}');
        }
        self.at += 2;
        let b = self.four()?;
        Some(char::from_u32(0x10000 + ((a - 0xD800) << 10) + (b.wrapping_sub(0xDC00) & 0x3FF)).unwrap_or('\u{FFFD}'))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reads_what_it_is_given() {
        let j = Json::read(r#" {"_aRecords": [{"_idRow": 494717, "_sName": "Proto \"Makoto\" \u041c\ud83d\ude00", "_b": true, "_n": null}, {}], "x": [-1.5e2, []]} "#).unwrap();
        let r = j.get("_aRecords").list();
        assert_eq!((r.len(), r[0].get("_idRow").number(), r[0].get("_sName").text()), (2, 494717, "Proto \"Makoto\" М😀"));
        assert!(r[0].get("_b").yes() && !r[0].get("_n").yes() && r[1].get("nothing").get("at all").text().is_empty());
        assert_eq!(j.get("x").list()[0], Json::Number(-150.0));
    }

    #[test]
    fn does_not_read_what_is_none() {
        for s in ["", "{", "[1,", "\"open", "{\"a\" 1}", "[1] 2", "nul", "{\"a\":}", "\"\\u12\""] {
            assert_eq!(Json::read(s), None, "{s}");
        }
        assert_eq!(Json::read(&"[".repeat(100_000)), None);
    }
}
