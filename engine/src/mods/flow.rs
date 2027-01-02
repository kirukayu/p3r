//! The game's scripts (BF), made out of what mods bring: whole scripts in the language that the community's tools write them in (*.flow).
//! What comes in is a download: every limit is looked at, and what cannot be understood is said, not guessed.
//!
//! The game runs them on a small machine with a stack. Its file: a head, the procedures' names and beginnings, the places jumped to, the instructions of four bytes, texts; all numbers with the high byte first.

use std::collections::HashMap;

const TEXT_MOST: usize = 4 << 20;
const DEEP: usize = 200;
const CODE_MOST: usize = 1 << 20;

/// The script as the game has it.
pub fn script(text: &str) -> Result<Vec<u8>, String> {
    if text.len() > TEXT_MOST {
        return Err("the script is too long".into());
    }
    /* brackets in brackets need room of their own: DEEP of them fit in any case */
    std::thread::scope(|s| {
        let t = std::thread::Builder::new().stack_size(64 << 20).spawn_scoped(s, || made(text));
        t.map_err(|e| e.to_string())?.join().unwrap_or_else(|_| Err("the script cannot be made".into()))
    })
}

fn made(text: &str) -> Result<Vec<u8>, String> {
    let words = cut(text)?;
    let mut p = Parser { w: &words, at: 0, deep: 0 };
    let mut unit = Vec::new();
    while p.at < words.len() {
        unit.push(p.outside().map_err(|e| format!("line {}: {e}", p.line()))?);
    }
    Maker::new().unit(&unit)
}

// --- words ------------------------------------------------------------------

#[derive(Clone, Debug, PartialEq)]
enum W {
    Sign(&'static str),
    Int(i64),
    Float(f32),
    Text(String),
    Name(String),
}

const SIGNS: [&str; 33] =
    ["&&", "||", "==", "!=", "<=", ">=", "+=", "-=", "*=", "/=", "%=", "++", "--", "(", ")", "{", "}", "[", "]", ";", ",", ":", "+", "-", "*", "/", "%", "<", ">", "=", "!", ".", "?"];

fn cut(text: &str) -> Result<Vec<(W, u32)>, String> {
    let b = text.as_bytes();
    let (mut i, mut line, mut out) = (0, 1u32, Vec::new());
    if text.starts_with('\u{FEFF}') {
        i = 3;
    }
    let is_name = |c: u8| c.is_ascii_alphanumeric() || c == b'_';
    while i < b.len() {
        let c = b[i];
        if c == b'\n' {
            line += 1;
            i += 1;
        } else if c.is_ascii_whitespace() {
            i += 1;
        } else if b[i..].starts_with(b"//") {
            i += b[i..].iter().position(|&c| c == b'\n').unwrap_or(b.len() - i);
        } else if b[i..].starts_with(b"/*") {
            let n = text[i..].find("*/").map_or(b.len() - i, |e| e + 2);
            line += b[i..i + n].iter().filter(|&&c| c == b'\n').count() as u32;
            i += n;
        } else if c == b'"' {
            let (s, n) = quoted(&text[i + 1..]).ok_or_else(|| format!("line {line}: a text without its end"))?;
            line += b[i..i + 1 + n].iter().filter(|&&c| c == b'\n').count() as u32;
            out.push((W::Text(s), line));
            i += 1 + n;
        } else if b[i..].starts_with(b"``") {
            let n = text[i + 2..].find("``").ok_or_else(|| format!("line {line}: a name without its end"))?;
            out.push((W::Name(text[i + 2..i + 2 + n].into()), line));
            i += n + 4;
        } else if is_name(c) && !c.is_ascii_digit() {
            let n = b[i..].iter().position(|&c| !is_name(c)).unwrap_or(b.len() - i);
            out.push((W::Name(text[i..i + n].into()), line));
            i += n;
        } else if c.is_ascii_digit() || (c == b'.' && b.get(i + 1).is_some_and(u8::is_ascii_digit)) {
            let (w, n) = number(&text[i..]).ok_or_else(|| format!("line {line}: a number"))?;
            out.push((w, line));
            i += n;
        } else {
            let s = SIGNS.iter().find(|s| text[i..].starts_with(**s)).ok_or_else(|| format!("line {line}: {:?}", text[i..].chars().next().unwrap_or(' ')))?;
            out.push((W::Sign(s), line));
            i += s.len();
        }
    }
    Ok(out)
}

fn number(s: &str) -> Option<(W, usize)> {
    let b = s.as_bytes();
    if b.len() > 2 && b[0] == b'0' && (b[1] | 32) == b'x' {
        let n = b[2..].iter().position(|c| !c.is_ascii_hexdigit()).unwrap_or(b.len() - 2);
        return Some((W::Int(i64::from(u32::from_str_radix(&s[2..2 + n], 16).ok()?)), 2 + n));
    }
    let digits = |from: usize| from + b[from..].iter().position(|c| !c.is_ascii_digit()).unwrap_or(b.len() - from);
    let mut n = digits(0);
    let mut float = false;
    if b.get(n) == Some(&b'.') && b.get(n + 1).is_some_and(u8::is_ascii_digit) {
        float = true;
        n = digits(n + 1);
    }
    if b.get(n).is_some_and(|c| c | 32 == b'e') {
        let e = n + 1 + b.get(n + 1).is_some_and(|c| matches!(c, b'+' | b'-')) as usize;
        if b.get(e).is_some_and(u8::is_ascii_digit) {
            float = true;
            n = digits(e);
        }
    }
    let v = &s[..n];
    if b.get(n).is_some_and(|c| c | 32 == b'f') {
        return Some((W::Float(v.parse().ok()?), n + 1));
    }
    Some((if float { W::Float(v.parse().ok()?) } else { W::Int(v.parse::<i64>().ok().filter(|v| *v <= i64::from(u32::MAX))?) }, n))
}

/// Up to the closing quote; how many bytes that was.
fn quoted(s: &str) -> Option<(String, usize)> {
    let mut out = String::new();
    let mut it = s.char_indices().peekable();
    while let Some((i, c)) = it.next() {
        match c {
            '"' => return Some((out, i + 1)),
            '\\' => {
                let (_, e) = it.next()?;
                out.push(match e {
                    'a' => '\x07',
                    'b' => '\x08',
                    'f' => '\x0C',
                    'n' => '\n',
                    'r' => '\r',
                    't' => '\t',
                    'v' => '\x0B',
                    'x' => char::from(u8::from_str_radix(&[it.next()?.1, it.next()?.1].iter().collect::<String>(), 16).ok()?),
                    '\n' => continue,
                    '\r' => {
                        it.next_if(|x| x.1 == '\n');
                        continue;
                    }
                    e => e,
                });
            }
            c => out.push(c),
        }
    }
    None
}

// --- sentences ----------------------------------------------------------------

#[derive(Clone, Copy, Debug, PartialEq)]
enum Kind {
    Void,
    Int,
    Float,
}

#[derive(Clone, Copy, Debug, PartialEq)]
enum Where {
    Local(Option<u16>),
    Global(Option<u16>),
    Const,
    AiLocal(Option<u16>),
    AiGlobal(Option<u16>),
    Bit(u32),
    Count(u32),
}

#[derive(Clone, Debug)]
struct Var {
    place: Where,
    kind: Kind,
    name: String,
    /// So many of them; None: just one.
    many: Option<u16>,
    first: Option<E>,
}

#[derive(Clone, Debug)]
struct Param {
    out: bool,
    kind: Kind,
    name: String,
    many: Option<u16>,
}

#[derive(Clone, Debug)]
enum E {
    Int(i64),
    Float(f32),
    Text(String),
    Name(String),
    Member(String, String),
    At(String, Box<E>),
    Call(String, Vec<(bool, E)>),
    Not(Box<E>),
    Minus(Box<E>),
    /// ++ or --: by how much, whether the old value is the answer.
    Step(String, bool, bool),
    Two(Op, Box<E>, Box<E>),
    /// = or, with something worked out first, += and the like.
    Set(Option<Op>, Box<E>, Box<E>),
    List(Vec<E>),
}

#[derive(Clone, Debug)]
enum S {
    Nothing,
    Many(Vec<S>),
    Var(Var),
    Enum(String, Vec<(String, Option<E>)>),
    Function(u16, bool, String, usize),
    Proc(Kind, String, Vec<Param>, Vec<S>),
    Label(String),
    Do(E),
    If(E, Box<S>, Option<Box<S>>),
    For(Box<S>, E, E, Box<S>),
    While(E, Box<S>),
    Break,
    Continue,
    Return(Option<E>),
    Goto(String),
    GotoCase(Option<E>),
    Switch(E, Vec<(Option<E>, Vec<S>)>),
}

struct Parser<'a> {
    w: &'a [(W, u32)],
    at: usize,
    deep: usize,
}

impl Parser<'_> {
    fn line(&self) -> u32 {
        self.w.get(self.at.min(self.w.len().saturating_sub(1))).map_or(0, |w| w.1)
    }

    fn see(&self, k: usize) -> Option<&W> {
        self.w.get(self.at + k).map(|w| &w.0)
    }

    fn is(&self, s: &str) -> bool {
        matches!(self.see(0), Some(W::Sign(x)) if *x == s)
    }

    fn word(&self, k: usize) -> &str {
        if let Some(W::Name(n)) = self.see(k) { n } else { "" }
    }

    fn take(&mut self, s: &str) -> bool {
        let yes = self.is(s);
        self.at += yes as usize;
        yes
    }

    fn take_word(&mut self, s: &str) -> bool {
        let yes = self.word(0) == s;
        self.at += yes as usize;
        yes
    }

    fn must(&mut self, s: &str) -> Result<(), String> {
        if self.take(s) { Ok(()) } else { Err(format!("'{s}' is missing before {}", self.here())) }
    }

    fn here(&self) -> String {
        match self.see(0) {
            None => "the end".into(),
            Some(W::Sign(s)) => format!("'{s}'"),
            Some(W::Int(v)) => v.to_string(),
            Some(W::Float(v)) => v.to_string(),
            Some(W::Text(s) | W::Name(s)) => s.chars().take(40).collect(),
        }
    }

    fn name(&mut self) -> Result<String, String> {
        match self.see(0) {
            Some(W::Name(n)) => {
                let n = n.clone();
                self.at += 1;
                Ok(n)
            }
            _ => Err(format!("a name is missing before {}", self.here())),
        }
    }

    fn kind(&self, k: usize) -> Option<Kind> {
        Some(match self.word(k) {
            "void" => Kind::Void,
            "bool" | "int" | "string" => Kind::Int,
            "float" => Kind::Float,
            _ => return None,
        })
    }

    fn whole(&mut self) -> Result<i64, String> {
        match self.see(0) {
            Some(W::Int(v)) => {
                let v = *v;
                self.at += 1;
                Ok(v)
            }
            _ => Err(format!("a number is missing before {}", self.here())),
        }
    }

    fn short(&mut self) -> Result<u16, String> {
        self.whole()?.try_into().map_err(|_| "a number is too large".into())
    }

    /// Something of the script itself: a procedure, a variable, ...
    fn outside(&mut self) -> Result<S, String> {
        if self.word(0) == "import" {
            return Err("it needs another script (import)".into());
        }
        if self.word(0) == "function" && matches!(self.see(1), Some(W::Sign("("))) {
            self.at += 2;
            let no = self.short()?;
            self.must(")")?;
            let kind = self.kind(0).ok_or("function: what it gives back")?;
            self.at += 1;
            let name = self.name()?;
            let n = self.params()?.len();
            self.must(";")?;
            return Ok(S::Function(no, kind != Kind::Void, name, n));
        }
        if let (Some(kind), W::Name(name), Some(W::Sign("("))) = (self.kind(0), self.see(1).cloned().unwrap_or(W::Sign("")), self.see(2)) {
            self.at += 2;
            let of = self.params()?;
            self.must("{")?;
            let body = self.body()?;
            return Ok(S::Proc(kind, name, of, body));
        }
        match self.statement()? {
            s @ (S::Var(_) | S::Enum(..) | S::Nothing) => Ok(s),
            _ => Err("something that has to stand in a procedure".into()),
        }
    }

    fn params(&mut self) -> Result<Vec<Param>, String> {
        let mut out = Vec::new();
        self.must("(")?;
        while !self.take(")") {
            let by = self.take_word("out");
            let kind = self.kind(0).filter(|k| *k != Kind::Void).ok_or_else(|| format!("{}: of what kind?", self.here()))?;
            self.at += 1;
            let name = self.name()?;
            let many = self.many()?;
            out.push(Param { out: by, kind, name, many: many.map(|m| m.unwrap_or(0)) });
            if !self.take(",") {
                self.must(")")?;
                break;
            }
        }
        Ok(out)
    }

    /// "[3]" or "[]" behind a name.
    fn many(&mut self) -> Result<Option<Option<u16>>, String> {
        if !self.take("[") {
            return Ok(None);
        }
        let n = if self.is("]") { None } else { Some(self.short()?) };
        self.must("]")?;
        Ok(Some(n))
    }

    /// Up to the closing bracket.
    fn body(&mut self) -> Result<Vec<S>, String> {
        let mut out = Vec::new();
        while !self.take("}") {
            if self.at >= self.w.len() {
                return Err("'}' is missing before the end".into());
            }
            out.push(self.statement()?);
        }
        Ok(out)
    }

    fn statement(&mut self) -> Result<S, String> {
        self.deep += 1;
        if self.deep > DEEP {
            return Err("too many brackets".into());
        }
        let s = self.one_statement();
        self.deep -= 1;
        s
    }

    fn one_statement(&mut self) -> Result<S, String> {
        if self.take(";") {
            return Ok(S::Nothing);
        }
        if self.take("{") {
            return Ok(S::Many(self.body()?));
        }
        if matches!(self.see(1), Some(W::Sign(":"))) && !matches!(self.word(0), "" | "default") {
            let n = self.name()?;
            self.at += 1;
            return Ok(S::Label(n));
        }
        let w = self.word(0).to_string();
        let place = |v: Option<i64>| -> Result<Option<u16>, String> { v.map(|v| v.try_into().map_err(|_| "a number is too large".to_string())).transpose() };
        let modifier = match w.as_str() {
            "global" | "ai_local" | "ai_global" | "bit" | "count" | "local" | "const" => true,
            _ => self.kind(0).is_some() && matches!(self.see(1), Some(W::Name(_))),
        };
        if modifier {
            let mut at = Where::Local(None);
            if self.kind(0).is_none() {
                self.at += 1;
                let mut v = None;
                if self.take("(") {
                    v = Some(self.whole()?);
                    self.must(")")?;
                }
                let flag = |v: Option<i64>| v.and_then(|v| u32::try_from(v).ok()).ok_or_else(|| format!("{w}: which?"));
                at = match w.as_str() {
                    "global" => Where::Global(place(v)?),
                    "ai_local" => Where::AiLocal(place(v)?),
                    "ai_global" => Where::AiGlobal(place(v)?),
                    "bit" => Where::Bit(flag(v)?),
                    "count" => Where::Count(flag(v)?),
                    "const" => Where::Const,
                    _ => Where::Local(place(v)?),
                };
            }
            let kind = self.kind(0).filter(|k| *k != Kind::Void).ok_or_else(|| format!("{}: of what kind?", self.here()))?;
            self.at += 1;
            let name = self.name()?;
            let many = self.many()?;
            let first = if self.take("=") { Some(self.expression()?) } else { None };
            self.must(";")?;
            let many = match (many, &first) {
                (None, _) => None,
                (Some(Some(n)), _) => Some(n),
                (Some(None), Some(E::List(l))) => Some(l.len().try_into().map_err(|_| "too many of them")?),
                _ => return Err(format!("{name}: how many?")),
            };
            return Ok(S::Var(Var { place: at, kind, name, many, first }));
        }
        self.at += 1;
        Ok(match w.as_str() {
            "enum" => {
                let name = self.name()?;
                let mut of = Vec::new();
                self.must("{")?;
                while !self.take("}") {
                    let n = self.name()?;
                    of.push((n, if self.take("=") { Some(self.expression()?) } else { None }));
                    if !self.take(",") {
                        self.must("}")?;
                        break;
                    }
                }
                self.take(";");
                S::Enum(name, of)
            }
            "if" => {
                /* a bracket too few or too many around it, a word before it: the tools let that pass, and mods have it */
                self.at += (matches!(self.see(0), Some(W::Name(_))) && matches!(self.see(1), Some(W::Sign("(")))) as usize;
                let open = self.take("(");
                let c = self.expression()?;
                if !(self.take(")") || self.is("{") || !open) {
                    self.must(")")?;
                }
                while self.is(")") && matches!(self.see(1), Some(W::Sign("{"))) {
                    self.at += 1;
                }
                let yes = Box::new(self.statement()?);
                let no = if self.take_word("else") { Some(Box::new(self.statement()?)) } else { None };
                S::If(c, yes, no)
            }
            "for" => {
                self.must("(")?;
                let a = Box::new(self.statement()?);
                let c = self.expression()?;
                self.must(";")?;
                let n = self.expression()?;
                self.must(")")?;
                S::For(a, c, n, Box::new(self.statement()?))
            }
            "while" => {
                let c = self.expression()?;
                S::While(c, Box::new(self.statement()?))
            }
            "break" | "continue" => {
                self.must(";")?;
                if w == "break" { S::Break } else { S::Continue }
            }
            "return" => {
                let v = if self.is(";") { None } else { Some(self.expression()?) };
                self.must(";")?;
                S::Return(v)
            }
            "goto" => {
                let s = if self.take_word("case") {
                    if self.take_word("default") { S::GotoCase(None) } else { S::GotoCase(Some(self.expression()?)) }
                } else {
                    S::Goto(self.name()?)
                };
                self.must(";")?;
                s
            }
            "switch" => {
                self.must("(")?;
                let on = self.expression()?;
                self.must(")")?;
                self.must("{")?;
                let mut of: Vec<(Option<E>, Vec<S>)> = Vec::new();
                while !self.take("}") {
                    if self.take_word("case") {
                        let c = self.expression()?;
                        self.must(":")?;
                        of.push((Some(c), Vec::new()));
                    } else if self.word(0) == "default" {
                        self.at += 1;
                        self.must(":")?;
                        of.push((None, Vec::new()));
                    } else {
                        let s = self.statement()?;
                        of.last_mut().ok_or("switch: a case is missing")?.1.push(s);
                    }
                }
                S::Switch(on, of)
            }
            _ => {
                self.at -= 1;
                let e = self.expression()?;
                self.must(";")?;
                S::Do(e)
            }
        })
    }

    fn expression(&mut self) -> Result<E, String> {
        self.deep += 1;
        if self.deep > DEEP {
            return Err("too many brackets".into());
        }
        let e = self.assignment();
        self.deep -= 1;
        e
    }

    fn assignment(&mut self) -> Result<E, String> {
        let left = self.two(0)?;
        let op = match self.see(0) {
            Some(W::Sign("=")) => None,
            Some(W::Sign("+=")) => Some(Op::Add),
            Some(W::Sign("-=")) => Some(Op::Sub),
            Some(W::Sign("*=")) => Some(Op::Mul),
            Some(W::Sign("/=")) => Some(Op::Div),
            Some(W::Sign("%=")) => Some(Op::Rest),
            _ => return Ok(left),
        };
        self.at += 1;
        Ok(E::Set(op, Box::new(left), Box::new(self.expression()?)))
    }

    /// What binds more tightly than `least` or as tightly.
    fn two(&mut self, least: u8) -> Result<E, String> {
        const OPS: [(&str, Op, u8); 13] = [
            ("||", Op::Or, 0),
            ("&&", Op::And, 1),
            ("==", Op::Eq, 2),
            ("!=", Op::Neq, 2),
            ("<=", Op::Le, 3),
            (">=", Op::Ge, 3),
            ("<", Op::Lt, 3),
            (">", Op::Gt, 3),
            ("+", Op::Add, 4),
            ("-", Op::Sub, 4),
            ("*", Op::Mul, 5),
            ("/", Op::Div, 5),
            ("%", Op::Rest, 5),
        ];
        let mut e = self.prefix()?;
        let mut long = 0;
        while let Some(&(_, op, l)) = OPS.iter().find(|o| o.2 >= least && self.is(o.0)) {
            self.at += 1;
            long += 1;
            if long > DEEP {
                return Err("a sum is too long".into());
            }
            e = E::Two(op, Box::new(e), Box::new(self.two(l + 1)?));
        }
        Ok(e)
    }

    fn prefix(&mut self) -> Result<E, String> {
        self.deep += 1;
        if self.deep > DEEP {
            return Err("too many brackets".into());
        }
        let e = if self.take("!") {
            E::Not(Box::new(self.prefix()?))
        } else if self.take("-") {
            match self.prefix()? {
                E::Int(v) => E::Int(-v),
                E::Float(v) => E::Float(-v),
                e => E::Minus(Box::new(e)),
            }
        } else if self.is("++") || self.is("--") {
            let up = self.is("++");
            self.at += 1;
            E::Step(self.name()?, up, false)
        } else {
            self.primary()?
        };
        self.deep -= 1;
        Ok(e)
    }

    fn primary(&mut self) -> Result<E, String> {
        let w = self.see(0).cloned().ok_or("the script ends in the middle")?;
        self.at += 1;
        let e = match w {
            W::Int(v) => E::Int(v),
            W::Float(v) => E::Float(v),
            W::Text(s) => E::Text(s),
            W::Sign("(") => {
                if self.kind(0).is_some() && matches!(self.see(1), Some(W::Sign(")"))) {
                    self.at += 2; /* a cast changes nothing: the machine's values know what they are */
                    return self.prefix();
                }
                let e = self.expression()?;
                self.must(")")?;
                e
            }
            W::Sign("{") => {
                let mut l = Vec::new();
                while !self.take("}") {
                    l.push(self.expression()?);
                    if !self.take(",") {
                        self.must("}")?;
                        break;
                    }
                }
                E::List(l)
            }
            W::Name(n) if n == "true" || n == "false" => E::Int(i64::from(n == "true")),
            W::Name(n) => {
                if self.take("(") {
                    let mut of = Vec::new();
                    while !self.take(")") {
                        let out = self.take_word("out");
                        of.push((out, self.expression()?));
                        if !self.take(",") {
                            self.must(")")?;
                            break;
                        }
                    }
                    E::Call(n, of)
                } else if self.take("[") {
                    let i = self.expression()?;
                    self.must("]")?;
                    E::At(n, Box::new(i))
                } else if self.take(".") {
                    E::Member(n, self.name()?)
                } else if self.is("++") || self.is("--") {
                    let up = self.is("++");
                    self.at += 1;
                    E::Step(n, up, true)
                } else {
                    E::Name(n)
                }
            }
            W::Sign(_) => {
                self.at -= 1;
                return Err(format!("{} where a value should be", self.here()));
            }
        };
        Ok(e)
    }
}

// --- instructions ---------------------------------------------------------------

#[derive(Clone, Copy, Debug, PartialEq)]
enum Op {
    Add,
    Sub,
    Mul,
    Div,
    Rest,
    Or,
    And,
    Eq,
    Neq,
    Lt,
    Gt,
    Le,
    Ge,
}

const PUSHI: u16 = 0;
const PUSHF: u16 = 1;
const PUSHIX: u16 = 2;
const PUSHIF: u16 = 3;
const PUSHREG: u16 = 4;
const POPIX: u16 = 5;
const POPFX: u16 = 6;
const PROC: u16 = 7;
const COMM: u16 = 8;
const END: u16 = 9;
const CALL: u16 = 11;
const GOTO: u16 = 13;
const MINUS: u16 = 18;
const NOT: u16 = 19;
const IF: u16 = 28; /* goes there when the value is 0 */
const PUSHIS: u16 = 29;
const PUSHLIX: u16 = 30;
const PUSHLFX: u16 = 31;
const POPLIX: u16 = 32;
const POPLFX: u16 = 33;
const PUSHSTR: u16 = 34;
const POPREG: u16 = 35;

fn code_of(op: Op) -> u16 {
    match op {
        Op::Add => 14,
        Op::Sub => 15,
        Op::Mul => 16,
        Op::Div => 17,
        Op::Or => 20,
        Op::And => 21,
        Op::Eq => 22,
        Op::Neq => 23,
        Op::Lt => 24,
        Op::Gt => 25,
        Op::Le => 26,
        Op::Ge => 27,
        Op::Rest => 0,
    }
}

/// The names of a procedure or of a bracket in it.
#[derive(Default)]
struct Scope {
    vars: HashMap<String, (Var, u32)>,
    end: Option<usize>,
    again: Option<usize>,
    cases: Vec<(Option<String>, usize)>,
}

struct Proc {
    kind: Kind,
    params: Vec<Param>,
    no: u16,
}

struct Maker {
    functions: HashMap<String, (u16, usize, bool)>,
    procs: HashMap<String, Proc>,
    enums: HashMap<String, HashMap<String, i64>>,
    scopes: Vec<Scope>,
    code: Vec<(u16, u16)>,
    /// Places jumped to: name, instruction.
    labels: Vec<(String, Option<usize>)>,
    named: HashMap<String, usize>,
    /// The last place that is one of them: what stands before it is not the only way there.
    landed: usize,
    texts: Vec<u8>,
    text_at: HashMap<String, u16>,
    /// The next free places: whole numbers, floats; the script's own (from the top down).
    next: [u16; 2],
    next_global: [u16; 2],
    next_ai: [u16; 2],
    back: [u16; 2],
    args: [u16; 2],
    gives: Kind,
    /// Where the numbers and floats in the code lie: they are no instructions.
    data: Vec<usize>,
}

type Done = Result<(), String>;

impl Maker {
    fn new() -> Self {
        let functions = include_str!("functions.txt")
            .lines()
            .filter(|l| !l.starts_with('#'))
            .filter_map(|l| {
                let mut p = l.split(' ');
                Some((p.next()?.to_string(), (u16::from_str_radix(p.next()?, 16).ok()?, p.next()?.parse().ok()?, p.next().is_some())))
            })
            .collect();
        Maker {
            functions,
            procs: HashMap::new(),
            enums: HashMap::new(),
            scopes: vec![Scope::default()],
            code: Vec::new(),
            labels: Vec::new(),
            named: HashMap::new(),
            landed: 0,
            texts: Vec::new(),
            text_at: HashMap::new(),
            next: [0; 2],
            next_global: [255; 2],
            next_ai: [0; 2],
            back: [0; 2],
            args: [0; 2],
            gives: Kind::Void,
            data: Vec::new(),
        }
    }

    fn unit(mut self, unit: &[S]) -> Result<Vec<u8>, String> {
        let (mut gives, mut most) = ([false; 2], [0u16; 2]);
        for s in unit {
            match s {
                S::Function(no, r, name, n) => {
                    self.functions.insert(name.clone(), (*no, *n, *r));
                }
                S::Proc(kind, name, params, _) => {
                    let no = self.procs.len().try_into().map_err(|_| "too many procedures")?;
                    if self.procs.insert(name.clone(), Proc { kind: *kind, params: params.clone(), no }).is_some() {
                        return Err(format!("{name}: there twice"));
                    }
                    if name.len() > 47 {
                        return Err(format!("{name}: a name too long for the game"));
                    }
                    if *kind != Kind::Void {
                        gives[(*kind == Kind::Float) as usize] = true;
                    }
                    let mut out = [0u16; 2];
                    for p in params.iter().filter(|p| p.out) {
                        out[(p.kind == Kind::Float) as usize] += p.many.unwrap_or(1);
                    }
                    most = [most[0].max(out[0]), most[1].max(out[1])];
                }
                S::Var(v) => {
                    if v.first.is_some() != (v.place == Where::Const) {
                        return Err(format!("{}: a value where none can be, or none where one has to be", v.name));
                    }
                    self.declare(v)?;
                }
                S::Enum(name, of) => {
                    let mut next = 0;
                    let mut e = HashMap::new();
                    for (n, v) in of {
                        next = match v {
                            Some(v) => self.whole(v).ok_or_else(|| format!("{name}.{n}: no number"))?,
                            None => next,
                        };
                        e.insert(n.clone(), next);
                        next += 1;
                    }
                    self.enums.insert(name.clone(), e);
                }
                _ => {}
            }
        }
        for k in 0..2 {
            if gives[k] {
                self.back[k] = self.place(k, 1)?;
            }
            self.args[k] = self.place(k, most[k])?;
        }
        let mut begins = Vec::new();
        for s in unit {
            if let S::Proc(kind, name, params, body) = s {
                begins.push((name.clone(), self.code.len()));
                self.procedure(*kind, name, params, body).map_err(|e| format!("{name}: {e}"))?;
            }
            if self.code.len() > CODE_MOST {
                return Err("the script is too long".into());
            }
        }
        if begins.is_empty() {
            return Err("nothing in it".into());
        }
        self.file(&begins)
    }

    fn file(self, begins: &[(String, usize)]) -> Result<Vec<u8>, String> {
        /* only what is jumped to */
        let mut used = vec![false; self.labels.len()];
        let mut is_data = vec![false; self.code.len()];
        self.data.iter().for_each(|&i| is_data[i] = true);
        for (i, c) in self.code.iter().enumerate() {
            if !is_data[i] && (c.0 == GOTO || c.0 == IF) {
                used[c.1 as usize] = true;
            }
        }
        let mut no = vec![0u16; used.len()];
        let mut places = Vec::new();
        for (i, l) in self.labels.iter().enumerate().filter(|(i, _)| used[*i]) {
            no[i] = places.len().try_into().map_err(|_| "too many jumps")?;
            places.push((format!("_{}", places.len() + 1), l.1.ok_or_else(|| format!("{}: jumped to, and not there", l.0))?));
        }
        let (mut ints, mut floats) = (0u16, 0u16);
        let mut code = Vec::with_capacity(self.code.len() * 4);
        for (i, &(op, v)) in self.code.iter().enumerate() {
            let v = if is_data[i] {
                v
            } else {
                match op {
                    PUSHLIX | POPLIX => ints = ints.max(v + 1),
                    PUSHLFX | POPLFX => floats = floats.max(v + 1),
                    _ => {}
                }
                if op == GOTO || op == IF { no[v as usize] } else { v }
            };
            code.extend(op.to_be_bytes());
            code.extend(v.to_be_bytes());
        }
        let mut texts = self.texts;
        texts.resize(texts.len().next_multiple_of(16), 0);
        let table = |l: &[(String, usize)]| -> Vec<u8> {
            l.iter()
                .flat_map(|(n, at)| {
                    let mut b = n.as_bytes().to_vec();
                    b.resize(48, 0);
                    b.extend((*at as u32).to_be_bytes());
                    b.extend([0; 4]);
                    b
                })
                .collect()
        };
        let parts = [(table(begins), 56), (table(&places), 56), (code, 4), (Vec::new(), 1), (texts, 1)];
        let size: usize = 0x70 + parts.iter().map(|p| p.0.len()).sum::<usize>();
        let mut out = vec![0u8; 4];
        out.extend((size as u32).to_be_bytes());
        out.extend(b"FLW0");
        out.extend([0; 4]);
        out.extend(5u32.to_be_bytes());
        out.extend(ints.to_be_bytes());
        out.extend(floats.to_be_bytes());
        out.extend([0; 8]);
        let mut at = 0x70;
        for (i, (p, one)) in parts.iter().enumerate() {
            for v in [i, *one, p.len() / one, at] {
                out.extend((v as u32).to_be_bytes());
            }
            at += p.len();
        }
        parts.iter().for_each(|p| out.extend(&p.0));
        Ok(out)
    }

    // -- names

    fn place(&mut self, k: usize, n: u16) -> Result<u16, String> {
        let v = self.next[k];
        self.next[k] = v.checked_add(n).filter(|v| *v < 0x7FFF).ok_or("too many variables")?;
        Ok(v)
    }

    fn declare(&mut self, v: &Var) -> Result<u32, String> {
        let k = (v.kind == Kind::Float) as usize;
        let n = v.many.unwrap_or(1);
        let at = match v.place {
            Where::Local(None) => u32::from(self.place(k, n)?),
            Where::Global(None) => {
                let at = self.next_global[k];
                self.next_global[k] = at.checked_sub(n).ok_or("too many variables")?;
                u32::from(at)
            }
            Where::AiLocal(None) => {
                self.next_ai[0] += n;
                u32::from(self.next_ai[0] - n)
            }
            Where::AiGlobal(None) => {
                self.next_ai[1] += n;
                u32::from(self.next_ai[1] - n)
            }
            Where::Local(Some(i)) | Where::Global(Some(i)) | Where::AiLocal(Some(i)) | Where::AiGlobal(Some(i)) => u32::from(i),
            Where::Const => 0,
            Where::Bit(i) | Where::Count(i) => i,
        };
        let s = self.scopes.last_mut().ok_or("no place for a variable")?;
        if s.vars.insert(v.name.clone(), (v.clone(), at)).is_some() {
            return Err(format!("{}: there twice", v.name));
        }
        Ok(at)
    }

    fn var(&self, n: &str) -> Result<(Var, u32), String> {
        self.scopes.iter().rev().find_map(|s| s.vars.get(n)).cloned().ok_or_else(|| format!("{n}: not known"))
    }

    /// A value that is known beforehand.
    fn whole(&self, e: &E) -> Option<i64> {
        self.known(e, &mut 10_000)
    }

    /// most: so many parts of it are looked at.
    fn known(&self, e: &E, most: &mut u32) -> Option<i64> {
        *most = most.checked_sub(1)?;
        Some(match e {
            E::Int(v) => *v,
            E::Minus(e) => -self.known(e, most)?,
            E::Member(a, b) => *self.enums.get(a)?.get(b)?,
            E::Name(n) => match self.var(n).ok()? {
                (Var { place: Where::Const, first: Some(e), .. }, _) => self.known(&e, most)?,
                _ => return None,
            },
            E::Two(op, a, b) => {
                let (a, b) = (self.known(a, most)?, self.known(b, most)?);
                match op {
                    Op::Add => a.checked_add(b)?,
                    Op::Sub => a.checked_sub(b)?,
                    Op::Mul => a.checked_mul(b)?,
                    _ => return None,
                }
            }
            _ => return None,
        })
    }

    // -- code

    fn put(&mut self, op: u16, v: u16) {
        self.code.push((op, v));
    }

    fn long(&mut self, op: u16, v: u32) {
        self.put(op, 0);
        self.data.push(self.code.len());
        self.code.push(((v >> 16) as u16, v as u16));
    }

    fn number(&mut self, v: i64) -> Done {
        let u = u32::try_from(v.unsigned_abs()).map_err(|_| "a number is too large")?;
        if u <= 0x7FFF { self.put(PUSHIS, u as u16) } else { self.long(PUSHI, u) }
        if v < 0 {
            self.put(MINUS, 0);
        }
        Ok(())
    }

    fn comm(&mut self, name: &str) -> Done {
        let f = self.functions.get(name).ok_or_else(|| format!("the game has no {name}"))?.0;
        self.put(COMM, f);
        Ok(())
    }

    fn label(&mut self, name: &str) -> usize {
        self.labels.push((name.into(), None));
        self.labels.len() - 1
    }

    fn here(&mut self, l: usize) {
        self.landed = self.code.len();
        self.labels[l].1 = Some(self.landed);
    }

    fn jump(&mut self, op: u16, l: usize) -> Done {
        self.put(op, u16::try_from(l).map_err(|_| "too many jumps")?);
        Ok(())
    }

    fn within<T>(&mut self, f: impl FnOnce(&mut Self) -> Result<T, String>) -> Result<T, String> {
        self.scopes.push(Scope::default());
        let r = f(self);
        self.scopes.pop();
        r
    }

    fn procedure(&mut self, kind: Kind, name: &str, params: &[Param], body: &[S]) -> Done {
        self.gives = kind;
        self.named.clear();
        self.within(|m| {
            m.put(PROC, m.procs[name].no);
            m.names_of_labels(body)?;
            let args = m.args;
            if !params.is_empty() {
                m.put(POPREG, 0);
                for p in params {
                    let at = m.declare(&Var { place: Where::Local(None), kind: p.kind, name: p.name.clone(), many: p.many, first: None })?;
                    for i in 0..p.many.unwrap_or(1) {
                        let k = (p.kind == Kind::Float) as usize;
                        if p.out {
                            m.args[k] += 1;
                        } else {
                            m.put([POPLIX, POPLFX][k], at as u16 + i);
                        }
                    }
                }
                m.put(PUSHREG, 0);
            }
            m.args = args;
            let (explicit, last, body) = match body.split_last() {
                Some((S::Return(v), rest)) => (true, v.clone(), rest),
                _ => (false, None, body),
            };
            m.all(body)?;
            let mut n = args;
            for p in params {
                let k = (p.kind == Kind::Float) as usize;
                if p.out {
                    let at = m.var(&p.name)?.1;
                    m.put([PUSHLIX, PUSHLFX][k], at as u16);
                    m.put([POPLIX, POPLFX][k], n[k]);
                }
                n[k] += p.out as u16;
            }
            if last.is_none() && m.gives != Kind::Void {
                m.put(END, 0); /* it ends where nothing comes any more */
                return Ok(());
            }
            m.back_to(last.as_ref())?;
            if explicit {
                m.put(END, 0); /* as the game's own have it */
            }
            Ok(())
        })
    }

    /// The names that are jumped to are known in the whole procedure.
    fn names_of_labels(&mut self, l: &[S]) -> Done {
        for s in l {
            match s {
                S::Label(n) => {
                    let i = self.label(n);
                    if self.named.insert(n.clone(), i).is_some() {
                        return Err(format!("{n}: there twice"));
                    }
                }
                S::Many(l) => self.names_of_labels(l)?,
                S::If(_, a, b) => {
                    self.names_of_labels(std::slice::from_ref(a))?;
                    if let Some(b) = b {
                        self.names_of_labels(std::slice::from_ref(b))?;
                    }
                }
                S::For(_, _, _, s) | S::While(_, s) => self.names_of_labels(std::slice::from_ref(s))?,
                S::Switch(_, l) => l.iter().try_for_each(|c| self.names_of_labels(&c.1))?,
                _ => {}
            }
        }
        Ok(())
    }

    fn all(&mut self, l: &[S]) -> Done {
        l.iter().try_for_each(|s| self.does(s))
    }

    fn back_to(&mut self, v: Option<&E>) -> Done {
        match (v, self.gives) {
            (Some(_), Kind::Void) => return Err("it gives nothing back".into()),
            (None, Kind::Int | Kind::Float) => return Err("it has to give something back".into()),
            (Some(e), k) => {
                self.value(e)?;
                let k = (k == Kind::Float) as usize;
                self.put([POPLIX, POPLFX][k], self.back[k]);
            }
            (None, Kind::Void) => {}
        }
        self.put(END, 0);
        Ok(())
    }

    fn does(&mut self, s: &S) -> Done {
        match s {
            S::Nothing => {}
            S::Many(l) => self.within(|m| m.all(l))?,
            S::Var(v) => {
                let at = self.declare(v)?;
                if v.place != Where::Const
                    && let Some(e) = &v.first
                {
                    self.set(v, at, e)?;
                }
            }
            S::Label(n) => {
                let l = self.named[n];
                self.here(l);
            }
            S::Do(e) => self.expression(e, true)?,
            S::If(c, yes, no) => {
                /* "if (!x) goto there" is what the machine itself does */
                if let (E::Not(x), None, Some(n)) = (c, no, only_goto(yes)) {
                    self.value(x)?;
                    let l = *self.named.get(n).ok_or_else(|| format!("{n}: jumped to, and not there"))?;
                    return self.jump(IF, l);
                }
                self.value(c)?;
                let end = self.label("end");
                let other = if no.is_some() { self.label("else") } else { end };
                self.jump(IF, other)?;
                self.within(|m| m.does(yes))?;
                if let Some(no) = no {
                    if self.landed == self.code.len() || self.code.last().is_none_or(|c| c.0 != GOTO) {
                        self.jump(GOTO, end)?;
                    }
                    self.here(other);
                    self.within(|m| m.does(no))?;
                }
                self.here(end);
            }
            S::For(first, c, after, body) => self.within(|m| {
                m.does(first)?;
                let (cond, next, end) = (m.label("for"), m.label("next"), m.label("end"));
                m.here(cond);
                m.value(c)?;
                m.jump(IF, end)?;
                m.around(Some(end), Some(next), |m| m.does(body))?;
                m.here(next);
                m.expression(after, true)?;
                m.jump(GOTO, cond)?;
                m.here(end);
                Ok(())
            })?,
            S::While(c, body) => {
                let (cond, end) = (self.label("while"), self.label("end"));
                self.here(cond);
                self.value(c)?;
                self.jump(IF, end)?;
                self.around(Some(end), Some(cond), |m| m.does(body))?;
                self.jump(GOTO, cond)?;
                self.here(end);
            }
            S::Break | S::Continue => {
                let l = self.scopes.iter().rev().find_map(|x| if matches!(s, S::Break) { x.end } else { x.again });
                self.jump(GOTO, l.ok_or("break or continue outside of a loop")?)?;
            }
            S::Return(v) => self.back_to(v.as_ref())?,
            S::Goto(n) => {
                let l = *self.named.get(n).ok_or_else(|| format!("{n}: jumped to, and not there"))?;
                self.jump(GOTO, l)?;
            }
            S::GotoCase(c) => {
                let key = c.as_ref().map(|c| format!("{c:?}"));
                let l = self.scopes.iter().rev().find_map(|s| s.cases.iter().find(|x| x.0 == key)).ok_or("goto case: no such case")?.1;
                self.jump(GOTO, l)?;
            }
            S::Switch(on, of) => self.within(|m| {
                let end = m.label("end");
                let at: Vec<usize> = of.iter().map(|_| m.label("case")).collect();
                let s = m.scopes.last_mut().ok_or("switch")?;
                s.end = Some(end);
                s.cases = of.iter().zip(&at).map(|(c, l)| (c.0.as_ref().map(|c| format!("{c:?}")), *l)).collect();
                for (c, l) in of.iter().zip(&at) {
                    if let Some(c) = &c.0 {
                        m.value(c)?;
                        m.value(on)?;
                        m.put(code_of(Op::Neq), 0);
                        m.jump(IF, *l)?;
                    }
                }
                let default = of.iter().position(|c| c.0.is_none());
                match default {
                    Some(d) => m.jump(GOTO, at[d])?,
                    None => m.jump(GOTO, end)?,
                }
                for (c, l) in of.iter().zip(&at) {
                    m.here(*l);
                    m.all(&c.1)?;
                }
                m.here(end);
                Ok(())
            })?,
            S::Enum(..) | S::Function(..) | S::Proc(..) => return Err("something that cannot stand in a procedure".into()),
        }
        Ok(())
    }

    fn around(&mut self, end: Option<usize>, again: Option<usize>, f: impl FnOnce(&mut Self) -> Done) -> Done {
        self.within(|m| {
            if let Some(s) = m.scopes.last_mut() {
                (s.end, s.again) = (end, again);
            }
            f(m)
        })
    }

    fn value(&mut self, e: &E) -> Done {
        self.expression(e, false)
    }

    /// alone: nobody takes what it gives.
    fn expression(&mut self, e: &E, alone: bool) -> Done {
        if alone && !matches!(e, E::Call(..) | E::Step(..) | E::Set(..)) {
            return Err("a value that nobody takes".into());
        }
        if self.code.len() > CODE_MOST {
            return Err("the script is too long".into());
        }
        match e {
            E::Int(v) => self.number(*v)?,
            E::Float(v) => {
                self.long(PUSHF, v.abs().to_bits());
                if v.is_sign_negative() {
                    self.put(MINUS, 0);
                }
            }
            E::Text(s) => {
                let at = match self.text_at.get(s) {
                    Some(at) => *at,
                    None => {
                        let at = u16::try_from(self.texts.len()).map_err(|_| "too much text")?;
                        if !s.is_ascii() || s.contains('\0') {
                            return Err("a text with letters the game's scripts do not have".into());
                        }
                        self.texts.extend(s.as_bytes());
                        self.texts.push(0);
                        self.text_at.insert(s.clone(), at);
                        at
                    }
                };
                self.put(PUSHSTR, at);
            }
            E::Name(n) => {
                let (v, at) = self.var(n)?;
                if v.many.is_some() {
                    return Err(format!("{n}: which of them?"));
                }
                self.get(&v, at, 0)?;
            }
            E::Member(a, b) => {
                let v = *self.enums.get(a).and_then(|e| e.get(b)).ok_or_else(|| format!("{a}.{b}: not known"))?;
                self.number(v)?;
            }
            E::At(n, i) => {
                let (v, at) = self.var(n)?;
                let many = v.many.ok_or_else(|| format!("{n}: only one of it"))?;
                self.one_of(i, many, |m, k| m.get(&v, at, k))?;
            }
            E::Call(n, of) => self.call(n, of, alone)?,
            E::Not(e) => {
                self.value(e)?;
                self.put(NOT, 0);
            }
            E::Minus(e) => {
                self.value(e)?;
                self.put(MINUS, 0);
            }
            E::Step(n, up, old) => {
                let (v, at) = self.var(n)?;
                if !alone && *old {
                    self.get(&v, at, 0)?; /* stays below on the stack */
                }
                self.put(PUSHIS, 1);
                self.get(&v, at, 0)?;
                self.put(code_of(if *up { Op::Add } else { Op::Sub }), 0);
                self.take(&v, at)?;
                if !alone && !*old {
                    self.get(&v, at, 0)?;
                }
            }
            E::Two(Op::Rest, a, b) => {
                /* a - a / b * b */
                self.value(b)?;
                self.value(b)?;
                self.value(a)?;
                self.put(code_of(Op::Div), 0);
                self.put(code_of(Op::Mul), 0);
                self.value(a)?;
                self.put(code_of(Op::Sub), 0);
            }
            E::Two(op, a, b) => {
                self.value(b)?;
                self.value(a)?;
                self.put(code_of(*op), 0);
            }
            E::Set(op, to, what) => {
                let worked;
                let what = match op {
                    None => &**what,
                    Some(op) => {
                        worked = E::Two(*op, to.clone(), what.clone());
                        &worked
                    }
                };
                match &**to {
                    E::Name(n) => {
                        let (v, at) = self.var(n)?;
                        self.set(&v, at, what)?;
                    }
                    E::At(n, i) => {
                        let (v, at) = self.var(n)?;
                        let many = v.many.ok_or_else(|| format!("{n}: only one of it"))?;
                        self.value(what)?;
                        self.one_of(i, many, |m, k| m.take(&v, at + u32::from(k)))?;
                    }
                    _ => return Err("nothing that could be set".into()),
                }
                if !alone {
                    self.value(to)?;
                }
            }
            E::List(_) => return Err("a list where a value should be".into()),
        }
        Ok(())
    }

    /// Something for the one of many that `i` says: known now, or found out while the script runs.
    fn one_of(&mut self, i: &E, many: u16, mut f: impl FnMut(&mut Self, u16) -> Done) -> Done {
        if let Some(k) = self.whole(i) {
            return f(self, u16::try_from(k).ok().filter(|k| *k < many).ok_or("there are not so many")?);
        }
        let end = self.label("end");
        for k in 0..many {
            let not = self.label("not");
            self.put(PUSHIS, k);
            self.value(i)?;
            self.put(code_of(Op::Eq), 0);
            self.jump(IF, not)?;
            f(self, k)?;
            self.jump(GOTO, end)?;
            self.here(not);
        }
        self.here(end);
        Ok(())
    }

    fn get(&mut self, v: &Var, at: u32, k: u16) -> Done {
        let f = v.kind == Kind::Float;
        let n = at + u32::from(k);
        match v.place {
            Where::Local(_) => self.put(if f { PUSHLFX } else { PUSHLIX }, n as u16),
            Where::Global(_) => self.put(if f { PUSHIF } else { PUSHIX }, n as u16),
            Where::Const => {
                let e = match &v.first {
                    Some(E::List(l)) => l.get(k as usize).cloned(),
                    e => e.clone(),
                };
                self.scopes.push(Scope::default());
                let r = if self.scopes.len() > 400 { Err("a constant that needs itself".into()) } else { self.value(&e.ok_or("a constant without a value")?) };
                self.scopes.pop();
                r?;
            }
            Where::AiLocal(_) | Where::AiGlobal(_) | Where::Bit(_) | Where::Count(_) => {
                self.number(i64::from(n))?;
                self.comm(match v.place {
                    Where::AiLocal(_) => "AI_GET_LOCAL_PARAM",
                    Where::AiGlobal(_) => "AI_GET_GLOBAL",
                    Where::Bit(_) => "BIT_CHK",
                    _ => "GET_COUNT",
                })?;
                self.put(PUSHREG, 0);
            }
        }
        Ok(())
    }

    /// What lies on the stack goes into it.
    fn take(&mut self, v: &Var, at: u32) -> Done {
        let f = v.kind == Kind::Float;
        match v.place {
            Where::Local(_) => self.put(if f { POPLFX } else { POPLIX }, at as u16),
            Where::Global(_) => self.put(if f { POPFX } else { POPIX }, at as u16),
            Where::Const => return Err(format!("{}: stays as it is", v.name)),
            Where::Bit(_) => {
                let (no, end) = (self.label("off"), self.label("end"));
                self.jump(IF, no)?;
                self.number(i64::from(at))?;
                self.comm("BIT_ON")?;
                self.jump(GOTO, end)?;
                self.here(no);
                self.number(i64::from(at))?;
                self.comm("BIT_OFF")?;
                self.here(end);
            }
            Where::AiLocal(_) | Where::AiGlobal(_) | Where::Count(_) => {
                self.number(i64::from(at))?;
                self.comm(match v.place {
                    Where::AiLocal(_) => "AI_SET_LOCAL_PARAM",
                    Where::AiGlobal(_) => "AI_SET_GLOBAL",
                    _ => "SET_COUNT",
                })?;
            }
        }
        Ok(())
    }

    fn set(&mut self, v: &Var, at: u32, e: &E) -> Done {
        match (v.many, e) {
            (Some(n), E::List(l)) if l.len() == n as usize => {
                for (k, e) in l.iter().enumerate() {
                    self.value(e)?;
                    self.take(v, at + k as u32)?;
                }
                Ok(())
            }
            (None, e) if !matches!(e, E::List(_)) => {
                self.value(e)?;
                self.take(v, at)
            }
            _ => Err(format!("{}: not as many as it has", v.name)),
        }
    }

    fn call(&mut self, name: &str, of: &[(bool, E)], alone: bool) -> Done {
        if let Some(p) = self.procs.get(name) {
            let (kind, params, no) = (p.kind, p.params.clone(), p.no);
            if of.len() != params.len() {
                return Err(format!("{name}: takes {}, gets {}", params.len(), of.len()));
            }
            let args = self.args;
            let mut outs = Vec::new();
            for ((out, e), p) in of.iter().zip(&params).rev() {
                let k = (p.kind == Kind::Float) as usize;
                let many = p.many.unwrap_or(1);
                if *out {
                    let E::Name(n) = e else { return Err(format!("{name}: out needs a variable")) };
                    outs.push((n.clone(), self.args[k]));
                    self.args[k] += many;
                } else if p.many.is_some() {
                    let E::Name(n) = e else { return Err(format!("{name}: needs a list")) };
                    let (v, at) = self.var(n)?;
                    if v.many.is_none_or(|m| m < many) {
                        return Err(format!("{n}: not as many as {name} takes"));
                    }
                    for i in (0..many).rev() {
                        self.get(&v, at, i)?;
                    }
                } else {
                    self.value(e)?;
                }
            }
            self.args = args;
            self.put(CALL, no);
            for (n, from) in outs.into_iter().rev() {
                let (v, at) = self.var(&n)?;
                self.put(if v.kind == Kind::Float { PUSHLFX } else { PUSHLIX }, from);
                self.take(&v, at)?;
            }
            if !alone {
                match kind {
                    Kind::Void => return Err(format!("{name}: gives nothing back")),
                    Kind::Int => self.put(PUSHLIX, self.back[0]),
                    Kind::Float => self.put(PUSHLFX, self.back[1]),
                }
            }
            return Ok(());
        }
        let unknown = name.strip_prefix("UNKNOWN_FUNCTION_").and_then(|n| n.parse::<u16>().ok());
        let (no, n, gives) = match (self.functions.get(name), unknown) {
            (Some(f), _) => *f,
            (None, Some(no)) => (no, of.len(), true),
            _ => return Err(format!("the game has no {name}")),
        };
        if of.len() > n {
            return Err(format!("{name}: takes {n}, gets {}", of.len()));
        } /* too few: the game takes what lies on its stack; the tools let it pass, and so do mods */
        for (out, e) in of.iter().rev() {
            if *out {
                return Err(format!("{name}: has no out"));
            }
            self.value(e)?;
        }
        self.put(COMM, no);
        if !alone {
            if !gives {
                return Err(format!("{name}: gives nothing back"));
            }
            self.put(PUSHREG, 0);
        }
        Ok(())
    }
}

fn only_goto(s: &S) -> Option<&String> {
    match s {
        S::Goto(n) => Some(n),
        S::Many(l) if l.len() == 1 => only_goto(&l[0]),
        _ => None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const NAMES: [&str; 36] = [
        "PUSHI", "PUSHF", "PUSHIX", "PUSHIF", "PUSHREG", "POPIX", "POPFX", "PROC", "COMM", "END", "JUMP", "CALL", "RUN", "GOTO", "ADD", "SUB", "MUL", "DIV", "MINUS", "NOT", "OR", "AND", "EQ", "NEQ", "S", "L", "SE", "LE", "IF", "PUSHIS",
        "PUSHLIX", "PUSHLFX", "POPLIX", "POPLFX", "PUSHSTR", "POPREG",
    ];

    fn be(b: &[u8], at: usize) -> usize {
        u32::from_be_bytes(b[at..at + 4].try_into().unwrap()) as usize
    }

    /// The instructions of a finished script in words, jumps as the number of the instruction they lead to.
    fn listing(b: &[u8]) -> String {
        assert_eq!((be(b, 4), &b[8..12], be(b, 16)), (b.len(), &b"FLW0"[..], 5));
        let part = |k: usize| (be(b, 0x20 + 16 * k + 4), be(b, 0x20 + 16 * k + 8), be(b, 0x20 + 16 * k + 12));
        let (_, n, at) = part(2);
        let places = part(1).2;
        let mut long = false;
        (0..n)
            .map(|i| {
                let (op, v) = (be(b, at + 4 * i) >> 16, be(b, at + 4 * i) & 0xFFFF);
                if std::mem::take(&mut long) {
                    return format!("{:x}", op << 16 | v);
                }
                long = op < 2;
                match op {
                    13 | 28 => format!("{}>{}", NAMES[op], be(b, places + 56 * v + 48)),
                    _ if v > 0 => format!("{} {v}", NAMES[op]),
                    _ => NAMES[op].to_string(),
                }
            })
            .collect::<Vec<_>>()
            .join(" ")
    }

    fn of(s: &str) -> String {
        script(s).map(|b| listing(&b)).unwrap_or_else(|e| e)
    }

    #[test]
    fn sums_and_calls() {
        assert_eq!(of("void A() { WAIT( 3 + 2 * -1 ); }"), "PROC PUSHIS 1 MINUS PUSHIS 2 MUL PUSHIS 3 ADD COMM 1 END");
        assert_eq!(of("int x; void A() { x = 70000; x += 1; x++; }"), "PROC PUSHI 11170 POPLIX PUSHIS 1 PUSHLIX ADD POPLIX PUSHIS 1 PUSHLIX ADD POPLIX END");
        assert_eq!(of("void A() { B( 1, 2 ); } int B( int a, int b ) { return a; }"), "PROC PUSHIS 2 PUSHIS 1 CALL 1 END PROC 1 POPREG POPLIX 1 POPLIX 2 PUSHREG PUSHLIX 1 POPLIX END END");
        assert_eq!(of("float f; void A() { f = -1.5f; PUTS( \"hi\" ); PUTS( \"hi\" ); }"), "PROC PUSHF 3fc00000 MINUS POPLFX PUSHSTR COMM 3 PUSHSTR COMM 3 END");
        assert_eq!(of("void A() { int r = 7 % 4; }"), "PROC PUSHIS 4 PUSHIS 4 PUSHIS 7 DIV MUL PUSHIS 7 SUB POPLIX END");
    }

    #[test]
    fn ways() {
        assert_eq!(of("int x; void A() { if ( x == 1 ) { SYNC(); } else { x = 2; } SYNC(); }"), "PROC PUSHIS 1 PUSHLIX EQ IF>7 COMM GOTO>9 PUSHIS 2 POPLIX COMM END");
        assert_eq!(of("int x; void A() { while ( x < 3 ) { if ( x == 2 ) break; x++; } }"), "PROC PUSHIS 3 PUSHLIX S IF>15 PUSHIS 2 PUSHLIX EQ IF>10 GOTO>15 PUSHIS 1 PUSHLIX ADD POPLIX GOTO>1 END");
        assert_eq!(of("void A() { for ( int i = 0; i < 2; ++i ) { SYNC(); } }"), "PROC PUSHIS POPLIX PUSHIS 2 PUSHLIX S IF>13 COMM PUSHIS 1 PUSHLIX ADD POPLIX GOTO>3 END");
        assert_eq!(of("int x; void A() { if ( !x ) { goto out; } SYNC(); out: SYNC(); }"), "PROC PUSHLIX IF>4 COMM COMM END");
        assert_eq!(of("int x; void A() { switch ( x ) { case 1: SYNC(); break; default: WAIT( 1 ); } }"), "PROC PUSHIS 1 PUSHLIX NEQ IF>6 GOTO>8 COMM GOTO>10 PUSHIS 1 COMM 1 END");
        /* the way out of the first bracket stays though it stands behind another jump */
        assert_eq!(of("int x; void A() { l: if ( x ) { if ( x ) { SYNC(); } else { goto l; } } else { x = 1; } }"), "PROC PUSHLIX IF>9 PUSHLIX IF>7 COMM GOTO>8 GOTO>1 GOTO>11 PUSHIS 1 POPLIX END");
    }

    #[test]
    fn places_of_every_kind() {
        assert_eq!(of("global int g; bit( 5 ) bool b; const int C = 3; enum E { P, Q = 4, R } void A() { g = C; b = true; WAIT( E.R ); }"), "PROC PUSHIS 3 POPIX 255 PUSHIS 1 IF>8 PUSHIS 5 COMM 12 GOTO>10 PUSHIS 5 COMM 13 PUSHIS 5 COMM 1 END");
        assert_eq!(of("void A() { int l[2] = { 4, 5 }; WAIT( l[1] ); }"), "PROC PUSHIS 4 POPLIX PUSHIS 5 POPLIX 1 PUSHLIX 1 COMM 1 END");
        assert_eq!(of("void A() { int v; B( out v ); } void B( out int o ) { o = 9; }"), "PROC CALL 1 PUSHLIX POPLIX 1 END PROC 1 POPREG PUSHREG PUSHIS 9 POPLIX 2 PUSHLIX 2 POPLIX END");
    }

    #[test]
    fn what_mods_get_wrong() {
        let right = of("void A() { if ( 1 ) { SYNC(); } }");
        assert_eq!(of("void A() { if ( 1 { SYNC(); } }"), right);
        assert_eq!(of("void A() { if ( 1 ) ) { SYNC(); } }"), right);
        assert_eq!(of("void A() { if AI_CHK_ENIDWEAK( 1 ) { SYNC(); } }"), right);
        for (s, e) in [
            ("void A() { NOPE(); }", "A: the game has no NOPE"),
            ("void A() { WAIT( 1, 2 ); }", "A: WAIT: takes 1, gets 2"),
            ("void A() { goto x; }", "A: x: jumped to, and not there"),
            ("void A() { int a; int a; }", "A: a: there twice"),
            ("void A() {", "line 1: '}' is missing before the end"),
            ("import( \"x.flow\" ); void A() {}", "line 1: it needs another script (import)"),
            ("", "nothing in it"),
        ] {
            assert_eq!(of(s), e);
        }
    }

    /// Whatever comes in, something comes out, and it does not take for ever.
    #[test]
    fn any_text() {
        std::thread::Builder::new().stack_size(64 << 20).spawn(texts_of_every_kind).unwrap().join().unwrap();
    }

    fn texts_of_every_kind() {
        let whole = "int s; const int C = 2;\nvoid A( int a, out float f ) { int l[3] = { 1, C, 3 }; if ( a && ( l[a] >= 2 || !s ) ) { s++; } else if ( s ) { return; } l[s] = -4; B(); x: for ( ; s < 3; s++ ) { goto x; } }\nint B() { switch ( s ) { case 1: break; default: SYNC(); } while ( true ) { continue; } return 0x10; } // é \"\n/* */ enum E { P = 1 }";
        let marks: Vec<usize> = whole.char_indices().map(|c| c.0).chain([whole.len()]).collect();
        assert!(made(whole).is_ok(), "{:?}", made(whole).err());
        for &i in &marks {
            let _ = made(&whole[..i]);
            let _ = made(&whole[i..]);
        }
        let words = ["int ", "void ", "A", "B", "( ", " )", "{ ", "} ", "; ", ", ", "=", "==", "+", "-", "!", "++", "if ", "else ", "for ", "while ", "switch ", "case ", "default", ":", "goto ", "return ", "1", "2.5f", "\"t\"", "[", "]", ".", "const ", "enum ", "out ", "SYNC()", "s"];
        let mut seed = 7u32;
        for _ in 0..30000 {
            let mut t = String::from("int s; void A() { ");
            for _ in 0..20 {
                seed = seed.wrapping_mul(1664525).wrapping_add(1013904223);
                t += words[(seed >> 16) as usize % words.len()];
            }
            let _ = made(&t);
        }
        for s in ["(", "{", "!", "-", "if ( 1 ) ", "s = ", "1 + ", "A( "] {
            let _ = made(&("void A() { ".to_string() + &s.repeat(50_000)));
            let _ = made(&("void A() { WAIT( ".to_string() + &s.repeat(50_000)));
        }
        let mut ask = String::from("const int c0 = 1;");
        for i in 0..200 {
            ask += &format!("const int c{} = c{i} + c{i};", i + 1);
        }
        assert!(made(&(ask + "void A() { WAIT( c200 ); }")).is_err());
    }
}
