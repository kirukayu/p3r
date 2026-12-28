//! Reads Zstandard frames (RFC 8878), and ZBIC, the console's own variant of them: the same but for its magic number and for the way
//! the entropy tables are written down (binary interpolative coding; worked out by kinnay, github.com/kinnay/zbic, GPL-2.0).

use std::io::{self, Read};

const ZSTD: u32 = 0xFD2F_B528;
const ZBIC: u32 = 0x4349_425A;

fn bad(what: &str) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, format!("zstd: {what}"))
}

type Res<T> = io::Result<T>;

/// Bits from the end of a block backwards; before its beginning there are zeros.
struct Back<'a> {
    data: &'a [u8],
    left: isize,
}

impl<'a> Back<'a> {
    fn new(data: &'a [u8]) -> Res<Self> {
        let last = *data.last().ok_or_else(|| bad("an empty bit stream"))?;
        if last == 0 {
            return Err(bad("a bit stream without its end mark"));
        }
        Ok(Self { data, left: data.len() as isize * 8 - last.leading_zeros() as isize - 1 })
    }

    #[inline(always)]
    fn load(&self, byte: usize) -> u64 {
        match self.data.get(byte..byte + 8) {
            Some(b) => u64::from_le_bytes(b.try_into().unwrap()),
            None => {
                let mut b = [0u8; 8];
                if byte < self.data.len() {
                    let t = &self.data[byte..];
                    b[..t.len()].copy_from_slice(t);
                }
                u64::from_le_bytes(b)
            }
        }
    }

    /// The next n bits (up to 56) without taking them.
    #[inline(always)]
    fn peek(&self, n: u32) -> u64 {
        let at = self.left - n as isize;
        let v = if at >= 0 { self.load(at as usize >> 3) >> (at & 7) } else if at > -64 { self.load(0) << -at } else { 0 };
        v & ((1u64 << n) - 1)
    }

    #[inline(always)]
    fn take(&mut self, n: u32) -> u64 {
        let v = self.peek(n);
        self.left -= n as isize;
        v
    }
}

#[derive(Clone, Copy, Default)]
struct Cell {
    symbol: u8,
    bits: u8,
    base: u16,
}

#[derive(Clone, Default)]
struct Fse {
    log: u32,
    cells: Vec<Cell>,
}

impl Fse {
    fn single(symbol: u8) -> Self {
        Self { log: 0, cells: vec![Cell { symbol, bits: 0, base: 0 }] }
    }

    fn new(counts: &[i16], log: u32) -> Res<Self> {
        let size = 1usize << log;
        let mut cells = vec![Cell::default(); size];
        let mut next = [0u16; 256];
        let mut high = size;
        for (s, &c) in counts.iter().enumerate() {
            if c == -1 {
                high -= 1;
                cells[high].symbol = s as u8;
                next[s] = 1;
            } else {
                next[s] = c as u16;
            }
        }
        let (step, mask, mut at) = ((size >> 1) + (size >> 3) + 3, size - 1, 0);
        for (s, &c) in counts.iter().enumerate() {
            for _ in 0..c.max(0) {
                cells[at].symbol = s as u8;
                loop {
                    at = (at + step) & mask;
                    if at < high {
                        break;
                    }
                }
            }
        }
        if at != 0 {
            return Err(bad("an entropy table that does not add up"));
        }
        for c in cells.iter_mut() {
            let n = next[c.symbol as usize];
            next[c.symbol as usize] += 1;
            if n == 0 {
                return Err(bad("a symbol without a share"));
            }
            let bits = log - (15 - n.leading_zeros());
            c.bits = bits as u8;
            c.base = ((n as u32) << bits).wrapping_sub(size as u32) as u16;
        }
        Ok(Self { log, cells })
    }
}

/// The shares of an entropy table as RFC 8878 writes them, the accuracy and the bytes they took.
fn counts_plain(src: &[u8], most: usize, max_log: u32) -> Res<(Vec<i16>, u32, usize)> {
    let mut at = 0usize;
    let get = |at: usize, n: usize| -> u32 {
        let mut v = 0u64;
        for i in 0..5 {
            v |= (*src.get(at / 8 + i).unwrap_or(&0) as u64) << (8 * i);
        }
        ((v >> (at % 8)) & ((1 << n) - 1)) as u32
    };
    let log = get(0, 4) + 5;
    at += 4;
    if log > max_log {
        return Err(bad("an entropy table of too much accuracy"));
    }
    let (mut left, mut out) = (1i32 << log, Vec::with_capacity(most + 1));
    while left > 0 && out.len() <= most {
        let bits = 32 - (left as u32 + 1).leading_zeros();
        let mut v = get(at, bits as usize);
        let (low, turn) = ((1u32 << (bits - 1)) - 1, (1u32 << bits) - 1 - (left as u32 + 1));
        if v & low < turn {
            v &= low;
            at += bits as usize - 1;
        } else {
            if v > low {
                v -= turn;
            }
            at += bits as usize;
        }
        let share = v as i32 - 1;
        left -= share.abs();
        out.push(share as i16);
        if share == 0 {
            loop {
                let r = get(at, 2);
                at += 2;
                out.extend(std::iter::repeat_n(0, r as usize));
                if r != 3 {
                    break;
                }
            }
        }
    }
    let used = at.div_ceil(8);
    if left != 0 || out.len() > most + 1 || used > src.len() {
        return Err(bad("a damaged entropy table"));
    }
    Ok((out, log, used))
}

/// The order in which interpolative coding visits the places of a table: (middle, first, last), widest spans first within each half.
fn visits() -> &'static [(u16, u16, u16)] {
    use std::sync::OnceLock;
    static V: OnceLock<Vec<(u16, u16, u16)>> = OnceLock::new();
    V.get_or_init(|| {
        fn go(out: &mut Vec<(u16, u16, u16)>, first: u16, last: u16) {
            if last - first < 2 {
                return;
            }
            let mid = (first + last) / 2;
            out.push((mid, first, last));
            go(out, mid, last);
            go(out, first, mid);
        }
        let mut out = Vec::with_capacity(256);
        go(&mut out, 0, 256);
        out.push((0, 0, 1));
        out
    })
}

/// The shares as ZBIC writes them: one long number, taken apart by division, the running sums halved again and again.
fn counts_bic(src: &[u8], most: usize, max_log: u32) -> Res<(Vec<i16>, u32, usize)> {
    let head = *src.first().ok_or_else(|| bad("no entropy table"))?;
    let (n, low) = ((head & 0x7F) as usize, (head >> 7) as i32);
    if n + 1 >= src.len() {
        return Err(bad("a damaged entropy table"));
    }
    let mut left = n;
    let mut fill = |mut v: u64| {
        while left > 0 && v >> 32 < 0x100 {
            v = src[left] as u64 | v << 8;
            left -= 1;
        }
        v
    };
    let v = fill(0);
    let symbols = (v % 0x34) as usize + 1;
    let v = fill(v / 0x34);
    let log = (v & 7) as u32 + 5;
    let v = fill(v >> 3);
    if symbols > most || log > max_log {
        return Err(bad("a damaged entropy table"));
    }
    let size = 1u64 << log;
    let mut sums = [0u32; 257];
    let last = if low != 0 { symbols as u64 + v % size + 2 } else { v % size + 1 };
    let mut v = fill(v / size);
    let top = (symbols + 1).next_power_of_two().max(2);
    if top > 0xFF {
        return Err(bad("a damaged entropy table"));
    }
    sums[top] = last as u32;
    // the visits of a table of 256 end with those of its first 128 places, and so on down
    let v256 = visits();
    for &(mid, first, end) in &v256[256 - top..] {
        let (a, b) = (sums[first as usize], sums[end as usize]);
        if a == b {
            sums[first as usize + 1..end as usize].fill(a);
        } else {
            let span = (b.wrapping_sub(a) as u64).wrapping_add(1);
            if b < a {
                return Err(bad("a damaged entropy table"));
            }
            sums[mid as usize] = (v % span) as u32 + a;
            v = fill(v / span);
        }
    }
    let (mut out, mut before, mut rest) = (Vec::with_capacity(symbols + 1), 0i32, size as i32);
    for &s in &sums[1..symbols + 2] {
        let c = s as i32 - before - low;
        before = s as i32;
        rest -= c.abs();
        out.push(c as i16);
    }
    if rest != 0 || left != 0 {
        return Err(bad("a damaged entropy table"));
    }
    Ok((out, log, n + 1))
}

#[derive(Clone, Default)]
struct Huffman {
    log: u32,
    cells: Vec<(u8, u8)>,
}

impl Huffman {
    fn new(weights: &mut Vec<u8>) -> Res<Self> {
        let sum: u32 = weights.iter().map(|&w| if w > 0 { 1u32 << (w - 1) } else { 0 }).sum();
        if sum == 0 {
            return Err(bad("an empty Huffman table"));
        }
        let log = 32 - sum.leading_zeros();
        let rest = (1u32 << log) - sum;
        if log > 11 || !rest.is_power_of_two() {
            return Err(bad("a damaged Huffman table"));
        }
        weights.push(rest.trailing_zeros() as u8 + 1);
        let mut cells = vec![(0u8, 0u8); 1 << log];
        let mut at = 0usize;
        for w in 1..=log as u8 {
            for (s, _) in weights.iter().enumerate().filter(|x| *x.1 == w) {
                let n = 1usize << (w - 1);
                cells.get_mut(at..at + n).ok_or_else(|| bad("a damaged Huffman table"))?.fill((s as u8, log as u8 + 1 - w));
                at += n;
            }
        }
        Ok(Self { log, cells })
    }

    fn stream(&self, src: &[u8], out: &mut Vec<u8>, n: usize) -> Res<()> {
        let mut b = Back::new(src)?;
        for _ in 0..n {
            let (s, bits) = self.cells[b.peek(self.log) as usize];
            b.left -= bits as isize;
            out.push(s);
        }
        if b.left != 0 {
            return Err(bad("a Huffman stream that does not end where it should"));
        }
        Ok(())
    }
}

const LL_BASE: [u32; 36] = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 18, 20, 22, 24, 28, 32, 40, 48, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536];
const LL_BITS: [u8; 36] = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16];
const ML_BASE: [u32; 53] = [
    3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 37, 39, 41, 43, 47, 51, 59, 67, 83, 99, 131, 259, 515, 1027, 2051, 4099, 8195, 16387,
    32771, 65539,
];
const ML_BITS: [u8; 53] =
    [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 4, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16];
const LL_USUAL: [i16; 36] = [4, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 2, 1, 1, 1, 1, 1, -1, -1, -1, -1];
const ML_USUAL: [i16; 53] =
    [1, 4, 3, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1, -1, -1];
const OF_USUAL: [i16; 29] = [1, 1, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1];

/// One frame, block by block. What has been put out stays at hand as far back as the window reaches.
struct Frame {
    bic: bool,
    window: usize,
    checksum: bool,
    huffman: Huffman,
    tables: [Option<Fse>; 3],
    reps: [usize; 3],
    literals: Vec<u8>,
}

impl Frame {
    fn table(&mut self, k: usize, mode: u8, src: &mut &[u8]) -> Res<()> {
        let (usual, usual_log, most, max_log): (&[i16], u32, usize, u32) = match k {
            0 => (&LL_USUAL, 6, 35, 9),
            1 => (&OF_USUAL, 5, 31, 8),
            _ => (&ML_USUAL, 6, 52, 9),
        };
        match mode {
            0 => self.tables[k] = Some(Fse::new(usual, usual_log)?),
            1 => {
                let (&s, rest) = src.split_first().ok_or_else(|| bad("a table cut short"))?;
                if s as usize > most {
                    return Err(bad("an unknown code"));
                }
                (self.tables[k], *src) = (Some(Fse::single(s)), rest);
            }
            2 => {
                let (c, log, used) = if self.bic { counts_bic(src, most, max_log)? } else { counts_plain(src, most, max_log)? };
                (self.tables[k], *src) = (Some(Fse::new(&c, log)?), &src[used..]);
            }
            _ => {
                if self.tables[k].is_none() {
                    return Err(bad("a table meant to be known"));
                }
            }
        }
        Ok(())
    }

    fn weights(&self, src: &[u8]) -> Res<(Vec<u8>, usize)> {
        let head = *src.first().ok_or_else(|| bad("no Huffman table"))? as usize;
        if head >= 128 {
            let n = head - 127;
            let b = src.get(1..1 + n.div_ceil(2)).ok_or_else(|| bad("a Huffman table cut short"))?;
            return Ok(((0..n).map(|i| if i % 2 == 0 { b[i / 2] >> 4 } else { b[i / 2] & 15 }).collect(), 1 + b.len()));
        }
        let b = src.get(1..1 + head).ok_or_else(|| bad("a Huffman table cut short"))?;
        let (c, log, used) = if self.bic { counts_bic(b, 255, 6)? } else { counts_plain(b, 255, 6)? };
        let t = Fse::new(&c, log)?;
        let mut r = Back::new(&b[used..])?;
        let (mut s, mut out) = ([r.take(log) as usize, r.take(log) as usize], Vec::with_capacity(64));
        // two states in turn, until the bits are used up
        let mut k = 0;
        loop {
            let c = t.cells[s[k]];
            out.push(c.symbol);
            if r.left < c.bits as isize {
                out.push(t.cells[s[1 - k]].symbol);
                break;
            }
            s[k] = c.base as usize + r.take(c.bits as u32) as usize;
            k = 1 - k;
            if out.len() > 254 {
                return Err(bad("a Huffman table without an end"));
            }
        }
        Ok((out, 1 + head))
    }

    /// Reads the literals of a block into self.literals; returns what of the block follows them.
    fn literals<'a>(&mut self, src: &'a [u8]) -> Res<&'a [u8]> {
        let short = || bad("literals cut short");
        let b = |i: usize| src.get(i).map(|&v| v as usize).ok_or_else(short);
        let (kind, form) = (b(0)? & 3, b(0)? >> 2 & 3);
        self.literals.clear();
        if kind < 2 {
            let (head, n) = match form {
                0 | 2 => (1, b(0)? >> 3),
                1 => (2, b(0)? >> 4 | b(1)? << 4),
                _ => (3, b(0)? >> 4 | b(1)? << 4 | b(2)? << 12),
            };
            if kind == 1 {
                self.literals.resize(n, b(head)? as u8);
                return Ok(&src[head + 1..]);
            }
            self.literals.extend_from_slice(src.get(head..head + n).ok_or_else(short)?);
            return Ok(&src[head + n..]);
        }
        let v = b(0)? | b(1)? << 8 | b(2)? << 16 | src.get(3).map_or(0, |&v| (v as usize) << 24) | src.get(4).map_or(0, |&v| (v as usize) << 32);
        let (head, bits) = [(3, 10), (3, 10), (4, 14), (5, 18)][form];
        let mask = (1usize << bits) - 1;
        let (n, stored) = (v >> 4 & mask, v >> (4 + bits) & mask);
        let mut body = src.get(head..head + stored).ok_or_else(short)?;
        if kind == 2 {
            let (mut w, used) = self.weights(body)?;
            self.huffman = Huffman::new(&mut w)?;
            body = &body[used..];
        } else if self.huffman.cells.is_empty() {
            return Err(bad("a Huffman table meant to be known"));
        }
        if form == 0 {
            self.huffman.stream(body, &mut self.literals, n)?;
        } else {
            if body.len() < 6 {
                return Err(short());
            }
            let l = |i: usize| u16::from_le_bytes([body[i], body[i + 1]]) as usize;
            let (a, b2, c, rest) = (l(0), l(2), l(4), &body[6..]);
            if a + b2 + c > rest.len() {
                return Err(short());
            }
            let each = n.div_ceil(4);
            let ends = [0, a, a + b2, a + b2 + c, rest.len()];
            for i in 0..4 {
                let m = if i < 3 { each } else { n.checked_sub(3 * each).ok_or_else(short)? };
                self.huffman.stream(&rest[ends[i]..ends[i + 1]], &mut self.literals, m)?;
            }
        }
        Ok(&src[head + stored..])
    }

    fn block(&mut self, src: &[u8], out: &mut Vec<u8>) -> Res<()> {
        let mut s = self.literals(src)?;
        let b0 = *s.first().ok_or_else(|| bad("a block cut short"))? as usize;
        let (n, used) = match b0 {
            0 => {
                out.extend_from_slice(&self.literals);
                return Ok(());
            }
            1..=127 => (b0, 1),
            128..=254 => ((b0 - 128) << 8 | *s.get(1).unwrap_or(&0) as usize, 2),
            _ => (*s.get(1).unwrap_or(&0) as usize + ((*s.get(2).unwrap_or(&0) as usize) << 8) + 0x7F00, 3),
        };
        let modes = *s.get(used).ok_or_else(|| bad("a block cut short"))?;
        s = &s[used + 1..];
        for (k, shift) in [(0, 6), (1, 4), (2, 2)] {
            self.table(k, modes >> shift & 3, &mut s)?;
        }
        let (lt, ot, mt) = (self.tables[0].as_ref().unwrap(), self.tables[1].as_ref().unwrap(), self.tables[2].as_ref().unwrap());
        let mut r = Back::new(s)?;
        let (mut l, mut o, mut m) = (r.take(lt.log) as usize, r.take(ot.log) as usize, r.take(mt.log) as usize);
        let mut lit = 0usize;
        for i in 0..n {
            let (lc, oc, mc) = (lt.cells[l], ot.cells[o], mt.cells[m]);
            let value = (1usize << oc.symbol) + r.take(oc.symbol as u32) as usize;
            let ml = ML_BASE[mc.symbol as usize] as usize + r.take(ML_BITS[mc.symbol as usize] as u32) as usize;
            let ll = LL_BASE[lc.symbol as usize] as usize + r.take(LL_BITS[lc.symbol as usize] as u32) as usize;
            if i + 1 < n {
                l = lc.base as usize + r.take(lc.bits as u32) as usize;
                m = mc.base as usize + r.take(mc.bits as u32) as usize;
                o = oc.base as usize + r.take(oc.bits as u32) as usize;
            }
            let back = if value > 3 {
                self.reps = [value - 3, self.reps[0], self.reps[1]];
                value - 3
            } else {
                let k = value - 1 + (ll == 0) as usize;
                match k {
                    0 => self.reps[0],
                    1 => {
                        self.reps = [self.reps[1], self.reps[0], self.reps[2]];
                        self.reps[0]
                    }
                    _ => {
                        let v = if k == 2 { self.reps[2] } else { self.reps[0].wrapping_sub(1) };
                        self.reps = [v, self.reps[0], self.reps[1]];
                        v
                    }
                }
            };
            out.extend_from_slice(self.literals.get(lit..lit + ll).ok_or_else(|| bad("more literals asked for than there are"))?);
            lit += ll;
            if back == 0 || back > out.len() {
                return Err(bad("a copy from before the beginning"));
            }
            let from = out.len() - back;
            if back >= ml {
                out.extend_from_within(from..from + ml);
            } else {
                out.reserve(ml);
                for i in 0..ml {
                    out.push(out[from + i]);
                }
            }
        }
        if r.left != 0 {
            return Err(bad("a block whose bits do not come out even"));
        }
        out.extend_from_slice(&self.literals[lit..]);
        Ok(())
    }
}

/// A frame unpacked while it is read.
pub struct Reader<R: Read> {
    from: R,
    frame: Frame,
    out: Vec<u8>,
    given: usize,
    last: bool,
    /// The size the frame names itself.
    pub size: Option<u64>,
}

impl<R: Read> Reader<R> {
    pub fn new(mut from: R) -> Res<Self> {
        let mut b = [0u8; 14];
        from.read_exact(&mut b[..5])?;
        let magic = u32::from_le_bytes(b[..4].try_into().unwrap());
        if magic != ZSTD && magic != ZBIC {
            return Err(bad("not a frame"));
        }
        let d = b[4];
        let (single, dict, fcs) = (d >> 5 & 1 == 1, [0usize, 1, 2, 4][(d & 3) as usize], [if d >> 5 & 1 == 1 { 1 } else { 0 }, 2usize, 4, 8][(d >> 6) as usize]);
        let mut window = 0;
        if !single {
            from.read_exact(&mut b[..1])?;
            let base = 1usize << (10 + (b[0] >> 3));
            window = base + base / 8 * (b[0] & 7) as usize;
        }
        from.read_exact(&mut b[..dict])?;
        if b[..dict].iter().any(|&v| v != 0) {
            return Err(bad("a frame that needs a dictionary"));
        }
        let mut f = [0u8; 8];
        from.read_exact(&mut f[..fcs])?;
        let v = u64::from_le_bytes(f) + if fcs == 2 { 256 } else { 0 };
        let size = (fcs > 0).then_some(v);
        if single {
            window = v as usize;
        }
        let frame = Frame { bic: magic == ZBIC, window, checksum: d >> 2 & 1 == 1, huffman: Default::default(), tables: [None, None, None], reps: [1, 4, 8], literals: Vec::new() };
        Ok(Self { from, frame, out: Vec::new(), given: 0, last: false, size })
    }

    fn more(&mut self) -> Res<()> {
        // keep the window, let go of what lies before it
        let keep = self.frame.window.min(self.out.len());
        if self.out.len() > 2 * self.frame.window.max(1 << 20) {
            let cut = self.out.len() - keep;
            self.out.drain(..cut);
            self.given -= cut;
        }
        let mut h = [0u8; 4];
        self.from.read_exact(&mut h[..3])?;
        let v = u32::from_le_bytes(h);
        self.last = v & 1 == 1;
        let n = (v >> 3) as usize;
        match v >> 1 & 3 {
            0 => {
                let at = self.out.len();
                self.out.resize(at + n, 0);
                self.from.read_exact(&mut self.out[at..])?;
            }
            1 => {
                self.from.read_exact(&mut h[..1])?;
                self.out.resize(self.out.len() + n, h[0]);
            }
            2 => {
                if n > 128 << 10 {
                    return Err(bad("a block larger than blocks can be"));
                }
                let mut b = vec![0u8; n];
                self.from.read_exact(&mut b)?;
                self.frame.block(&b, &mut self.out)?;
            }
            _ => return Err(bad("an unknown kind of block")),
        }
        if self.last && self.frame.checksum {
            self.from.read_exact(&mut h)?;
        }
        Ok(())
    }
}

impl<R: Read> Read for Reader<R> {
    fn read(&mut self, to: &mut [u8]) -> io::Result<usize> {
        while self.given == self.out.len() {
            if self.last {
                return Ok(0);
            }
            self.more()?;
        }
        let n = to.len().min(self.out.len() - self.given);
        to[..n].copy_from_slice(&self.out[self.given..self.given + n]);
        self.given += n;
        Ok(n)
    }
}

/// A whole frame at once.
pub fn unpack(src: &[u8], limit: usize) -> Res<Vec<u8>> {
    let mut r = Reader::new(src)?;
    // nothing is let go: the output is the window
    r.frame.window = limit;
    while !r.last {
        r.more()?;
        if r.out.len() > limit {
            return Err(bad("more than was promised"));
        }
    }
    Ok(r.out)
}
