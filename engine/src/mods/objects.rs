//! Changes to single numbers and words of the game's own things: on a PC a program makes them while the game runs (Unreal Toolkit, by RyoTune), from
//! files called "<the thing>.obj.xml". The port does the same, from a list of one line for each (runtime/src/runtime/objects.c).

/// What the list is called in a mod's folder, and how it begins.
pub const LIST: &str = "objects.txt";
pub const FIRST: &str = "objects 1\n";

/// One line: the language it is for or "-", the thing (its name, or its whole path), its class, the way to the number, the number. On the way a name is that
/// of a field, and "#" goes before the number or the key of one of many.
pub fn line(words: &str, thing: &str, class: &str, way: &str, what: &str) -> String {
    let safe = |s: &str| s.replace(['\t', '\r', '\n'], " ");
    format!("{}\t{}\t{}\t{}\t{}\n", safe(words), safe(thing), safe(class), safe(way), safe(what))
}

/// A file's lines. None: it is not one.
pub fn read(name: &str, text: &str, words: &str) -> Option<String> {
    let mut p = Reader { s: text.trim_start_matches('\u{FEFF}'), at: 0 };
    let root = p.open()?;
    let thing = root.get("path").unwrap_or(name).to_string();
    let class = match root.get("row-struct") {
        Some(r) => format!("{}:{r}", root.name),
        None => root.name.clone(),
    };
    let mut out = String::new();
    if !root.empty {
        // (what stands in the file itself, outside of everything, is a slip of the pen)
        let mut tell = |way: &str, what: &str| {
            if !way.is_empty() {
                out += &line(words, &thing, &class, way, what);
            }
        };
        p.inside(&root.name, "", &mut tell, 0)?;
    }
    Some(out)
}

struct Tag {
    name: String,
    with: Vec<(String, String)>,
    /// It ends where it begins.
    empty: bool,
}

impl Tag {
    fn get(&self, k: &str) -> Option<&str> {
        self.with.iter().find(|w| w.0.eq_ignore_ascii_case(k)).map(|w| w.1.as_str())
    }
}

struct Reader<'a> {
    s: &'a str,
    at: usize,
}

/// The five letters that XML writes otherwise, and those by number.
fn plain(s: &str) -> String {
    let mut out = String::new();
    let mut rest = s;
    while let Some(i) = rest.find('&') {
        out += &rest[..i];
        rest = &rest[i..];
        let Some(end) = rest.find(';').filter(|e| *e < 12) else {
            out.push('&');
            rest = &rest[1..];
            continue;
        };
        let word = &rest[1..end];
        let c = match word {
            "amp" => Some('&'),
            "lt" => Some('<'),
            "gt" => Some('>'),
            "quot" => Some('"'),
            "apos" => Some('\''),
            w => w.strip_prefix('#').and_then(|n| n.strip_prefix(['x', 'X']).map_or_else(|| n.parse().ok(), |h| u32::from_str_radix(h, 16).ok())).and_then(char::from_u32),
        };
        match c {
            Some(c) => out.push(c),
            None => out += &rest[..end + 1],
        }
        rest = &rest[end + 1..];
    }
    out + rest
}

impl Reader<'_> {
    fn rest(&self) -> &str {
        &self.s[self.at..]
    }

    /// Over everything that says nothing.
    fn skip(&mut self) -> Option<()> {
        loop {
            self.at += self.rest().len() - self.rest().trim_start().len();
            let over = |a: &str, b: &str| self.rest().starts_with(a).then(|| self.rest().find(b).map(|i| i + b.len()));
            match over("<!--", "-->").or_else(|| over("<?", "?>")).or_else(|| over("<!DOCTYPE", ">")) {
                Some(n) => self.at += n?,
                None => return Some(()),
            }
        }
    }

    /// The tag that begins here.
    fn open(&mut self) -> Option<Tag> {
        self.skip()?;
        let s = self.rest().strip_prefix('<').filter(|s| !s.starts_with('/'))?;
        // (its end is the first '>' that does not stand between quotes)
        let (mut end, mut quote) = (None, None);
        for (i, c) in s.char_indices() {
            match quote {
                Some(q) if c == q => quote = None,
                Some(_) => {}
                None if c == '"' || c == '\'' => quote = Some(c),
                None if c == '>' => {
                    end = Some(i);
                    break;
                }
                None => {}
            }
        }
        let end = end?;
        let inner = &s[..end];
        let empty = inner.ends_with('/');
        let inner = inner.trim_end_matches('/').trim();
        let cut = inner.find(char::is_whitespace).unwrap_or(inner.len());
        let (name, mut more) = (inner[..cut].to_string(), inner[cut..].trim_start());
        let mut with = Vec::new();
        while let Some((k, v)) = more.split_once('=') {
            let v = v.trim_start();
            let q = v.chars().next().filter(|q| *q == '"' || *q == '\'')?;
            let len = v[1..].find(q)?;
            with.push((k.trim().to_string(), plain(&v[1..len + 1])));
            more = v[len + 2..].trim_start();
        }
        self.at += end + 2;
        (!name.is_empty()).then_some(Tag { name, with, empty })
    }

    /// All that stands in a tag that has begun, up to its end.
    fn inside(&mut self, name: &str, way: &str, tell: &mut dyn FnMut(&str, &str), deep: usize) -> Option<()> {
        if deep > 32 {
            return None;
        }
        loop {
            self.skip()?;
            if let Some(s) = self.rest().strip_prefix("</") {
                let end = s.find('>')?;
                if s[..end].trim() != name {
                    return None;
                }
                self.at += end + 3;
                return Some(());
            }
            if !self.rest().starts_with('<') {
                // words between the two tags are the same as value="..."
                let n = self.rest().find('<')?;
                let v = plain(self.rest()[..n].trim());
                self.at += n;
                tell(way, &v);
                continue;
            }
            let t = self.open()?;
            let step = if t.name.eq_ignore_ascii_case("item") { format!("#{}", t.get("id")?) } else { t.name.clone() };
            let way = if way.is_empty() { step } else { format!("{way}/{step}") };
            if let Some(v) = t.get("value") {
                tell(&way, v);
            }
            if !t.empty {
                self.inside(&t.name, &way, tell, deep + 1)?;
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_line_for_every_number() {
        let s = "\u{FEFF}<?xml version=\"1.0\"?>\r\n<DataTable row-struct=\"Row\">\n  <!-- a > b -->\n  <Item id=\"SC301\"> <!-- she -->\n    <MeshLocation>\n      <Z value=\"-77\"/>\n    </MeshLocation>\n    <Anims>\n      <Item id=\"Common\">/Game/A.A</Item>\n    </Anims>\n    <Name value=\"Tom &amp; &#74;erry > 1\"/>\n    <flag value=\"\"/>\n  </Item>\n</DataTable>";
        assert_eq!(
            read("DT_Costume", s, "-").unwrap(),
            "-\tDT_Costume\tDataTable:Row\t#SC301/MeshLocation/Z\t-77\n-\tDT_Costume\tDataTable:Row\t#SC301/Anims/#Common\t/Game/A.A\n-\tDT_Costume\tDataTable:Row\t#SC301/Name\tTom & Jerry > 1\n-\tDT_Costume\tDataTable:Row\t#SC301/flag\t\n"
        );
        let s = "<X path='/Game/A/B.B'><Data><Item id=\"2\" value=\"Vamp Loafers\"/></Data></X>";
        assert_eq!(read("B", s, "en").unwrap(), "en\t/Game/A/B.B\tX\tData/#2\tVamp Loafers\n");
        assert_eq!(read("B", "<X/>", "-").unwrap(), "");
        assert_eq!(read("B", "<X><A><B value=\"1\"/></A>></X>", "-").unwrap(), "-\tB\tX\tA/B\t1\n");
        for bad in ["", "words", "<X><Y></X>", "<X><Item><A value=\"1\"/></Item></X>", "<X", "<X a=1></X>", "<X><!-- </X>"] {
            assert!(read("B", bad, "-").is_none(), "{bad}");
        }
    }
}
