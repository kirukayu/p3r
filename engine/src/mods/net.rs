//! The tables of a program made for .NET: what its types, fields and methods are called, the code of each, and the words it holds. Everything in it is a
//! stranger's: nothing is taken to be there without a look.

use std::collections::HashMap;

pub fn byte(b: &[u8], at: usize) -> Option<usize> {
    b.get(at).map(|&x| x as usize)
}

pub fn word(b: &[u8], at: usize) -> Option<usize> {
    Some(byte(b, at)? | byte(b, at.checked_add(1)?)? << 8)
}

pub fn long(b: &[u8], at: usize) -> Option<usize> {
    Some(word(b, at)? | word(b, at.checked_add(2)?)? << 16)
}

/// Where an address of the loaded program lies in its file.
fn place(b: &[u8], address: usize) -> Option<usize> {
    let pe = long(b, 0x3C)?;
    if b.get(pe..pe.checked_add(4)?)? != b"PE\0\0" {
        return None;
    }
    let sections = pe + 24 + word(b, pe + 20)?;
    (0..word(b, pe + 6)?).map(|i| sections + 40 * i).find_map(|s| {
        let (from, there, raw) = (long(b, s + 12)?, long(b, s + 16)?, long(b, s + 20)?);
        let into = address.checked_sub(from).filter(|&d| d < there)?;
        raw.checked_add(into)
    })
}

pub const TYPE_REF: usize = 0x01;
pub const TYPE: usize = 0x02;
pub const FIELD: usize = 0x04;
pub const METHOD: usize = 0x06;
pub const MEMBER: usize = 0x0A;
pub const CONSTANT: usize = 0x0B;
pub const SAID: usize = 0x0C;
pub const OWNS: usize = 0x15;
pub const PROPERTY: usize = 0x17;
pub const MADE: usize = 0x2B;
const TABLES: usize = 0x2D;

/// What a column holds.
#[derive(Clone, Copy)]
enum C {
    Two,
    Four,
    Text,
    Guid,
    Blob,
    /// A row of this table.
    To(usize),
    /// A row of one of these, and so many bits that say of which.
    Of(&'static [usize], u32),
}

const DEF_OR_REF: C = C::Of(&[0x02, 0x01, 0x1B], 2);
const HAS_SAID: C = C::Of(&[0x06, 0x04, 0x01, 0x02, 0x08, 0x09, 0x0A, 0x00, 0x0E, 0x17, 0x14, 0x11, 0x1A, 0x1B, 0x20, 0x23, 0x26, 0x27, 0x28, 0x2A, 0x2C, 0x2B], 5);
const EITHER: C = C::Of(&[0x06, 0x0A], 1);
const LIES: C = C::Of(&[0x26, 0x23, 0x27], 2);

/// The columns of every table up to the last one of use here.
const COLUMNS: [&[C]; TABLES] = [
    &[C::Two, C::Text, C::Guid, C::Guid, C::Guid],
    &[C::Of(&[0x00, 0x1A, 0x23, 0x01], 2), C::Text, C::Text],
    &[C::Four, C::Text, C::Text, DEF_OR_REF, C::To(0x04), C::To(0x06)],
    &[C::To(0x04)],
    &[C::Two, C::Text, C::Blob],
    &[C::To(0x06)],
    &[C::Four, C::Two, C::Two, C::Text, C::Blob, C::To(0x08)],
    &[C::To(0x08)],
    &[C::Two, C::Two, C::Text],
    &[C::To(0x02), DEF_OR_REF],
    &[C::Of(&[0x02, 0x01, 0x1A, 0x06, 0x1B], 3), C::Text, C::Blob],
    &[C::Two, C::Of(&[0x04, 0x08, 0x17], 2), C::Blob],
    &[HAS_SAID, C::Of(&[0x06, 0x0A], 3), C::Blob],
    &[C::Of(&[0x04, 0x08], 1), C::Blob],
    &[C::Two, C::Of(&[0x02, 0x06, 0x20], 2), C::Blob],
    &[C::Two, C::Four, C::To(0x02)],
    &[C::Four, C::To(0x04)],
    &[C::Blob],
    &[C::To(0x02), C::To(0x14)],
    &[C::To(0x14)],
    &[C::Two, C::Text, DEF_OR_REF],
    &[C::To(0x02), C::To(0x17)],
    &[C::To(0x17)],
    &[C::Two, C::Text, C::Blob],
    &[C::Two, C::To(0x06), C::Of(&[0x14, 0x17], 1)],
    &[C::To(0x02), EITHER, EITHER],
    &[C::Text],
    &[C::Blob],
    &[C::Two, C::Of(&[0x04, 0x06], 1), C::Text, C::To(0x1A)],
    &[C::Four, C::To(0x04)],
    &[C::Four, C::Four],
    &[C::Four],
    &[C::Four, C::Two, C::Two, C::Two, C::Two, C::Four, C::Blob, C::Text, C::Text],
    &[C::Four],
    &[C::Four, C::Four, C::Four],
    &[C::Two, C::Two, C::Two, C::Two, C::Four, C::Blob, C::Text, C::Text, C::Blob],
    &[C::Four, C::To(0x23)],
    &[C::Four, C::Four, C::Four, C::To(0x23)],
    &[C::Four, C::Text, C::Blob],
    &[C::Four, C::Four, C::Text, C::Text, LIES],
    &[C::Four, C::Four, C::Text, LIES],
    &[C::To(0x02), C::To(0x02)],
    &[C::Two, C::Two, C::Of(&[0x02, 0x06], 1), C::Text],
    &[EITHER, C::Blob],
    &[C::To(0x2A), DEF_OR_REF],
];

struct Table<'a> {
    rows: &'a [u8],
    long: usize,
    count: usize,
    /// Where each column begins, and how wide it is.
    at: Vec<(usize, usize)>,
}

pub struct Net<'a> {
    b: &'a [u8],
    names: &'a [u8],
    words: &'a [u8],
    blobs: &'a [u8],
    tables: Vec<Table<'a>>,
}

/// The code of a method: its steps alone.
pub struct Code<'a>(pub &'a [u8]);

impl<'a> Net<'a> {
    pub fn of(b: &'a [u8]) -> Option<Self> {
        let head = long(b, 0x3C)?.checked_add(24)?;
        let more = match word(b, head)? {
            0x10B => 96,
            0x20B => 112,
            _ => return None,
        };
        let own = place(b, long(b, head + more + 14 * 8)?)?;
        let meta = b.get(place(b, long(b, own + 8)?)?..)?;
        if meta.get(..4)? != b"BSJB" {
            return None;
        }
        let mut at = 16 + long(meta, 12)?;
        let mut parts: HashMap<Vec<u8>, &[u8]> = HashMap::new();
        let many = word(meta, at.checked_add(2)?)?;
        at += 4;
        for _ in 0..many.min(16) {
            let name = meta.get(at + 8..)?.iter().take(32).take_while(|&&c| c != 0).copied().collect::<Vec<u8>>();
            let from = long(meta, at)?;
            parts.insert(name.clone(), meta.get(from..from.checked_add(long(meta, at + 4)?)?)?);
            at += 8 + (name.len() + 4) / 4 * 4;
        }
        let t = *parts.get(&b"#~"[..]).or(parts.get(&b"#-"[..]))?;
        let (sizes, valid) = (byte(t, 6)?, long(t, 8)? as u64 | (long(t, 12)? as u64) << 32);
        let mut count = [0; 64];
        let mut at = 24;
        for (_, n) in count.iter_mut().enumerate().filter(|(k, _)| valid >> k & 1 == 1) {
            *n = long(t, at)?;
            at += 4;
            if *n > 1 << 24 {
                return None;
            }
        }
        if sizes & 0x40 != 0 {
            at += 4;
        }
        let wide = |c: C| match c {
            C::Two => 2,
            C::Four => 4,
            C::Text => [2, 4][sizes & 1],
            C::Guid => [2, 4][sizes >> 1 & 1],
            C::Blob => [2, 4][sizes >> 2 & 1],
            C::To(k) => [2, 4][usize::from(count[k] >= 1 << 16)],
            C::Of(all, bits) => [2, 4][usize::from(all.iter().any(|&k| count[k] >= 1 << (16 - bits)))],
        };
        let mut tables = Vec::with_capacity(TABLES);
        for (k, columns) in COLUMNS.iter().enumerate() {
            let (mut long, mut own) = (0, Vec::with_capacity(columns.len()));
            for &c in *columns {
                own.push((long, wide(c)));
                long += wide(c);
            }
            // (what is cut off at the end is not there; the tables before it are whole)
            let rows = t.get(at.min(t.len())..at.checked_add(count[k] * long)?.min(t.len()))?;
            at += count[k] * long;
            tables.push(Table { rows, long, count: count[k], at: own });
        }
        let none: &[u8] = &[];
        let part = |n: &[u8]| parts.get(n).copied().unwrap_or(none);
        Some(Self { b, names: parts.get(&b"#Strings"[..])?, words: part(b"#US"), blobs: part(b"#Blob"), tables })
    }

    pub fn count(&self, table: usize) -> usize {
        self.tables.get(table).map_or(0, |t| t.count)
    }

    /// A column of a row; rows are counted from 1.
    pub fn get(&self, table: usize, row: usize, column: usize) -> Option<usize> {
        let t = self.tables.get(table)?;
        let &(at, wide) = t.at.get(column)?;
        let from = row.checked_sub(1)?.checked_mul(t.long)?.checked_add(at)?;
        if wide == 4 { long(t.rows, from) } else { word(t.rows, from) }
    }

    /// The same, of a column that holds a name.
    pub fn name(&self, table: usize, row: usize, column: usize) -> Option<&'a str> {
        let from = self.get(table, row, column)?;
        std::str::from_utf8(self.names.get(from..)?.split(|&c| c == 0).next()?).ok()
    }

    /// One that holds a row of one of several tables: which, and the row.
    pub fn one_of(&self, table: usize, row: usize, column: usize) -> Option<(usize, usize)> {
        let C::Of(all, bits) = COLUMNS.get(table)?.get(column)? else { return None };
        let v = self.get(table, row, column)?;
        // (the numbers of who made a remark begin at 2)
        let which = (v & ((1 << bits) - 1)).checked_sub(if table == SAID && column == 1 { 2 } else { 0 })?;
        Some((*all.get(which)?, v >> bits))
    }

    /// One that holds bytes.
    pub fn blob(&self, table: usize, row: usize, column: usize) -> Option<&'a [u8]> {
        let at = self.get(table, row, column)?;
        let (n, long) = packed(self.blobs, at)?;
        self.blobs.get(at + long..(at + long).checked_add(n)?)
    }

    /// Words out of the code.
    pub fn text(&self, at: usize) -> Option<String> {
        let (n, long) = packed(self.words, at)?;
        let b = self.words.get(at + long..(at + long).checked_add(n)?)?;
        Some(String::from_utf16_lossy(&b.chunks_exact(2).map(|c| u16::from_le_bytes([c[0], c[1]])).collect::<Vec<_>>()))
    }

    /// The rows of another table that belong to this one: fields and methods of a type.
    pub fn owned(&self, table: usize, row: usize, column: usize, of: usize) -> std::ops::Range<usize> {
        let end = self.count(of) + 1;
        let from = self.get(table, row, column).unwrap_or(end).clamp(1, end);
        from..self.get(table, row + 1, column).unwrap_or(end).clamp(from, end)
    }

    /// The type a method or a field belongs to.
    pub fn owner(&self, column: usize, row: usize) -> Option<usize> {
        let (mut low, mut high) = (1, self.count(TYPE) + 1);
        while low + 1 < high {
            let mid = (low + high) / 2;
            if self.get(TYPE, mid, column)? <= row { low = mid } else { high = mid }
        }
        (self.get(TYPE, low, column)? <= row).then_some(low)
    }

    pub fn code(&self, method: usize) -> Option<Code<'a>> {
        let at = place(self.b, self.get(METHOD, method, 0).filter(|&a| a != 0)?)?;
        let first = byte(self.b, at)?;
        let (from, n) = if first & 3 == 2 { (at + 1, first >> 2) } else { (at + (word(self.b, at)? >> 12) * 4, long(self.b, at + 4)?) };
        self.b.get(from..from.checked_add(n)?).map(Code)
    }
}

/// A number of one, two or four bytes, and how many.
pub fn packed(b: &[u8], at: usize) -> Option<(usize, usize)> {
    let a = byte(b, at)?;
    Some(match a {
        0..=0x7F => (a, 1),
        0x80..=0xBF => ((a & 0x3F) << 8 | byte(b, at + 1)?, 2),
        _ => ((a & 0x1F) << 24 | byte(b, at + 1)? << 16 | byte(b, at + 2)? << 8 | byte(b, at + 3)?, 4),
    })
}

/// A program for tests: tables given row by row, code laid before them.
#[cfg(test)]
pub struct Made {
    names: Vec<u8>,
    words: Vec<u8>,
    blobs: Vec<u8>,
    code: Vec<u8>,
    rows: [Vec<Vec<usize>>; TABLES],
}

#[cfg(test)]
impl Made {
    pub fn new() -> Self {
        Self { names: vec![0], words: vec![0], blobs: vec![0], code: vec![0], rows: std::array::from_fn(|_| Vec::new()) }
    }

    pub fn name(&mut self, s: &str) -> usize {
        self.names.extend(s.bytes().chain([0]));
        self.names.len() - s.len() - 1
    }

    /// Words of the code: what the code calls them by.
    pub fn text(&mut self, s: &str) -> u32 {
        let (at, b) = (self.words.len(), s.encode_utf16().flat_map(u16::to_le_bytes).collect::<Vec<_>>());
        self.words.push(b.len() as u8 + 1);
        self.words.extend(b.into_iter().chain([0]));
        0x7000_0000 | at as u32
    }

    pub fn blob(&mut self, b: &[u8]) -> usize {
        self.blobs.push(b.len() as u8);
        self.blobs.extend(b);
        self.blobs.len() - b.len() - 1
    }

    /// A method's steps: where they lie.
    pub fn steps(&mut self, b: &[u8]) -> usize {
        self.code.resize(self.code.len().next_multiple_of(4), 0);
        let at = self.code.len();
        self.code.extend([3, 0x30, 8, 0].into_iter().chain((b.len() as u32).to_le_bytes()).chain([0; 4]).chain(b.iter().copied()));
        0x2000 + at
    }

    pub fn row(&mut self, table: usize, row: &[usize]) -> u32 {
        self.rows[table].push(row.to_vec());
        (table as u32) << 24 | self.rows[table].len() as u32
    }

    pub fn whole(mut self) -> Vec<u8> {
        let mut t = vec![0, 0, 0, 0, 2, 0, 0, 1];
        t.extend((0..TABLES).filter(|&k| !self.rows[k].is_empty()).fold(0u64, |v, k| v | 1 << k).to_le_bytes());
        t.extend(0u64.to_le_bytes());
        self.rows.iter().filter(|r| !r.is_empty()).for_each(|r| t.extend((r.len() as u32).to_le_bytes()));
        for (k, rows) in self.rows.iter().enumerate() {
            for (c, v) in rows.iter().flat_map(|r| COLUMNS[k].iter().zip(r)) {
                t.extend(&(*v as u32).to_le_bytes()[..if matches!(c, C::Four) { 4 } else { 2 }]);
            }
        }
        let mut meta = b"BSJB\x01\0\x01\0\0\0\0\0\x0c\0\0\0v4.0.30319\0\0\0\0\x04\0".to_vec();
        let parts: [(&[u8], Vec<u8>); 4] = [(b"#~\0\0", t), (b"#Strings\0\0\0\0", self.names), (b"#US\0", self.words), (b"#Blob\0\0\0", self.blobs)];
        let mut at = meta.len() + parts.iter().map(|p| 8 + p.0.len()).sum::<usize>();
        for (n, d) in &parts {
            meta.extend((at as u32).to_le_bytes().into_iter().chain((d.len() as u32).to_le_bytes()));
            meta.extend(*n);
            at += d.len();
        }
        parts.iter().for_each(|p| meta.extend(&p.1));
        self.code.resize(self.code.len().next_multiple_of(4), 0);
        let head = self.code.len();
        let mut b = vec![0; 0x200];
        let put = |b: &mut Vec<u8>, at: usize, v: usize| b[at..at + 4].copy_from_slice(&(v as u32).to_le_bytes());
        put(&mut b, 0x3C, 0x80);
        b[0x80..0x84].copy_from_slice(b"PE\0\0");
        (b[0x86], b[0x94], b[0x98], b[0x99]) = (1, 224, 0x0B, 0x01);
        put(&mut b, 0x98 + 96 + 112, 0x2000 + head);
        for (at, v) in [(12, 0x2000), (16, 0x100000), (20, 0x200)] {
            put(&mut b, 0x98 + 224 + at, v);
        }
        b.extend(&self.code);
        b.resize(b.len() + 72, 0);
        put(&mut b, 0x200 + head + 8, 0x2000 + head + 72);
        b.extend(meta);
        b
    }
}
