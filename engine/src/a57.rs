//! The game's program made to run on the first Switch's processor (ARMv8.0), which lacks some of the instructions it was built with.
//!
//! Most are swapped where they stand: returns that check a signature, loads with a weaker order. An atomic operation, one instruction on the
//! new processor, is a loop of several on the old one and does not fit in its place: the place branches to a stand-in, and the stand-ins lie
//! in front of the program, which moves up by as much. The clock runs at another rate and is scaled the same way.
//! The stand-ins are those of Ounce2NX (traumzip, MIT), proven on the console; `slim` makes shorter ones where the code around allows it.

use std::cell::RefCell;
use std::collections::{HashMap, HashSet};

use sha2::{Digest, Sha256};

use crate::nso::Module;
use crate::{Fail, Res, u32_at, u64_at};

const PAGE: usize = 0x1000;
/// The first words of a module: they stay at its beginning.
const HEADER: usize = 16;
const ZR: u32 = 31;
const SP: u32 = 31;
const POOL: std::ops::RangeInclusive<u32> = 9..=17;

fn bad(m: impl Into<String>) -> Fail {
    Fail::damaged(&m.into())
}

// --- instructions ---

fn ldxr(sz: u32, acq: u32, rt: u32, rn: u32) -> u32 {
    0x085F_7C00 | sz << 30 | acq << 15 | rn << 5 | rt
}

fn stxr(sz: u32, rel: u32, ws: u32, rt: u32, rn: u32) -> u32 {
    0x0800_7C00 | sz << 30 | rel << 15 | ws << 16 | rn << 5 | rt
}

const ADD: u32 = 0x0B00_0000;
const BIC: u32 = 0x0A20_0000;
const EOR: u32 = 0x4A00_0000;
const ORR: u32 = 0x2A00_0000;
const SUBS: u32 = 0x6B00_0000;

fn alu(op: u32, wide: bool, rd: u32, rn: u32, rm: u32) -> u32 {
    op | (wide as u32) << 31 | rm << 16 | rn << 5 | rd
}

fn mov(wide: bool, rd: u32, rm: u32) -> u32 {
    alu(ORR, wide, rd, ZR, rm)
}

fn cmp(wide: bool, rn: u32, rm: u32) -> u32 {
    alu(SUBS, wide, ZR, rn, rm)
}

fn csel(wide: bool, rd: u32, rn: u32, rm: u32, cond: u32) -> u32 {
    0x1A80_0000 | (wide as u32) << 31 | rm << 16 | cond << 12 | rn << 5 | rd
}

fn extend(signed: bool, sz: u32, rd: u32, rn: u32) -> u32 {
    (if signed { 0x1300_0000 } else { 0x5300_0000 }) | (if sz == 0 { 7 } else { 15 }) << 10 | rn << 5 | rd
}

fn pair(op: u32, rt: u32, rt2: u32, off: i32) -> u32 {
    op | ((off / 8) as u32 & 0x7F) << 15 | rt2 << 10 | SP << 5 | rt
}

const STP_PRE: u32 = 0xA980_0000;
const STP: u32 = 0xA900_0000;
const LDP_POST: u32 = 0xA8C0_0000;
const LDP: u32 = 0xA940_0000;

fn movz(rd: u32, v: u32) -> u32 {
    0xD280_0000 | v << 5 | rd
}

const MRS_NZCV: u32 = 0xD53B_4200;
const MSR_NZCV: u32 = 0xD51B_4200;
const CLREX: u32 = 0xD503_3F5F;
const NOP: u32 = 0xD503_201F;
const RET: u32 = 0xD65F_03C0;
const NE: u32 = 1;

fn branch(from: usize, to: usize) -> Option<u32> {
    let d = to as i64 - from as i64;
    (d & 3 == 0 && (-(1 << 27)..1 << 27).contains(&d)).then_some(0x1400_0000 | (d >> 2) as u32 & 0x3FF_FFFF)
}

fn near(d: i64) -> u32 {
    ((d >> 2) as u32 & 0x7_FFFF) << 5
}

// --- what has to change ---

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Site {
    Return,
    Nothing,
    Load,
    Atomic,
    Clock,
    /// A call of the system: goes to the port's gate, whose address the runtime puts into a slot behind the module's data.
    System,
}

fn is_amo(i: u32) -> bool {
    i & 0x3F20_0C00 == 0x3820_0000
}

fn is_cas(i: u32) -> bool {
    i & 0x3FA0_7C00 == 0x08A0_7C00
}

/// None: the old processor knows it. Err: neither known nor to be stood in for.
fn classify(i: u32) -> Result<Option<Site>, ()> {
    let some = |s| Ok(Some(s));
    if i & 0xFFFF_FBFF == 0xD65F_0BFF || i & 0xFEDF_F800 == 0xD61F_0800 {
        return some(Site::Return);
    }
    if i & 0xFFFF_C000 == 0xDAC1_0000 || i & 0xFFFF_FBE0 == 0xDAC1_43E0 {
        return some(Site::Nothing);
    }
    if i & 0xFFE0_FC00 == 0x9AC0_3000 || i & 0xFF20_0400 == 0xF820_0400 || i & 0xFFFF_FBFF == 0xD69F_0BFF {
        return Err(());
    }
    if i & 0xFFE0_0C00 == 0xD920_0800 {
        return some(Site::Nothing);
    }
    if i & 0xFF20_0000 == 0xD920_0000 || i & 0xFFE0_F800 == 0x9AC0_1000 || i & 0x7FC0_C000 == 0x5180_0000 {
        return Err(());
    }
    if i == 0xD503_30FF {
        return some(Site::Nothing);
    }
    if is_amo(i) {
        let (o3, op, a, r, rs) = (i >> 15 & 1, i >> 12 & 7, i >> 23 & 1, i >> 22 & 1, i >> 16 & 31);
        return if o3 == 0 || op == 0 {
            some(Site::Atomic)
        } else if op == 4 && a == 1 && r == 0 && rs == 31 {
            some(Site::Load)
        } else {
            Err(())
        };
    }
    if is_cas(i) {
        return some(Site::Atomic);
    }
    if i & 0xBFA0_7C00 == 0x0820_7C00 || i & 0x3F20_0C00 == 0x1900_0000 {
        return Err(());
    }
    if matches!(i & 0xFFFF_FFE0, 0xD53B_E020 | 0xD53B_E040) && i & 31 != ZR {
        return some(Site::Clock);
    }
    if i & 0xFFE0_001F == 0xD400_0001 {
        return some(Site::System);
    }
    Ok(None)
}

fn in_place(i: u32) -> u32 {
    if i & 0xFFFF_FBFF == 0xD65F_0BFF {
        RET
    } else if i & 0xFEDF_F800 == 0xD61F_0800 {
        (if i >> 21 & 1 == 1 { 0xD63F_0000 } else { 0xD61F_0000 }) | (i >> 5 & 31) << 5
    } else if is_amo(i) {
        0x08DF_FC00 | (i >> 30) << 30 | (i >> 5 & 31) << 5 | i & 31
    } else {
        NOP
    }
}

// --- stand-ins ---

struct Asm {
    out: Vec<u32>,
    base: usize,
}

impl Asm {
    fn new(base: usize) -> Self {
        Self { out: Vec::with_capacity(24), base }
    }

    fn put(&mut self, w: u32) {
        self.out.push(w);
    }

    fn pc(&self) -> usize {
        self.base + 4 * self.out.len()
    }

    /// Back to the loop's beginning while the store has not gone through.
    fn again(&mut self, status: u32, to: usize) {
        let d = to as i64 - self.pc() as i64;
        self.put(0x3500_0000 | near(d) | status);
    }

    fn back(&mut self, to: usize) -> Res<()> {
        let w = branch(self.pc(), to).ok_or_else(|| bad("a stand-in too far from its place"))?;
        self.put(w);
        Ok(())
    }

    /// Registers put on the stack two by two; an odd last one alone, for the old processor will not load a register twice in one go.
    fn save(&mut self, r: &[u32]) -> i32 {
        let frame = r.len().div_ceil(2) as i32 * 16;
        for (p, c) in r.chunks(2).enumerate() {
            let second = c.get(1).copied().unwrap_or(ZR);
            self.put(if p == 0 { pair(STP_PRE, c[0], second, -frame) } else { pair(STP, c[0], second, p as i32 * 16) });
        }
        frame
    }

    fn restore(&mut self, r: &[u32], frame: i32) {
        for (p, c) in r.chunks(2).enumerate().rev() {
            self.put(match (p, c) {
                (0, [a]) => 0xF840_0400 | (frame as u32 & 0x1FF) << 12 | SP << 5 | a,
                (0, _) => pair(LDP_POST, c[0], c[1], frame),
                (_, [a]) => 0xF940_0000 | (p as u32 * 2) << 10 | SP << 5 | a,
                _ => pair(LDP, c[0], c[1], p as i32 * 16),
            });
        }
    }
}

fn scratch(n: usize, avoid: [u32; 3]) -> Vec<u32> {
    POOL.filter(|r| !avoid.contains(r)).take(n).collect()
}

fn amo(a: &mut Asm, i: u32, ret: usize) -> Res<()> {
    let (sz, acq, rel) = (i >> 30, i >> 23 & 1, i >> 22 & 1);
    let (rs, op, rn, rt) = (i >> 16 & 31, i >> 12 & 7, i >> 5 & 31, i & 31);
    let swap = i >> 15 & 1 == 1;
    let (compare, wide, narrow) = (!swap && op >= 4, sz == 3, sz < 2);
    let n = 3 + (rn == SP) as usize + compare as usize + if compare && narrow { 2 } else { 0 };
    let r = scratch(n, [rs, rt, rn]);
    let mut rest = r[3..].iter().copied();
    let (old, new, status) = (r[0], r[1], r[2]);
    let at = if rn == SP { rest.next().unwrap() } else { rn };
    let flags = if compare { rest.next().unwrap() } else { 0 };
    let frame = a.save(&r);
    if rn == SP {
        a.put(0x9100_0000 | (frame as u32) << 10 | SP << 5 | at);
    }
    if compare {
        a.put(MRS_NZCV | flags);
    }
    let top = a.pc();
    a.put(ldxr(sz, acq, old, at));
    let mut store = new;
    if swap {
        store = rs;
    } else if op < 4 {
        a.put(alu([ADD, BIC, EOR, ORR][op as usize], wide, new, old, rs));
    } else {
        let (signed, cond) = (op < 6, [0xC, 0xB, 0x8, 0x3][op as usize - 4]);
        if narrow {
            let (x, y) = (rest.next().unwrap(), rest.next().unwrap());
            a.put(if signed { extend(true, sz, x, old) } else { mov(false, x, old) });
            a.put(extend(signed, sz, y, rs));
            a.put(cmp(false, x, y));
        } else {
            a.put(cmp(wide, old, rs));
        }
        a.put(csel(wide, new, old, rs, cond));
    }
    a.put(stxr(sz, rel, status, store, at));
    a.again(status, top);
    if rt != ZR {
        a.put(mov(wide, rt, old));
    }
    if compare {
        a.put(MSR_NZCV | flags);
    }
    a.restore(&r, frame);
    a.back(ret)
}

fn cas(a: &mut Asm, i: u32, ret: usize) -> Res<()> {
    let (sz, acq, rel) = (i >> 30, i >> 22 & 1, i >> 15 & 1);
    let (rs, rn, rt) = (i >> 16 & 31, i >> 5 & 31, i & 31);
    let (wide, narrow) = (sz == 3, sz < 2);
    let r = scratch(3 + (rn == SP) as usize + narrow as usize, [rs, rt, rn]);
    let mut rest = r[3..].iter().copied();
    let (old, status, flags) = (r[0], r[1], r[2]);
    let at = if rn == SP { rest.next().unwrap() } else { rn };
    let want = if narrow { rest.next().unwrap() } else { rs };
    let frame = a.save(&r);
    if rn == SP {
        a.put(0x9100_0000 | (frame as u32) << 10 | SP << 5 | at);
    }
    a.put(MRS_NZCV | flags);
    if narrow {
        a.put(extend(false, sz, want, rs));
    }
    let top = a.pc();
    a.put(ldxr(sz, acq, old, at));
    a.put(cmp(wide, old, want));
    let other = a.out.len();
    a.put(0);
    a.put(stxr(sz, rel, status, rt, at));
    a.again(status, top);
    // past the clearing of the mark
    a.put(0x1400_0002);
    a.out[other] = 0x5400_0000 | near(4 * (a.out.len() - other) as i64) | NE;
    a.put(CLREX);
    if rs != ZR {
        a.put(mov(wide, rs, old));
    }
    a.put(MSR_NZCV | flags);
    a.restore(&r, frame);
    a.back(ret)
}

/// The old console's clock runs at 19.2 MHz, the new one's at 31.25: times 625, over 384.
fn clock(a: &mut Asm, i: u32, ret: usize) -> Res<()> {
    let rd = i & 31;
    let r = scratch(2, [rd; 3]);
    a.put(i);
    a.put(pair(STP_PRE, r[0], r[1], -16));
    a.put(movz(r[0], 625));
    a.put(0x9B00_7C00 | r[0] << 16 | rd << 5 | rd);
    a.put(movz(r[0], 384));
    a.put(0x9AC0_0800 | r[0] << 16 | rd << 5 | rd);
    a.put(pair(LDP_POST, r[0], r[1], 16));
    a.back(ret)
}

/// Until the runtime has written the slot, the call goes to the system as it is: the modules may start in any order.
fn system(a: &mut Asm, i: u32, ret: usize, slot: usize) -> Res<()> {
    a.put(pair(STP_PRE, 29, 30, -16));
    let d = (slot >> 12) as i64 - (a.pc() >> 12) as i64;
    a.put(0x9000_0000 | (d as u32 & 3) << 29 | (d as u32 >> 2 & 0x7_FFFF) << 5 | 17);
    a.put(0xF940_0000 | ((slot & 0xFFF) / 8 << 10) as u32 | 17 << 5 | 17);
    let empty = a.out.len();
    a.put(0);
    a.put(0x5280_0000 | (i >> 5 & 0xFFFF) << 5 | 16);
    a.put(0xD63F_0000 | 17 << 5);
    a.put(pair(LDP_POST, 29, 30, 16));
    a.back(ret)?;
    a.out[empty] = 0xB400_0000 | near(4 * (a.out.len() - empty) as i64) | 17;
    a.put(pair(LDP_POST, 29, 30, 16));
    a.put(i);
    a.back(ret)
}

fn stand_in(i: u32, site: usize, at: usize, slot: usize) -> Res<Vec<u32>> {
    let mut a = Asm::new(at);
    match classify(i) {
        Ok(Some(Site::Atomic)) if is_cas(i) => cas(&mut a, i, site + 4)?,
        Ok(Some(Site::Atomic)) => amo(&mut a, i, site + 4)?,
        Ok(Some(Site::Clock)) => clock(&mut a, i, site + 4)?,
        Ok(Some(Site::System)) => system(&mut a, i, site + 4, slot)?,
        _ => return Err(bad("no stand-in for an instruction")),
    }
    Ok(a.out)
}

// --- the module moved up ---

/// What of a module names places in it: dynamic section, relocations, symbols.
struct Places {
    mod0: usize,
    /// (entry, tag, value)
    dynamic: Vec<(usize, u64, u64)>,
    /// (entry, place, kind, addend)
    rela: Vec<(usize, u64, u32, u64)>,
    /// entries of the packed list that are addresses
    relr: Vec<usize>,
    relr_places: Vec<u64>,
    /// (entry, info, section, value)
    symbols: Vec<(usize, u8, u16, u64)>,
}

const RELATIVE: u32 = 1027;
const JUMP_SLOT: u32 = 1026;

fn names_a_place(tag: u64) -> Option<bool> {
    match tag {
        3 | 4 | 5 | 6 | 7 | 0xC | 0xD | 0x17 | 0x19 | 0x1A | 0x20 | 0x24 | 0x6FFF_FEF5 => Some(true),
        0 | 1 | 2 | 8 | 9 | 0xA | 0xB | 0xE | 0x14 | 0x15 | 0x18 | 0x1B | 0x1C | 0x1E | 0x23 | 0x25 | 0x6FFF_FFF9..=0x6FFF_FFFB => Some(false),
        _ => None,
    }
}

impl Places {
    fn read(b: &[u8], symbols: usize) -> Res<Self> {
        let short = || bad("the program's tables are cut short");
        let mod0 = u32_at(b, 4) as usize;
        if b.get(mod0..mod0 + 4) != Some(b"MOD0") {
            return Err(bad("the program has no module header"));
        }
        let at = (mod0 as i64 + u32_at(b, mod0 + 4) as i32 as i64) as usize;
        let mut dynamic = Vec::new();
        loop {
            let o = at + 16 * dynamic.len();
            if o + 16 > b.len() {
                return Err(short());
            }
            let (t, v) = (u64_at(b, o), u64_at(b, o + 8));
            if names_a_place(t).is_none() {
                return Err(bad("an unknown entry in the program's tables"));
            }
            dynamic.push((o, t, v));
            if t == 0 {
                break;
            }
        }
        let tag = |t: u64| dynamic.iter().find(|d| d.1 == t).map(|d| d.2 as usize);
        let mut rela = Vec::new();
        for (t, s) in [(7, 8), (0x17, 2)] {
            let (Some(from), Some(size)) = (tag(t), tag(s)) else { continue };
            if from + size > b.len() || size % 24 != 0 {
                return Err(short());
            }
            for o in (from..from + size).step_by(24) {
                let kind = u32_at(b, o + 8);
                if !matches!(kind, 257 | 1025..=1027) {
                    return Err(bad("an unknown relocation in the program"));
                }
                rela.push((o, u64_at(b, o), kind, u64_at(b, o + 16)));
            }
        }
        let (mut relr, mut relr_places, mut next) = (Vec::new(), Vec::new(), 0);
        if let (Some(from), Some(size)) = (tag(0x24), tag(0x23)) {
            if from + size > b.len() {
                return Err(short());
            }
            for o in (from..from + size).step_by(8) {
                let e = u64_at(b, o);
                if e & 1 == 0 {
                    relr.push(o);
                    relr_places.push(e);
                    next = e + 8;
                } else {
                    relr_places.extend((0..63).filter(|i| e >> (i + 1) & 1 == 1).map(|i| next + 8 * i));
                    next += 63 * 8;
                }
            }
        }
        let from = tag(6).ok_or_else(short)?;
        if from + 24 * symbols > b.len() {
            return Err(short());
        }
        let symbols = (0..symbols).map(|k| from + 24 * k).map(|o| (o, b[o + 4], u16::from_le_bytes([b[o + 6], b[o + 7]]), u64_at(b, o + 8))).collect();
        Ok(Self { mod0, dynamic, rela, relr, relr_places, symbols })
    }

    /// Every place moved up by `by`; what points into the first words of the module goes on meaning them.
    fn shift(&self, old: &[u8], by: usize) -> Vec<u8> {
        let mut b = vec![0u8; by];
        b.extend_from_slice(old);
        let up = by as u64;
        let moved = |v: u64| if v < HEADER as u64 { v } else { v + up };
        let mut put = |at: usize, v: u64| b[by + at..by + at + 8].copy_from_slice(&v.to_le_bytes());
        for &(o, t, v) in &self.dynamic {
            if names_a_place(t) == Some(true) {
                put(o + 8, v + up);
            }
        }
        for &(o, place, kind, add) in &self.rela {
            put(o, place + up);
            if kind == RELATIVE {
                put(o + 16, moved(add));
            }
        }
        for &o in &self.relr {
            put(o, u64_at(old, o) + up);
        }
        for &p in &self.relr_places {
            put(p as usize, moved(u64_at(old, p as usize)));
        }
        for &(_, place, kind, _) in &self.rela {
            let v = u64_at(old, place as usize);
            if kind == JUMP_SLOT && v != 0 {
                put(place as usize, moved(v));
            }
        }
        for &(o, info, section, v) in &self.symbols {
            if section != 0 && section != 0xFFF1 && info & 15 != 6 && v >= HEADER as u64 {
                put(o + 8, v + up);
            }
        }
        let w2 = u32_at(old, 8);
        b[..4].copy_from_slice(&old[..4]);
        b[4..8].copy_from_slice(&((self.mod0 + by) as u32).to_le_bytes());
        b[8..12].copy_from_slice(&(if w2 != 0 { w2 + by as u32 } else { 0 }).to_le_bytes());
        b
    }
}

/// A module that the old processor can run.
pub struct Fixed {
    pub image: Vec<u8>,
    pub segments: [(u32, u32); 3],
    pub bss: u32,
    pub build: [u8; 32],
    pub old_build: [u8; 32],
    pub header: [u8; 0x100],
    pub name: Vec<u8>,
    /// Where the runtime writes its gate's address, in a module that calls the system.
    slot: Option<usize>,
    /// How far up the original text lies now.
    pub delta: usize,
    /// (place in the original text, the instruction, its stand-in, words of it)
    atomics: Vec<(u32, u32, u32, u8)>,
    changed: HashSet<u32>,
}

fn word(b: &[u8], at: usize) -> u32 {
    u32_at(b, at)
}

fn set(b: &mut [u8], at: usize, w: u32) {
    b[at..at + 4].copy_from_slice(&w.to_le_bytes());
}

/// One instruction of this build that neither processor's rule covers: a sum of sixteen bytes, written another way.
const BY_HAND: (u32, u32, u32) = (0x1D1_456C, 0x6E81_9402, 0x6E30_3802);

pub fn fix(m: &Module) -> Res<Fixed> {
    let old = &m.image;
    let [(_, text), (ro, ro_size), (data, data_size)] = m.segments;
    let (text, ro) = (text as usize & !3, ro as usize);
    let by_hand = m.build[..16] == crate::dump::BUILD;
    let mut sites = Vec::new();
    for (k, c) in old[..text].chunks_exact(4).enumerate() {
        let w = u32::from_le_bytes(c.try_into().unwrap());
        if by_hand && 4 * k as u32 == BY_HAND.0 {
            continue;
        }
        match classify(w) {
            Ok(None) => {}
            Ok(Some(s)) => sites.push((4 * k, w, s)),
            Err(()) => return Err(bad(format!("an instruction without a stand-in: {w:08x} at {:#x}", 4 * k))),
        }
    }
    // a stand-in's length does not hang on where it lies: how much room they need is known beforehand
    let mut need = 0;
    for &(_, w, s) in &sites {
        if matches!(s, Site::Atomic | Site::Clock | Site::System) {
            need += 4 * stand_in(w, 0x800_0000, 0x400_0000, 0x800_0000)?.len();
        }
    }
    let fits = need <= ro - text;
    let delta = if fits { 0 } else { (HEADER + need).div_ceil(PAGE) * PAGE };
    let symbols = u32_at(&m.header, 0x9C) as usize / 24;
    // the slot lies behind everything the module calls its own, so nothing that clears its memory wipes it
    let calls = sites.iter().any(|s| s.2 == Site::System);
    let end = (data + data_size) as usize;
    let slot = (end + m.bss as usize).next_multiple_of(16);
    let bss = if calls { (slot + 16 - end) as u32 } else { m.bss };
    let mut new = if delta > 0 {
        let mut b = Places::read(old, symbols)?.shift(old, delta);
        let w = word(old, 0);
        if w >> 26 == 5 {
            // the module begins with a branch: to the same place as before
            let to = ((w << 6) as i32 >> 4) as i64 + delta as i64;
            set(&mut b, 0, branch(0, to as usize).ok_or_else(|| bad("the program's first branch does not reach"))?);
        }
        b
    } else {
        old.clone()
    };
    let (mut at, limit) = if delta > 0 { (HEADER, delta) } else { (text, ro) };
    let mut atomics = Vec::new();
    for &(off, w, s) in &sites {
        let here = delta + off;
        if matches!(s, Site::Atomic | Site::Clock | Site::System) {
            let code = stand_in(w, here, at, slot + delta)?;
            if at + 4 * code.len() > limit {
                return Err(bad("no room for a stand-in"));
            }
            for (k, &c) in code.iter().enumerate() {
                set(&mut new, at + 4 * k, c);
            }
            set(&mut new, here, branch(here, at).ok_or_else(|| bad("a stand-in too far from its place"))?);
            if s == Site::Atomic {
                atomics.push((off as u32, w, at as u32, code.len() as u8));
            }
            at += 4 * code.len();
        } else {
            set(&mut new, here, in_place(w));
        }
    }
    let mut changed: HashSet<u32> = sites.iter().map(|s| s.0 as u32).collect();
    if by_hand {
        let o = BY_HAND.0 as usize;
        if word(old, o) != BY_HAND.1 {
            return Err(bad("the program is not the build it says it is"));
        }
        set(&mut new, delta + o, BY_HAND.2);
        // for the shorter stand-ins' look-out this word counts as changed by somebody else
        changed.remove(&BY_HAND.0);
    }
    let mut build = [0u8; 32];
    build[..16].copy_from_slice(&Sha256::digest(&new)[..16]);
    let d = delta as u32;
    let segments = [(0, if delta > 0 { d + m.segments[0].1 } else { at as u32 }), (ro as u32 + d, ro_size), (data + d, data_size)];
    Ok(Fixed { image: new, segments, bss, slot: calls.then_some(slot + delta), build, old_build: m.build, header: m.header, name: m.name.clone(), delta, atomics, changed })
}

/// A change to the program for the port: a word of its code, or one of its texts, which keeps its length.
pub enum Patch {
    Word { at: u32, old: u32, new: u32 },
    Text { old: String, new: String },
}

/// The list as it is kept: `0x1825ad8 5280f008 5280a008` or `"old" "new"`, one to a line.
pub fn patches(list: &str) -> Res<Vec<Patch>> {
    let mut out = Vec::new();
    for l in list.lines().map(str::trim).filter(|l| !l.is_empty() && !l.starts_with('#')) {
        let wrong = || bad(format!("a line of the patch list is not understood: {l}"));
        if l.starts_with('"') {
            let p: Vec<&str> = l.split('"').collect();
            if p.len() != 5 || p[1].len() != p[3].len() {
                return Err(wrong());
            }
            out.push(Patch::Text { old: p[1].into(), new: p[3].into() });
        } else {
            let v = l.split_whitespace().take(3).map(|x| u32::from_str_radix(x.trim_start_matches("0x"), 16)).collect::<Result<Vec<_>, _>>().map_err(|_| wrong())?;
            let [at, old, new] = v[..] else { return Err(wrong()) };
            out.push(Patch::Word { at, old, new });
        }
    }
    Ok(out)
}

impl Fixed {
    pub fn patch(&mut self, list: &[Patch]) -> Res<()> {
        let (ro, size) = (self.segments[1].0 as usize, self.segments[1].1 as usize);
        for p in list {
            match p {
                Patch::Word { at, old, new } => {
                    let o = *at as usize + self.delta;
                    if o + 4 > self.image.len() || word(&self.image, o) != *old {
                        return Err(bad(format!("the word to change at {at:#x} is not the one expected")));
                    }
                    set(&mut self.image, o, *new);
                }
                Patch::Text { old, new } => {
                    let key = [b"\0", old.as_bytes(), b"\0"].concat();
                    let find = |from: usize| memchr::memmem::find(&self.image[ro + from..ro + size], &key).map(|x| x + from);
                    let at = find(0).filter(|&a| find(a + 1).is_none()).ok_or_else(|| bad(format!("a text to change is not there once: {old}")))?;
                    self.image[ro + at + 1..ro + at + 1 + new.len()].copy_from_slice(new.as_bytes());
                }
            }
        }
        Ok(())
    }

    /// Whether every line `patch = main+0x… <old> <new>` of the settings finds its old word in this program. One that does not would be
    /// passed over on the console without a word, and something would be missing that nobody could name.
    pub fn fits(&self, settings: &str) -> Res<usize> {
        let number = |s: &str| u32::from_str_radix(s.trim_start_matches("0x"), 16).ok();
        let mut n = 0;
        for l in settings.lines() {
            let Some(r) = l.trim_start().strip_prefix("patch").and_then(|r| r.trim_start().strip_prefix('=')).and_then(|r| r.trim_start().strip_prefix("main+")) else { continue };
            let mut w = r.split_whitespace();
            let (Some(at), Some(old)) = (w.next().and_then(number), w.next().and_then(number)) else { return Err(bad(format!("not understood: {l}"))) };
            let at = at as usize;
            if at + 4 > self.image.len() || word(&self.image, at) != old {
                return Err(Fail::new(crate::Kind::Incomplete("port/game.ini".into()), format!("it does not belong to this program: {l}")));
            }
            n += 1;
        }
        Ok(n)
    }

    /// Shorter stand-ins: without saving registers and flags whose values nobody reads any more. `also` are words of the original text
    /// that the settings change while the game runs. Returns how many got shorter.
    pub fn slim(&mut self, original: &Module, also: &[u32]) -> Res<usize> {
        let text = original.segments[0].1 as usize & !3;
        let words: Vec<u32> = original.image[..text].chunks_exact(4).map(|c| u32::from_le_bytes(c.try_into().unwrap())).collect();
        let mut wall: HashSet<u32> = also.iter().map(|a| a & !3).collect();
        for (k, &w) in words.iter().enumerate() {
            if word(&self.image, self.delta + 4 * k) != w && !self.changed.contains(&(4 * k as u32)) {
                wall.insert(4 * k as u32);
            }
        }
        let code = Code { words, wall, entry: RefCell::default() };
        let starts = code.starts();
        let mut n = 0;
        for &(off, w, at, size) in &self.atomics {
            let (off, at, size) = (off as usize, at as usize, size as usize);
            let here = self.delta + off;
            let same = stand_in(w, here, at, 0)?.iter().enumerate().all(|(k, &c)| word(&self.image, at + 4 * k) == c);
            if !same || Some(word(&self.image, here)) != branch(here, at) {
                continue;
            }
            let i = info(w).ok_or_else(|| bad("an atomic operation that is not understood"))?;
            let may = 0x3_FE00 & !i.reads & !i.writes;
            let start = starts[starts.partition_point(|&s| s <= off as u32).saturating_sub(1)];
            if code.reads_at_entry(start as i64) & 0xFE00 != 0 {
                continue;
            }
            let (live, flags) = code.live(off as i64 + 4, may, true, WAY, true, true);
            let free: Vec<u32> = (9..18).filter(|r| may & !live & 1 << r != 0).collect();
            let Some(s) = shorter(w, at, here + 4, &free, !flags) else { continue };
            // where in the old one's room it touches the fewest lines and fetches
            let k = (0..=size - s.len()).min_by_key(|k| { let (a, b) = (at + 4 * k, at + 4 * (k + s.len()) - 1); ((b >> 6) - (a >> 6), (b >> 4) - (a >> 4), *k) }).unwrap();
            let s = shorter(w, at + 4 * k, here + 4, &free, !flags).ok_or_else(|| bad("a shorter stand-in does not reach"))?;
            self.image[at..at + 4 * size].fill(0);
            for (j, &c) in s.iter().enumerate() {
                set(&mut self.image, at + 4 * (k + j), c);
            }
            set(&mut self.image, here, branch(here, at + 4 * k).ok_or_else(|| bad("a stand-in too far from its place"))?);
            n += 1;
        }
        Ok(n)
    }

    /// The module as a file.
    pub fn file(&self) -> Vec<u8> {
        let mut h = self.header;
        let mut body = self.name.clone();
        let mut put = |at: usize, v: u32| h[at..at + 4].copy_from_slice(&v.to_le_bytes());
        put(0xC, 0x3F);
        put(0x1C, 0x100);
        put(0x2C, self.name.len() as u32);
        put(0x3C, self.bss);
        let mut sums = Vec::new();
        for (k, &(mem, size)) in self.segments.iter().enumerate() {
            let raw = &self.image[mem as usize..(mem + size) as usize];
            let c = lz4_flex::block::compress(raw);
            put(0x10 + 0x10 * k, 0x100 + body.len() as u32);
            put(0x14 + 0x10 * k, mem);
            put(0x18 + 0x10 * k, size);
            put(0x60 + 4 * k, c.len() as u32);
            sums.push(Sha256::digest(raw));
            body.extend(c);
        }
        h[0x40..0x60].copy_from_slice(&self.build);
        for (k, s) in sums.iter().enumerate() {
            h[0xA0 + 0x20 * k..0xC0 + 0x20 * k].copy_from_slice(s);
        }
        [&h[..], &body].concat()
    }

    /// What the runtime has to know about the module, beside it.
    pub fn note(&self, name: &str) -> String {
        let hex = |b: &[u8]| b.iter().map(|v| format!("{v:02x}")).collect::<String>();
        format!(
            "module = {name}\nnso_name = {}\nbuild_id = {}\noriginal_build_id = {}\ndelta = {:#x}\nticks = scaled\nsvc = {}\n",
            String::from_utf8_lossy(&self.name).trim_end_matches('\0'),
            hex(&self.build[..16]),
            hex(&self.old_build[..16]),
            self.delta,
            self.slot.map_or("keep".into(), |s| format!("gate\ngate_slot = {s:#x}"))
        )
    }
}

// --- which registers are still read ---

#[derive(Clone, Copy, PartialEq, Debug)]
enum Go {
    On,
    To(i64),
    Either(i64),
    Call(i64),
    CallReg,
    Jump,
    Return,
    Stop,
}

/// What an instruction reads and writes (a bit a register), what it does with the flags and where it goes.
#[derive(Clone, Copy, Debug)]
struct Does {
    reads: u32,
    writes: u32,
    reads_flags: bool,
    writes_flags: bool,
    go: Go,
}

fn signed(v: u32, bits: u32) -> i64 {
    ((v << (32 - bits)) as i32 >> (32 - bits)) as i64
}

fn info(w: u32) -> Option<Does> {
    let op0 = w >> 25 & 15;
    let (rd, rn, rm, ra) = (w & 31, w >> 5 & 31, w >> 16 & 31, w >> 10 & 31);
    let b = |r: u32| 1u32 << r;
    let (mut u, mut d, mut rf, mut wf, mut go) = (0u32, 0u32, false, false, Go::On);
    match op0 {
        8 | 9 => match w >> 23 & 7 {
            0 | 1 => d = b(rd),
            2 => (u, d, wf) = (b(rn), b(rd), w >> 29 & 1 == 1),
            4 => (u, d, wf) = (b(rn), b(rd), w >> 29 & 3 == 3),
            5 => {
                let c = w >> 29 & 3;
                if c == 1 {
                    return None;
                }
                (u, d) = (if c == 3 { b(rd) } else { 0 }, b(rd));
            }
            6 => {
                let c = w >> 29 & 3;
                if c == 3 {
                    return None;
                }
                (u, d) = (if c == 1 { b(rn) | b(rd) } else { b(rn) }, b(rd));
            }
            7 => (u, d) = (b(rn) | b(rm), b(rd)),
            _ => return None,
        },
        10 | 11 => {
            if w >> 26 == 5 {
                go = Go::To(signed(w & 0x3FF_FFFF, 26) * 4);
            } else if w >> 26 == 0x25 {
                (go, d) = (Go::Call(signed(w & 0x3FF_FFFF, 26) * 4), b(30));
            } else if w & 0x7E00_0000 == 0x3400_0000 {
                (u, go) = (b(rd), Go::Either(signed(w >> 5 & 0x7_FFFF, 19) * 4));
            } else if w & 0x7E00_0000 == 0x3600_0000 {
                (u, go) = (b(rd), Go::Either(signed(w >> 5 & 0x3FFF, 14) * 4));
            } else if w & 0xFF00_0010 == 0x5400_0000 {
                (rf, go) = (true, Go::Either(signed(w >> 5 & 0x7_FFFF, 19) * 4));
            } else if w & 0xFE00_0000 == 0xD600_0000 {
                let c = w >> 21 & 15;
                go = match c {
                    0 | 8 => Go::Jump,
                    1 | 9 => Go::CallReg,
                    2 => Go::Return,
                    _ => return None,
                };
                u = b(rn) | if c >= 8 { b(w & 31) } else { 0 };
            } else if w & 0xFFFF_F01F == 0xD503_201F {
                if matches!(w >> 5 & 0x7F, 8 | 10 | 12 | 14) {
                    (u, d) = (b(16) | b(17), b(17));
                }
            } else if w & 0xFFFF_F01F == 0xD503_301F || w & 0xFFFF_F000 == 0xD503_3000 {
            } else if w & 0xFFF8_0000 == 0xD508_0000 {
                u = b(rd);
            } else if w & 0xFFF0_0000 == 0xD510_0000 {
                (u, wf) = (b(rd), w & 0xFFFF_FFE0 == 0xD51B_4200);
            } else if w & 0xFFF0_0000 == 0xD530_0000 {
                (d, rf) = (b(rd), w & 0xFFFF_FFE0 == 0xD53B_4200);
            } else if w & 0xFFE0_001F == 0xD420_0000 {
                go = Go::Stop;
            } else {
                return None;
            }
        }
        4 | 6 | 12 | 14 => {
            let (v, k) = (w >> 26 & 1 == 1, w >> 28 & 3);
            let (rt, rt2, rs) = (rd, ra, rm);
            match k {
                0 if !v => {
                    if w >> 24 & 1 == 1 {
                        return None;
                    }
                    let (sz, o2, ld, o1) = (w >> 30, w >> 23 & 1 == 1, w >> 22 & 1 == 1, w >> 21 & 1 == 1);
                    (u, d) = if !o2 && !o1 {
                        if ld { (b(rn), b(rt)) } else { (b(rn) | b(rt), b(rs)) }
                    } else if !o2 && sz >= 2 {
                        if ld { (b(rn), b(rt) | b(rt2)) } else { (b(rn) | b(rt) | b(rt2), b(rs)) }
                    } else if !o2 {
                        let two = |r: u32| b(r) | if r < 31 { b(r + 1) } else { 0 };
                        (two(rs) | two(rt) | b(rn), two(rs))
                    } else if !o1 {
                        if ld { (b(rn), b(rt)) } else { (b(rn) | b(rt), 0) }
                    } else {
                        (b(rs) | b(rt) | b(rn), b(rs))
                    };
                }
                0 => {
                    if w & 0xBE00_0000 != 0x0C00_0000 {
                        return None;
                    }
                    u = b(rn);
                    if w >> 23 & 1 == 1 {
                        (u, d) = (b(rn) | b(rm), b(rn));
                    }
                }
                1 => {
                    if w >> 24 & 1 == 1 {
                        return None;
                    }
                    if !v && w >> 30 != 3 {
                        d = b(rt);
                    }
                }
                2 => {
                    let (mode, ld, c) = (w >> 23 & 3, w >> 22 & 1 == 1, w >> 30);
                    u = b(rn);
                    if !v {
                        if c == 3 || c == 1 && !ld {
                            return None;
                        }
                        if ld { d = b(rt) | b(rt2) } else { u |= b(rt) | b(rt2) }
                    }
                    if mode & 1 == 1 {
                        d |= b(rn);
                    }
                }
                _ => {
                    let (sz, c) = (w >> 30, w >> 22 & 3);
                    let mut plain = true;
                    u = b(rn);
                    if w >> 24 & 1 == 0 {
                        let m = w >> 10 & 3;
                        if w >> 21 & 1 == 1 {
                            if m == 2 {
                                u |= b(rm);
                            } else if m == 0 && !v {
                                let (o3, op) = (w >> 15 & 1, w >> 12 & 7);
                                if o3 == 0 || op == 0 {
                                    (u, d, plain) = (b(rn) | b(rs), b(rt), false);
                                } else if op == 4 && rs == 31 {
                                    (u, d, plain) = (b(rn), b(rt), false);
                                } else {
                                    return None;
                                }
                            } else if !v && sz == 3 {
                                (u, d, plain) = (b(rn), b(rt) | if m == 3 { b(rn) } else { 0 }, false);
                            } else {
                                return None;
                            }
                        } else if m & 1 == 1 {
                            d = b(rn);
                        }
                    }
                    if plain && !v {
                        match c {
                            0 => u |= b(rt),
                            1 => d |= b(rt),
                            2 => {
                                if sz != 3 {
                                    d |= b(rt);
                                }
                            }
                            _ if sz <= 1 => d |= b(rt),
                            _ => return None,
                        }
                    }
                }
            }
        }
        5 | 13 => {
            if w >> 28 & 1 == 0 {
                (u, d) = (b(rn) | b(rm), b(rd));
                wf = if w >> 24 & 1 == 1 { w >> 29 & 1 == 1 } else { w >> 29 & 3 == 3 };
            } else {
                let k = w >> 21 & 15;
                if k & 8 != 0 {
                    (u, d) = (b(rn) | b(rm) | b(ra), b(rd));
                } else if k == 0 {
                    if w >> 10 & 63 != 0 {
                        return None;
                    }
                    (u, d, rf, wf) = (b(rn) | b(rm), b(rd), true, w >> 29 & 1 == 1);
                } else if k == 2 {
                    (u, rf, wf) = (b(rn) | if w >> 11 & 1 == 1 { 0 } else { b(rm) }, true, true);
                } else if k == 4 {
                    (u, d, rf) = (b(rn) | b(rm), b(rd), true);
                } else if k == 6 && w >> 30 & 1 == 0 {
                    if !matches!(w >> 10 & 63, 2 | 3 | 8..=12 | 16..=23) {
                        return None;
                    }
                    (u, d) = (b(rn) | b(rm), b(rd));
                } else if k == 6 {
                    if rm > 1 {
                        return None;
                    }
                    (u, d) = (b(rn) | if rm != 0 { b(rd) } else { 0 }, b(rd));
                } else {
                    return None;
                }
            }
        }
        7 | 15 => {
            if w & 0x5F00_0000 == 0x1E00_0000 {
                if w >> 21 & 1 == 0 {
                    if matches!(w >> 16 & 7, 2 | 3) { u = b(rn) } else { d = b(rd) }
                } else if w >> 10 & 63 == 0 {
                    let op = w >> 16 & 7;
                    if matches!(op, 2 | 3 | 7) { u = b(rn) } else { d = b(rd) }
                    if op == 6 && w >> 19 & 3 == 3 {
                        return None;
                    }
                } else if w >> 10 & 15 == 8 {
                    wf = true;
                } else if w >> 10 & 3 == 1 {
                    (rf, wf) = (true, true);
                } else if w >> 10 & 3 == 3 {
                    rf = true;
                }
            } else if w & 0x9FE0_8400 == 0x0E00_0400 && w >> 29 & 1 == 0 {
                match w >> 11 & 15 {
                    1 | 3 => u = b(rn),
                    5 | 7 => d = b(rd),
                    0 => {}
                    _ => return None,
                }
            }
        }
        0 if w >> 16 == 0 => go = Go::Stop,
        _ => return None,
    }
    let all = !(1 << 31);
    Some(Does { reads: u & all, writes: d & all, reads_flags: rf, writes_flags: wf, go })
}

/// Instructions along one way, looks for one place, a callee's first instructions.
const WAY: usize = 160;
const LOOKS: usize = 4000;
const CALLEE: usize = 24;

struct Code {
    words: Vec<u32>,
    /// Words that something else changes: behind them everything counts as read.
    wall: HashSet<u32>,
    entry: RefCell<HashMap<i64, u32>>,
}

impl Code {
    fn at(&self, pc: i64) -> Option<Does> {
        if pc < 0 || pc / 4 >= self.words.len() as i64 || self.wall.contains(&(pc as u32)) {
            return None;
        }
        info(self.words[pc as usize / 4])
    }

    /// Where functions begin: at their signing of the return address, and wherever a call goes.
    fn starts(&self) -> Vec<u32> {
        let end = 4 * self.words.len() as i64;
        let mut s: Vec<u32> = Vec::new();
        for (k, &w) in self.words.iter().enumerate() {
            if w == 0xD503_237F || w == 0xD503_233F {
                s.push(4 * k as u32);
            }
            if w >> 26 == 0x25 {
                let to = 4 * k as i64 + signed(w & 0x3FF_FFFF, 26) * 4;
                if (0..end).contains(&to) {
                    s.push(to as u32);
                }
            }
        }
        s.sort_unstable();
        s.dedup();
        s
    }

    /// Whether a jump through a register goes to a function: its address came out of memory as it is. A switch adds an offset.
    fn tail_call(&self, pc: i64) -> bool {
        let x = self.words[pc as usize / 4] >> 5 & 31;
        for k in 1..13 {
            let Some(q) = self.at(pc - 4 * k) else { return false };
            if matches!(q.go, Go::Return | Go::Jump | Go::Stop | Go::To(_)) {
                return false;
            }
            if x < 31 && q.writes >> x & 1 == 1 {
                let w = self.words[(pc - 4 * k) as usize / 4];
                return w & 0xFFC0_0000 == 0xF940_0000 || matches!(w & 0xFFE0_0C00, 0xF840_0400 | 0xF840_0C00 | 0xF840_0000 | 0xF860_0800);
            }
        }
        false
    }

    fn reads_at_entry(&self, pc: i64) -> u32 {
        if let Some(&r) = self.entry.borrow().get(&pc) {
            return r;
        }
        let r = self.live(pc, 0x3_FE00, false, CALLEE, false, false).0;
        self.entry.borrow_mut().insert(pc, r);
        r
    }

    /// Which of the registers, and whether the flags, may be read from pc on before they are written.
    fn live(&self, pc: i64, regs: u32, flags: bool, limit: usize, past: bool, calls: bool) -> (u32, bool) {
        let (mut out, mut fl, mut seen, mut n_all) = (0u32, false, HashSet::new(), 0usize);
        let mut todo = vec![(pc, regs, flags, 0usize)];
        while let Some((mut pc, mut r, mut fg, mut n)) = todo.pop() {
            while r & !out != 0 || fg && !fl {
                n_all += 1;
                if n > limit || n_all > LOOKS {
                    if past {
                        out |= r;
                        fl |= fg;
                    }
                    break;
                }
                if !seen.insert((pc, r, fg)) {
                    break;
                }
                let Some(q) = self.at(pc) else {
                    if past || pc >= 0 && self.wall.contains(&(pc as u32)) {
                        out |= r;
                        fl |= fg;
                    }
                    break;
                };
                out |= r & q.reads;
                if fg && q.reads_flags {
                    (fl, fg) = (true, false);
                }
                if q.reads | q.writes != 0 {
                    r &= !q.writes & !out;
                }
                if q.writes_flags {
                    fg = false;
                }
                match q.go {
                    Go::Return | Go::Stop | Go::CallReg => break,
                    Go::Jump => {
                        if past && !self.tail_call(pc) {
                            out |= r;
                            fl |= fg;
                        }
                        break;
                    }
                    Go::On => pc += 4,
                    Go::To(d) => pc += d,
                    Go::Either(d) => {
                        todo.push((pc + d, r, fg, n + 1));
                        pc += 4;
                    }
                    Go::Call(d) => {
                        if calls {
                            out |= r & self.reads_at_entry(pc + d);
                            break;
                        }
                        fg = false;
                        pc += 4;
                    }
                }
                n += 1;
            }
        }
        (out, fl)
    }
}

/// A stand-in that uses the free registers without saving them; None when there are too few or it is one of the rarer kinds.
fn shorter(i: u32, at: usize, ret: usize, free: &[u32], flags_free: bool) -> Option<Vec<u32>> {
    let mut a = Asm::new(at);
    let (sz, rs, rn, rt) = (i >> 30, i >> 16 & 31, i >> 5 & 31, i & 31);
    let mut f = free.iter().copied().filter(|r| ![rs, rn, rt].contains(r));
    let wide = sz == 3;
    if is_amo(i) {
        let (acq, rel, swap, op) = (i >> 23 & 1, i >> 22 & 1, i >> 15 & 1 == 1, i >> 12 & 7);
        if swap && op != 0 || !swap && op >= 4 {
            return None;
        }
        let direct = rt != 31 && rt != rs && rt != rn;
        let old = if direct { rt } else { f.next()? };
        let new = if swap { rs } else { f.next()? };
        let status = f.next()?;
        let top = a.pc();
        a.put(ldxr(sz, acq, old, rn));
        if !swap {
            a.put(alu([ADD, BIC, EOR, ORR][op as usize], wide, new, old, rs));
        }
        a.put(stxr(sz, rel, status, new, rn));
        a.again(status, top);
        if rt != 31 && !direct {
            a.put(mov(wide, rt, old));
        }
        a.back(ret).ok()?;
        return Some(a.out);
    }
    if !is_cas(i) || sz < 2 || !flags_free {
        return None;
    }
    let (acq, rel) = (i >> 22 & 1, i >> 15 & 1);
    let (old, status) = (f.next()?, f.next()?);
    let top = a.pc();
    a.put(ldxr(sz, acq, old, rn));
    a.put(cmp(wide, old, rs));
    let other = a.out.len();
    a.put(0);
    a.put(stxr(sz, rel, status, rt, rn));
    a.again(status, top);
    if rs != 31 {
        a.put(mov(wide, rs, old));
    }
    a.back(ret).ok()?;
    a.out[other] = 0x5400_0000 | near(4 * (a.out.len() - other) as i64) | NE;
    a.put(CLREX);
    if rs != 31 {
        a.put(mov(wide, rs, old));
    }
    a.back(ret).ok()?;
    Some(a.out)
}
