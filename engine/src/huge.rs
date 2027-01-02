//! Shorter lists of triangles for the few things of the game that no first Switch can draw in time: a chain of half a million triangles, a block of
//! ice of more. Where triangles are smaller than a dot of the screen, fewer of them give the same picture, and what lies beside the screen need not
//! go out at all. So each of these things is cut into parts, and each part gets a few shorter lists. Which ones, and up to which scale nobody can
//! tell each from the whole, the port says (`lod.lists`): every list of every way was drawn beside the whole part and compared. The points stay the
//! game's own. The runtime reads the file (runtime/src/runtime/nvn_lod.c).
//!
//! Some of them have bones though nobody is in them: the rails under the train are one thing of two and a half kilometres on a single bone, and the
//! handles of each carriage swing on sixty. Theirs are the same lists; what does not go with the bone that carries the rest stays as the game has it.

use std::collections::{BTreeSet, HashMap};
use std::sync::Mutex;
use std::sync::atomic::{AtomicUsize, Ordering};

use crate::paks::{Paks, Wanted};
use crate::{Fail, Kind, Res, u32_at};

unsafe extern "C" {
    #[allow(clippy::too_many_arguments)]
    fn meshopt_simplifyWithAttributes(
        out: *mut u32, indices: *const u32, index_count: usize, positions: *const f32, vertex_count: usize, positions_stride: usize, attributes: *const f32, attributes_stride: usize, weights: *const f32,
        attribute_count: usize, lock: *const u8, target: usize, error: f32, options: u32, result_error: *mut f32,
    ) -> usize;
    fn meshopt_optimizeVertexCache(out: *mut u32, indices: *const u32, index_count: usize, vertex_count: usize);
    fn meshopt_encodeIndexBuffer(out: *mut u8, room: usize, indices: *const u32, index_count: usize) -> usize;
    fn meshopt_encodeIndexBufferBound(index_count: usize, vertex_count: usize) -> usize;
    fn meshopt_encodeIndexVersion(version: i32);
}

/// Everything standing still of fifty thousand triangles and more, and two smaller things that stand far off in the same view.
const THINGS: [&str; 60] = [
    "/SK_F302_102_StrapBase.uasset",
    "/SK_BF302_StrapBase.uasset",
    "/S_F150_107_Chain_Carina.uasset",
    "/S_F150_108_BridgeWire.uasset",
    "/S_F302_102_Ice.uasset",
    "/S_F001_001_OtherBuilding05.uasset",
    "/S_BF308_201_Bridge02.uasset",
    "/S_BF308_201_Building01.uasset",
    "/S_BF204_101_Pillars1.uasset",
    "/S_F207_102_OuterPillar02.uasset",
    "/S_F308_101_Bridge02.uasset",
    "/S_F308_101_Bridge01.uasset",
    "/S_F150_107_TowerBottom.uasset",
    "/S_BF308_201_Bridge01.uasset",
    "/S_BF204_101_PillarA.uasset",
    "/S_F499_3_02_32.uasset",
    "/S_F305_101_003_SpiderWeb01.uasset",
    "/S_F499_2_04_30.uasset",
    "/S_BF499_2_101_Floor01.uasset",
    "/S_F150_108_BridgeParts.uasset",
    "/S_F150_101_001_FarBuilding01.uasset",
    "/S_Phase2.uasset",
    "/S_BF304_201_Cartain02.uasset",
    "/S_F204_101_Outer.uasset",
    "/S_F203_101_Outer.uasset",
    "/S_F205_101_Outer.uasset",
    "/S_F202_101_Outer.uasset",
    "/S_F499_3_02_31.uasset",
    "/S_F499_4_04_01.uasset",
    "/S_F499_2_11_01.uasset",
    "/S_F150_107_FarGround.uasset",
    "/S_F499_2_02_32.uasset",
    "/S_F207_101_Outer1.uasset",
    "/S_F150_107_TowerBase.uasset",
    "/S_F499_4_05_01.uasset",
    "/S_F204_02_01.uasset",
    "/S_F101_121_Outer_DomeFence.uasset",
    "/S_F101_101_DomeFence.uasset",
    "/S_F305_101_002_Skeleton.uasset",
    "/S_F499_3_11_01.uasset",
    "/S_F308_101_Car05.uasset",
    "/S_F499_5_04_01.uasset",
    "/S_F204_05_01.uasset",
    "/S_F499_4_07_01.uasset",
    "/S_BF423_201_Tower.uasset",
    "/S_BF207_101_Gate.uasset",
    "/S_F499_5_02_30.uasset",
    "/S_F499_5_08_01.uasset",
    "/S_F207_101_Outer_tartaros.uasset",
    "/S_F499_3_05_01.uasset",
    "/S_F499_5_04_02.uasset",
    "/S_F499_2_02_30.uasset",
    "/S_F499_2_04_01.uasset",
    "/S_F499_2_05_01.uasset",
    "/S_F302_101_Buil04.uasset",
    "/S_F499_3_03_01.uasset",
    "/S_F104_101_Statu.uasset",
    "/S_F499_2_06_01.uasset",
    "/S_F308_101_Car04.uasset",
    "/S_F308_101_BaseParts.uasset",
];
/// A part has no more triangles than this, or four times as many if it is small.
const PART: usize = 3000;
const SMALL: f32 = 250.0;
/// The ways to a shorter list: what a normal and a texture coordinate weigh against the shape, whether loose small pieces may go, and whether the
/// simplifier sees bare places. A hard edge is several points of one place with normals of their own, and they hold it back otherwise.
const WAYS: [(f32, f32, u32, bool); 8] =
    [(0.01, 0.2, 0, false), (0.1, 0.3, 0, false), (0.4, 0.5, 0, false), (0.01, 0.2, PRUNE, false), (0.1, 0.3, PRUNE, false), (0.0, 0.0, 0, true), (0.0, 0.0, PRUNE, true), (0.15, 0.0, 0, true)];
const PRUNE: u32 = 8;
/// Each step of a way asks for so many of the triangles of the one before it.
const STEP: f64 = 0.68;
/// Where a material moves the points, a list must not have much longer edges than the game's.
const LONG: f32 = 1.25;
const SHORT: f32 = 60.0;
/// What swings is as far as this from where it hangs at the most; and what is as large as this is in every view.
const SWING: f32 = 60.0;
const AFAR: f32 = 1e6;
/// The record's flag: all of it goes with one bone, so its parts may be left out for where they are.
const STIFF: u8 = 2;
const NONE: u32 = u32::MAX;

type Point = [f32; 3];

struct Thing {
    /// What the runtime knows it by, summed over the game's own bytes: a nought may have a minus there, and here it has none.
    head: u64,
    key: u64,
    points: Vec<Point>,
    normals: Vec<Point>,
    /// The first set of texture coordinates.
    marks: Vec<[f32; 2]>,
    /// As drawn, turned over, for the depth alone, that turned over.
    lists: Vec<Vec<u32>>,
    wide: bool,
    /// First index, triangles.
    sections: Vec<(usize, usize)>,
    /// Of a thing with bones: four of them and their weights, for each point.
    bones: Option<Vec<[u8; 8]>>,
}

struct Reader<'a> {
    b: &'a [u8],
    at: usize,
}

impl<'a> Reader<'a> {
    fn take(&mut self, n: usize) -> Option<&'a [u8]> {
        let r = self.b.get(self.at..self.at.checked_add(n)?)?;
        self.at += n;
        Some(r)
    }

    fn u32(&mut self) -> Option<usize> {
        self.take(4).map(|b| u32_at(b, 0) as usize)
    }

    /// Size of one, how many, and their bytes.
    fn bulk(&mut self) -> Option<(usize, usize, &'a [u8])> {
        let (e, n) = (self.u32()?, self.u32()?);
        Some((e, n, self.take(e.checked_mul(n)?).filter(|_| e <= 64)?))
    }

    fn list(&mut self) -> Option<(Vec<u32>, bool)> {
        let wide = self.u32()?;
        let (e, n, d) = self.bulk()?;
        self.u32()?;
        if wide > 1 || e != 1 || n % if wide == 1 { 12 } else { 6 } != 0 {
            return None;
        }
        Some((if wide == 1 { d.chunks_exact(4).map(|c| u32_at(c, 0)).collect() } else { d.chunks_exact(2).map(|c| u16::from_le_bytes([c[0], c[1]]) as u32).collect() }, wide == 1))
    }
}

/// The first detail level of a thing that stands still, as the engine writes it: the sections, the points, their normals and texture coordinates,
/// colours, and the lists.
fn read(b: &[u8]) -> Option<Thing> {
    let mut from = 0;
    while let Some(at) = memchr::memmem::find(&b[from..], &[12, 0, 0, 0]).map(|p| p + from) {
        from = at + 1;
        if at < 14 || at + 16 > b.len() {
            continue;
        }
        let (v, e, c) = (u32_at(b, at + 4) as usize, u32_at(b, at + 8), u32_at(b, at + 12) as usize);
        if e == 12 && v == c && (3..1 << 22).contains(&v) && let Some(t) = behind(b, at, v) {
            return Some(t);
        }
    }
    None
}

/// The points and what they look like, as both kinds of model have them.
struct Looks {
    head: u64,
    key: u64,
    points: Vec<Point>,
    normals: Vec<Point>,
    marks: Vec<[f32; 2]>,
}

fn looks(r: &mut Reader, v: usize) -> Option<Looks> {
    let floats = |c: &[u8]| [0, 4, 8].map(|o| f32::from_bits(u32_at(c, o)) + 0.0);
    let places = r.take(12 * v)?;
    if v < 16 {
        return None;
    }
    let (head, key) = numbers(places, v);
    let points: Vec<Point> = places.chunks_exact(12).map(floats).collect();
    if points.iter().flatten().any(|x| !x.is_finite() || x.abs() > 1e7) {
        return None;
    }
    r.take(2)?;
    let (sets, n, full, fine) = (r.u32()?, r.u32()?, r.u32()?, r.u32()?);
    if n != v || !(1..=8).contains(&sets) || full > 1 || fine > 1 {
        return None;
    }
    let (te, tn, t) = r.bulk()?;
    let (ue, un, u) = r.bulk()?;
    if te * tn != v * (8 + 8 * fine) || ue * un != v * sets * (4 + 4 * full) {
        return None;
    }
    let normals = if fine == 1 {
        t.chunks_exact(16).map(|c| [8, 10, 12].map(|o| i16::from_le_bytes([c[o], c[o + 1]]) as f32 / 32767.0)).collect()
    } else {
        t.chunks_exact(8).map(|c| [4, 5, 6].map(|o| c[o] as i8 as f32 / 127.0)).collect()
    };
    let marks = u
        .chunks_exact(sets * (4 + 4 * full))
        .map(|c| if full == 1 { [0, 4].map(|o| f32::from_bits(u32_at(c, o))) } else { [0, 2].map(|o| half(u16::from_le_bytes([c[o], c[o + 1]]))) }.map(|x| if x.is_finite() { x } else { 0.0 }))
        .collect();
    Some(Looks { head, key, points, normals, marks })
}

fn behind(b: &[u8], at: usize, v: usize) -> Option<Thing> {
    let mut r = Reader { b, at: at + 16 };
    let Looks { head, key, points, normals, marks } = looks(&mut r, v)?;
    r.take(2)?;
    r.u32()?;
    if r.u32()? > 0 {
        r.bulk()?;
    }
    // the flags in front of the points say whether the turned over lists were left out
    let turned = b[at - 1] & 4 == 0;
    let mut lists = Vec::new();
    let mut wide = false;
    for k in 0..4 {
        lists.push(if k % 2 == 1 && !turned {
            Vec::new()
        } else {
            let (l, w) = r.list()?;
            wide |= w;
            l
        });
    }
    if lists.iter().flatten().any(|&i| i as usize >= v) {
        return None;
    }
    let sections = sections(b, at - 14, v, lists[0].len()).or_else(|| sections(b, at - 2, v, lists[0].len()))?;
    Some(Thing { head, key, points, normals, marks, lists, wide, sections, bones: None })
}

/// The first detail level of a thing with bones: the sections, some lists, the indices, the points and their looks, and which bones each goes with.
fn read_bones(b: &[u8]) -> Option<Thing> {
    let mut from = 0;
    while let Some(at) = memchr::memmem::find(&b[from..], &[12, 0, 0, 0]).map(|p| p + from) {
        from = at + 1;
        if at + 16 > b.len() {
            return None;
        }
        let (v, e, c) = (u32_at(b, at + 4) as usize, u32_at(b, at + 8), u32_at(b, at + 12) as usize);
        if e != 12 || v != c || !(16..1 << 22).contains(&v) {
            continue;
        }
        let mut r = Reader { b, at: at + 16 };
        let Some(Looks { head, key, points, normals, marks }) = looks(&mut r, v) else { continue };
        let (list, wide, start) = list_before(b, at)?;
        if list.iter().any(|&i| i as usize >= v) {
            return None;
        }
        let sections = chain(b, start, &list)?;
        let bones = weights(b, r.at, v)?;
        return Some(Thing { head, key, points, normals, marks, lists: vec![list, Vec::new(), Vec::new(), Vec::new()], wide, sections, bones: Some(bones) });
    }
    None
}

/// The list that ends where the points begin, give or take the flags between them: the size of one index in a byte, that again in a word, how many.
fn list_before(b: &[u8], at: usize) -> Option<(Vec<u32>, bool, usize)> {
    for end in [0, 2, 4, 6, 8].iter().filter_map(|gap| at.checked_sub(*gap)) {
        for size in [2usize, 4] {
            let head = [size as u8, size as u8, 0, 0, 0];
            let mut to = end;
            while let Some(q) = memchr::memmem::rfind(&b[..to], &head) {
                if end - q > 9 + size * (1 << 23) {
                    break;
                }
                let n = b.get(q + 5..q + 9).map_or(0, |_| u32_at(b, q + 5) as usize);
                if n > 0 && n % 3 == 0 && q + 9 + size * n == end {
                    let d = &b[q + 9..end];
                    let x = if size == 4 { d.chunks_exact(4).map(|c| u32_at(c, 0)).collect() } else { d.chunks_exact(2).map(|c| u16::from_le_bytes([c[0], c[1]]) as u32).collect() };
                    return Some((x, size == 4, q));
                }
                to = q + 4;
            }
        }
    }
    None
}

/// The sections of a model with bones. Their records are of many lengths, with megabytes between them, and each says: its first index, its triangles, a
/// flag, a byte, whether it casts a shadow, its first point, no cloth, its bones (how many, and the numbers), its points. The first of them begins with
/// index 0, the next where that one ends, the last ends with the list.
fn chain(b: &[u8], stop: usize, list: &[u32]) -> Option<Vec<(usize, usize)>> {
    let (mut found, mut first, mut from) = (Vec::new(), 0usize, 0usize);
    while first < list.len() {
        // (a first index of 0 lies among other noughts: every place is looked at)
        let q = from + memchr::memmem::find(&b[from..stop], &(first as u32).to_le_bytes())?;
        from = q + 1;
        let w = |o: usize| b.get(q + o..q + o + 4).map_or(usize::MAX, |_| u32_at(b, q + o) as usize);
        let (t, bones) = (w(4), w(25));
        if t == 0 || t > (list.len() - first) / 3 || w(8) > 1 || w(13) > 1 || w(21) != 0 || !(1..=256).contains(&bones) {
            continue;
        }
        let mine = &list[first..first + 3 * t];
        let (least, most) = mine.iter().fold((u32::MAX, 0), |(l, m), &i| (l.min(i), m.max(i)));
        if w(17) == least as usize && w(29 + 2 * bones) == (most - least) as usize + 1 {
            found.push((first, t));
            first += 3 * t;
            from = q + 33;
        }
    }
    Some(found)
}

/// Four bones and their weights for each point, eight bytes: a head that says how many bytes, and the bytes.
fn weights(b: &[u8], from: usize, v: usize) -> Option<Vec<[u8; 8]>> {
    let (four, all) = (u32::try_from(4 * v).ok()?, u32::try_from(8 * v).ok()?);
    let head: Vec<u8> = [four, v as u32].iter().flat_map(|x| x.to_le_bytes()).collect();
    let body: Vec<u8> = [1, all].iter().flat_map(|x| x.to_le_bytes()).collect();
    let near = &b[from..b.len().min(from + 4096)];
    memchr::memmem::find_iter(near, &head).find_map(|h| {
        let at = from + h + memchr::memmem::find(&b[from + h..b.len().min(from + h + 64)], &body)? + 8;
        Some(b.get(at..at + 8 * v)?.chunks_exact(8).map(|c| c.try_into().unwrap()).collect())
    })
}

/// The bone most of a section's points go with, and whether a point goes with it and nothing else.
fn carrier(bones: &[[u8; 8]], list: &[u32]) -> u32 {
    let mut many = [0usize; 256];
    list.iter().for_each(|&i| (0..4).filter(|&k| bones[i as usize][4 + k] > 0).for_each(|k| many[bones[i as usize][k] as usize] += 1));
    (0..256).max_by_key(|&k| (many[k], std::cmp::Reverse(k))).unwrap_or(0) as u32
}

fn alone(w: &[u8; 8], bone: u32) -> bool {
    (0..4).all(|k| w[4 + k] == 0 || w[k] as u32 == bone) && w[4..].iter().map(|&x| x as u32).sum::<u32>() == 255
}

/// A number of sixteen bits.
fn half(b: u16) -> f32 {
    let (e, m) = ((b >> 10 & 31) as i32, (b & 1023) as f32);
    let x = if e == 0 { m * 2f32.powi(-24) } else if e == 31 { f32::INFINITY } else { (1.0 + m / 1024.0) * 2f32.powi(e - 15) };
    if b >> 15 == 1 { -x } else { x }
}

/// The table of sections that ends at `end`: its count, and records of nine words that add up to the whole list.
fn sections(b: &[u8], end: usize, v: usize, n: usize) -> Option<Vec<(usize, usize)>> {
    (1..=128usize).find_map(|k| {
        let at = end.checked_sub(36 * k + 4)?;
        if u32_at(b, at) as usize != k {
            return None;
        }
        let rows: Vec<[usize; 9]> = b[at + 4..end].chunks_exact(36).map(|c| std::array::from_fn(|i| u32_at(c, 4 * i) as usize)).collect();
        let fits = |s: &[usize; 9]| s[0] < 256 && s[1] + 3 * s[2] <= n && s[3] <= s[4] && s[4] < v && s[5..].iter().all(|&x| x <= 1);
        (rows.iter().all(fits) && rows.iter().map(|s| 3 * s[2]).sum::<usize>() == n).then(|| rows.iter().filter(|s| s[2] > 0).map(|s| (s[1], s[2])).collect())
    })
}

/// The sums the runtime knows a thing and its lists by.
fn mix(words: impl IntoIterator<Item = u32>) -> u64 {
    words.into_iter().fold(0xcbf2_9ce4_8422_2325, |h, w| {
        let h = (h ^ w as u64).wrapping_mul(0x100_0000_01b3);
        h ^ h >> 32
    })
}

/// Sixteen places spread evenly over n.
fn spread(n: usize) -> impl Iterator<Item = usize> {
    (0..16).map(move |k| k * (n - 1) / 15)
}

/// The first three places of a model, and how many it has with sixteen spread over them (runtime/src/runtime/nvn_lod.c sums the same).
fn numbers(places: &[u8], v: usize) -> (u64, u64) {
    let at = |k: usize| [0, 4, 8].map(|o| u32_at(places, 12 * k + o));
    (mix((0..3).flat_map(at)), mix([v as u32].into_iter().chain(spread(v).flat_map(at))))
}

fn bits(p: Point) -> [u32; 3] {
    p.map(f32::to_bits)
}

fn list_key(x: &[u32], wide: bool) -> u64 {
    mix([x.len() as u32, 2 + 2 * wide as u32].into_iter().chain(spread(x.len()).map(|k| x[k])))
}

fn minus(a: Point, b: Point) -> Point {
    std::array::from_fn(|k| a[k] - b[k])
}

fn dot(a: Point, b: Point) -> f32 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}

fn cross(a: Point, b: Point) -> Point {
    [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
}

/// The lowest and the highest corner of some points.
fn bounds(p: impl IntoIterator<Item = Point>) -> (Point, Point) {
    p.into_iter().fold(([f32::INFINITY; 3], [f32::NEG_INFINITY; 3]), |(lo, hi), q| (std::array::from_fn(|k| lo[k].min(q[k])), std::array::from_fn(|k| hi[k].max(q[k]))))
}

/// Triangles halved along the longest side of the room they take, until each heap is small enough.
fn split(centres: &[Point]) -> Vec<Vec<u32>> {
    let (mut todo, mut done) = (vec![(0..centres.len() as u32).collect::<Vec<u32>>()], Vec::new());
    while let Some(mut t) = todo.pop() {
        let (lo, hi) = bounds(t.iter().map(|&i| centres[i as usize]));
        let room = minus(hi, lo);
        if t.len() <= PART || t.len() <= 4 * PART && dot(room, room).sqrt() / 2.0 <= SMALL {
            t.sort_unstable();
            done.push(t);
            continue;
        }
        let axis = (0..3).fold(0, |a, k| if room[k] > room[a] { k } else { a });
        t.sort_by(|&a, &b| centres[a as usize][axis].total_cmp(&centres[b as usize][axis]).then(a.cmp(&b)));
        let behind = t.split_off(t.len() / 2);
        todo.push(behind);
        todo.push(t);
    }
    done
}

struct Level {
    /// The largest scales it is good for: in the picture, in a shadow.
    good: [f32; 2],
    count: u32,
    long: bool,
    data: Vec<u8>,
}

struct Part {
    low: Point,
    high: Point,
    first: usize,
    count: usize,
    /// Its own full list, if its section has other parts too.
    own: Option<Vec<u8>>,
    levels: Vec<Level>,
    bone: u32,
}

/// A list as the file holds it (meshoptimizer's own way), over the thing's own points.
fn code(x: &[u32]) -> Vec<u8> {
    let most = x.iter().max().map_or(0, |&m| m as usize + 1);
    // SAFETY: the room is what the library asks for, and the length that of the slice.
    unsafe {
        meshopt_encodeIndexVersion(1);
        let mut out = vec![0u8; meshopt_encodeIndexBufferBound(x.len(), most)];
        let n = meshopt_encodeIndexBuffer(out.as_mut_ptr(), out.len(), x.as_ptr(), x.len());
        out.truncate(n);
        out
    }
}

/// The same triangles in an order the card's memory of points likes.
fn order(x: &[u32]) -> Vec<u32> {
    let mut used = x.to_vec();
    used.sort_unstable();
    used.dedup();
    let near: Vec<u32> = x.iter().map(|v| used.binary_search(v).unwrap() as u32).collect();
    let mut out = vec![0u32; x.len()];
    // SAFETY: both lists are as long as is said, and every number lies inside `used`.
    unsafe { meshopt_optimizeVertexCache(out.as_mut_ptr(), near.as_ptr(), near.len(), used.len()) };
    out.into_iter().map(|i| used[i as usize]).collect()
}

fn longest(p: &[Point], x: &[u32]) -> f32 {
    x.chunks_exact(3)
        .flat_map(|t| [(0, 1), (1, 2), (2, 0)].map(|(a, b)| minus(p[t[a] as usize], p[t[b] as usize])))
        .map(|d| dot(d, d))
        .fold(0.0, f32::max)
        .sqrt()
}

/// The lists the port has chosen for a part.
fn levels(t: &Thing, tri: &[u32], place: &[u32], seam: &[bool], chosen: &[(usize, i32, [f32; 2])]) -> Vec<Level> {
    if chosen.is_empty() {
        return Vec::new();
    }
    let (shape, edge) = (Shape::new(t, tri, place, seam), longest(&t.points, tri));
    let level = |&(way, step, good): &(usize, i32, [f32; 2])| {
        let (x, _) = shape.list(way, step)?;
        // (nothing moves the points of a thing with bones but the bones)
        Some(Level { good, count: x.len() as u32, long: t.bones.is_none() && longest(&t.points, &x) > (LONG * edge).max(SHORT), data: code(&order(&x)) })
    };
    let mut out: Vec<Level> = chosen.iter().filter_map(level).collect();
    out.sort_by_key(|l| std::cmp::Reverse(l.count));
    out
}

/// One part as the simplifier sees it.
pub struct Shape<'a> {
    t: &'a Thing,
    /// Its points, by their numbers in the thing, and its triangles over them.
    used: Vec<u32>,
    near: Vec<u32>,
    points: Vec<Point>,
    /// Normal and texture coordinates of each.
    looks: Vec<[f32; 5]>,
    fixed: Vec<u8>,
    surface: Vec<u32>,
    /// Its bare places: the points at each, their mean normals, and the triangles over them.
    here: Vec<Vec<u32>>,
    bare: Vec<Point>,
    lean: Vec<Point>,
    bare_near: Vec<u32>,
    bare_fixed: Vec<u8>,
    size: f32,
    /// Texture a unit of length.
    grain: f32,
}

impl<'a> Shape<'a> {
    fn new(t: &'a Thing, tri: &[u32], place: &[u32], seam: &[bool]) -> Self {
        let used: Vec<u32> = tri.iter().copied().collect::<BTreeSet<u32>>().into_iter().collect();
        let near: Vec<u32> = tri.iter().map(|v| used.binary_search(v).unwrap() as u32).collect();
        let points: Vec<Point> = used.iter().map(|&u| t.points[u as usize]).collect();
        let looks = used.iter().map(|&u| { let (n, m) = (t.normals[u as usize], t.marks[u as usize]); [n[0], n[1], n[2], m[0], m[1]] }).collect();
        let places: Vec<u32> = used.iter().map(|&u| place[u as usize]).collect::<BTreeSet<u32>>().into_iter().collect();
        let of: Vec<u32> = used.iter().map(|&u| places.binary_search(&place[u as usize]).unwrap() as u32).collect();
        let mut here: Vec<Vec<u32>> = vec![Vec::new(); places.len()];
        used.iter().zip(&of).for_each(|(&u, &q)| here[q as usize].push(u));
        let lean = here.iter().map(|h| {
            let n: [f64; 3] = std::array::from_fn(|k| h.iter().map(|&v| t.normals[v as usize][k] as f64).sum());
            let l = (n[0] * n[0] + n[1] * n[1] + n[2] * n[2]).sqrt().max(1e-9);
            n.map(|x| (x / l) as f32)
        });
        let (mut flat, mut on) = (0f64, 0f64);
        for c in near.chunks_exact(3) {
            let (p, m) = ([0, 1, 2].map(|k| points[c[k] as usize]), [0, 1, 2].map(|k| t.marks[used[c[k] as usize] as usize]));
            let n = cross(minus(p[1], p[0]), minus(p[2], p[0]));
            flat += dot(n, n).sqrt() as f64;
            on += ((m[1][0] - m[0][0]) as f64 * (m[2][1] - m[0][1]) as f64 - (m[1][1] - m[0][1]) as f64 * (m[2][0] - m[0][0]) as f64).abs();
        }
        let (lo, hi) = bounds(points.iter().copied());
        let room = minus(hi, lo);
        Self {
            t,
            fixed: used.iter().map(|&u| seam[place[u as usize] as usize] as u8).collect(),
            surface: surfaces(used.len(), &near),
            bare: here.iter().map(|h| t.points[h[0] as usize]).collect(),
            lean: lean.collect(),
            bare_near: near.chunks_exact(3).map(|c| [of[c[0] as usize], of[c[1] as usize], of[c[2] as usize]]).filter(|c| c[0] != c[1] && c[1] != c[2] && c[0] != c[2]).flatten().collect(),
            bare_fixed: places.iter().map(|&q| seam[q as usize] as u8).collect(),
            size: room[0].max(room[1]).max(room[2]),
            grain: if flat > 0.0 { (on / flat).sqrt() as f32 } else { 0.0 },
            used, near, points, looks, here,
        }
    }

    /// The list of a way's step over the thing's own points, and how far it is off, in the thing's own units.
    fn list(&self, way: usize, step: i32) -> Option<(Vec<u32>, f32)> {
        let (normal, mark, options, bare) = WAYS[way];
        let goal = 3 * (self.near.len() as f64 / 3.0 * STEP.powi(step + 1)) as usize;
        if goal < 6 || self.size <= 0.0 {
            return None;
        }
        let marks = if self.grain > 0.0 { (mark / (self.grain * self.size)).min(1e4) } else { 0.0 };
        let weights = [normal, normal, normal, marks, marks];
        let (tri, points, looks, stride, many, fixed) = if bare {
            (&self.bare_near, &self.bare, self.lean.as_ptr().cast::<f32>(), 12, 3, &self.bare_fixed)
        } else {
            (&self.near, &self.points, self.looks.as_ptr().cast::<f32>(), 20, 5, &self.fixed)
        };
        if tri.len() < 6 {
            return None;
        }
        let (mut j, mut e) = (vec![0u32; tri.len()], 0f32);
        // SAFETY: every length is that of the slice beside it, and every index lies inside the points (`behind` and `new` see to it).
        let n = unsafe {
            meshopt_simplifyWithAttributes(j.as_mut_ptr(), tri.as_ptr(), tri.len(), points.as_ptr().cast(), points.len(), 12, looks, stride, weights.as_ptr(), many, fixed.as_ptr(), goal, 1.0, options, &mut e)
        };
        j.truncate(n);
        if n < 6 {
            return None;
        }
        let x = if bare { j.chunks_exact(3).flat_map(|c| self.dress([c[0], c[1], c[2]])).collect() } else { j.iter().map(|&i| self.used[i as usize]).collect() };
        Some((x, e * self.size))
    }

    /// A triangle between places, with a point for each corner: of the surface that has one at most of the corners and whose normals fit; a corner
    /// without one takes the point with the nearest normal.
    fn dress(&self, c: [u32; 3]) -> [u32; 3] {
        let q = c.map(|k| self.bare[k as usize]);
        let n = cross(minus(q[1], q[0]), minus(q[2], q[0]));
        let l = dot(n, n).sqrt().max(1e-20);
        let out = n.map(|x| -x / l);
        let fit = |v: u32| dot(self.t.normals[v as usize], out);
        let of = |v: u32| self.surface[self.used.binary_search(&v).unwrap()];
        let best = |k: usize, s: Option<u32>| {
            let mut b: Option<u32> = None;
            for &v in self.here[c[k] as usize].iter().filter(|&&v| s.is_none_or(|s| of(v) == s)) {
                if b.is_none_or(|b| fit(v) > fit(b)) {
                    b = Some(v);
                }
            }
            b
        };
        let plain = [0, 1, 2].map(|k| best(k, None).unwrap());
        let (mut tried, mut chosen) = (Vec::new(), (f32::NEG_INFINITY, plain));
        for s in c.iter().flat_map(|&k| self.here[k as usize].iter().map(|&v| of(v))) {
            if tried.contains(&s) {
                continue;
            }
            tried.push(s);
            let on = [0, 1, 2].map(|k| best(k, Some(s)));
            let score: f32 = on.iter().flatten().map(|&v| 1.0 + 0.75 * fit(v)).sum();
            if score > chosen.0 + 1e-6 {
                chosen = (score, std::array::from_fn(|k| on[k].unwrap_or(plain[k])));
            }
        }
        chosen.1
    }
}

/// Points that the triangles join are one surface: the number of each point's.
fn surfaces(points: usize, near: &[u32]) -> Vec<u32> {
    let mut up: Vec<u32> = (0..points as u32).collect();
    fn top(up: &mut [u32], mut i: u32) -> u32 {
        while up[i as usize] != i {
            up[i as usize] = up[up[i as usize] as usize];
            i = up[i as usize];
        }
        i
    }
    for c in near.chunks_exact(3) {
        for k in [c[1], c[2]] {
            let (a, b) = (top(&mut up, c[0]), top(&mut up, k));
            up[a.max(b) as usize] = a.min(b);
        }
    }
    (0..points as u32).map(|i| top(&mut up, i)).collect()
}

/// The things by name, and for each of its parts: way, step, and the scales the list is good up to, in the picture and in a shadow.
type Chosen = HashMap<String, Vec<Vec<(usize, i32, [f32; 2])>>>;

/// `= name`, then a line for each part: `way.step picture shadow` over and over.
fn chosen(text: &str) -> Option<Chosen> {
    let mut all: Chosen = HashMap::new();
    let mut name = String::new();
    for l in text.lines().filter(|l| !l.starts_with('#')) {
        if let Some(n) = l.strip_prefix("= ") {
            name = n.trim().into();
            all.insert(name.clone(), Vec::new());
            continue;
        }
        let w: Vec<&str> = l.split_whitespace().collect();
        let row = w.chunks(3).map(|c| {
            let (way, step) = c.first()?.split_once('.')?;
            Some((way.parse().ok().filter(|&w| w < WAYS.len())?, step.parse().ok()?, [c.get(1)?.parse().ok()?, c.get(2)?.parse().ok()?]))
        });
        all.get_mut(&name)?.push(row.collect::<Option<_>>()?);
    }
    Some(all)
}

/// The parts of a thing: which triangles of which section, and whether that is all of it; the places its points lie at; the places where two parts
/// meet: nothing moves there.
struct Cut {
    heaps: Vec<(usize, Vec<u32>, bool)>,
    /// First part of each section, how many.
    of_section: Vec<(usize, usize)>,
    place: Vec<u32>,
    seam: Vec<bool>,
}

fn cut(t: &Thing) -> Cut {
    let mut known: HashMap<[u32; 3], u32> = HashMap::new();
    let mut place = Vec::with_capacity(t.points.len());
    for &p in &t.points {
        let n = known.len() as u32;
        place.push(*known.entry(bits(p)).or_insert(n));
    }
    let (mut heaps, mut of_section): (Vec<(usize, Vec<u32>, bool)>, Vec<_>) = (Vec::new(), Vec::new());
    for (s, &(first, n)) in t.sections.iter().enumerate() {
        let tri = &t.lists[0][first..first + 3 * n];
        let centres: Vec<Point> = tri.chunks_exact(3).map(|c| std::array::from_fn(|k| c.iter().map(|&i| t.points[i as usize][k]).sum::<f32>() / 3.0)).collect();
        let h = split(&centres);
        of_section.push((heaps.len(), h.len()));
        let whole = h.len() == 1;
        heaps.extend(h.into_iter().map(|h| (s, h.iter().flat_map(|&i| tri[3 * i as usize..3 * i as usize + 3].to_vec()).collect(), whole)));
    }
    let (mut owner, mut seam) = (vec![NONE; known.len()], vec![false; known.len()]);
    for (k, (_, tri, _)) in heaps.iter().enumerate() {
        for &i in tri {
            let q = place[i as usize] as usize;
            seam[q] |= owner[q] != NONE && owner[q] != k as u32;
            owner[q] = k as u32;
        }
    }
    Cut { heaps, of_section, place, seam }
}

/// One thing as the file has it: how many of its bytes are tables, its longest list, and all of it.
fn record(t: &Thing, chosen: &[Vec<(usize, i32, [f32; 2])>], threads: usize, halt: &(dyn Fn() -> bool + Sync)) -> Option<(usize, usize, Vec<u8>)> {
    let Cut { heaps, of_section, place, seam } = cut(t);
    if !chosen.is_empty() && chosen.len() != heaps.len() {
        return None;
    }
    // Of a thing with bones: whom each section goes with. A part with points that do not is somewhere else when the bones move: where there are few of
    // those it is never left out and never shortened, and the others go as in a thing that stands still; where there are many, as with what swings, no
    // part is left out for where it is, and all are as far away as they look with a hand's breadth more.
    let carried: Vec<u32> = t.sections.iter().map(|&(first, n)| t.bones.as_ref().map_or(0, |b| carrier(b, &t.lists[0][first..first + 3 * n]))).collect();
    let astray: Vec<bool> = heaps.iter().map(|(s, tri, _)| t.bones.as_ref().is_some_and(|b| tri.iter().any(|&i| !alone(&b[i as usize], carried[*s])))).collect();
    let stiff = t.bones.is_some() && astray.iter().filter(|a| **a).count() * 10 <= astray.len();
    let (next, made) = (AtomicUsize::new(0), Mutex::new(heaps.iter().map(|_| None).collect::<Vec<Option<Part>>>()));
    std::thread::scope(|s| {
        for _ in 0..threads.max(1) {
            s.spawn(|| {
                while let Some((k, (sec, tri, whole))) = Some(next.fetch_add(1, Ordering::Relaxed)).and_then(|k| heaps.get(k).map(|h| (k, h))) {
                    if halt() {
                        break;
                    }
                    let (mut low, mut high) = bounds(tri.iter().map(|&i| t.points[i as usize]));
                    let (first, n) = t.sections[*sec];
                    let mut want = chosen.get(k).map_or(&[][..], |c| c);
                    if astray[k] {
                        let more = if stiff { AFAR } else { SWING };
                        (low, high) = (low.map(|x| x - more), high.map(|x| x + more));
                        want = if stiff { &[] } else { want };
                    }
                    let part = Part { low, high, first, count: if *whole { 3 * n } else { tri.len() }, own: (!whole).then(|| code(tri)), levels: levels(t, tri, &place, &seam, want), bone: carried[*sec] };
                    made.lock().unwrap()[k] = Some(part);
                }
            });
        }
    });
    let parts: Vec<Part> = made.into_inner().unwrap().into_iter().collect::<Option<_>>()?;
    // which draws of the game mean which parts
    let mut ranges: Vec<(u64, u32, u32, u16, u16, u8)> = Vec::new();
    for (kind, l) in t.lists.iter().enumerate().filter(|l| l.1.len() == t.lists[0].len()) {
        if kind < 2 {
            for (&(first, n), &(p, many)) in t.sections.iter().zip(&of_section) {
                ranges.push((list_key(&l[first..first + 3 * n], t.wide), 3 * n as u32, first as u32, p as u16, many as u16, kind as u8));
            }
        } else {
            ranges.push((list_key(l, t.wide), l.len() as u32, 0, 0, parts.len() as u16, kind as u8));
        }
    }
    let (mut data, mut longest) = (Vec::<u8>::new(), 0);
    let mut put = |b: &[u8]| {
        let at = data.len() as u32;
        data.extend(b);
        longest = longest.max(b.len());
        at
    };
    let (mut rows, mut lists, mut n) = (Vec::new(), Vec::new(), 0u16);
    for p in &parts {
        let middle: [f64; 3] = std::array::from_fn(|k| (p.low[k] as f64 + p.high[k] as f64) / 2.0);
        rows.extend(middle.iter().flat_map(|&m| (m as f32).to_le_bytes()));
        rows.extend((0..3).flat_map(|k| (((p.high[k] as f64 - middle[k]).max(middle[k] - p.low[k] as f64) * (1.0 + 1e-6) + 1e-4) as f32).to_le_bytes()));
        let own = p.own.as_ref().map(|b| (put(b), b.len() as u32));
        for v in [p.first as u32, p.count as u32, own.map_or(NONE, |o| o.0)] {
            rows.extend(v.to_le_bytes());
        }
        rows.extend(n.to_le_bytes());
        rows.extend((p.levels.len() as u16).to_le_bytes());
        rows.extend(p.bone.to_le_bytes());
        rows.extend(own.map_or(0, |o| o.1).to_le_bytes());
        n += p.levels.len() as u16;
        for l in &p.levels {
            lists.extend(l.good.iter().flat_map(|g| g.to_le_bytes()));
            for v in [l.count, put(&l.data), l.long as u32 | (l.data.len() as u32) << 8] {
                lists.extend(v.to_le_bytes());
            }
        }
    }
    let (low, high) = if t.bones.is_some() { bounds(t.points.iter().copied()) } else { bounds(parts.iter().flat_map(|p| [p.low, p.high])) };
    let middle: Point = std::array::from_fn(|k| ((low[k] as f64 + high[k] as f64) / 2.0) as f32);
    let far = minus(high, middle);
    let tables = 64 + 24 * ranges.len() + rows.len() + lists.len();
    let start = tables.next_multiple_of(16);
    let mut out: Vec<u8> = Vec::with_capacity(start + data.len() + 16);
    for v in [t.points.len() as u32, n as u32, start as u32, data.len() as u32] {
        out.extend(v.to_le_bytes());
    }
    out.extend((ranges.len() as u16).to_le_bytes());
    out.extend((parts.len() as u16).to_le_bytes());
    out.extend([t.wide as u8, if stiff { STIFF } else { 0 }, 0, 0]);
    out.extend(middle.iter().chain([&dot(far, far).sqrt()]).flat_map(|x| x.to_le_bytes()));
    out.resize(64, 0);
    for (key, count, first, p, many, kind) in ranges {
        out.extend(key.to_le_bytes());
        out.extend([count, first].iter().flat_map(|v| v.to_le_bytes()));
        out.extend([p, many].iter().flat_map(|v| v.to_le_bytes()));
        out.extend([kind, 0, 0, 0]);
    }
    out.extend(rows);
    out.extend(lists);
    out.resize(start, 0);
    out.extend(data);
    out.resize(out.len().next_multiple_of(16), 0);
    Some((tables, longest, out))
}

fn model(name: &str, b: &[u8]) -> Option<Thing> {
    if name.rsplit('/').next()?.starts_with("SK_") { read_bones(b) } else { read(b) }
}

fn things(p: &Paks) -> Vec<&String> {
    let mut names: Vec<&String> = p.names.keys().filter(|n| THINGS.iter().any(|t| n.ends_with(t))).collect();
    names.sort();
    names
}

/// What `build` will read of the archives.
pub fn want(p: &Paks, w: &mut Wanted) {
    things(p).iter().for_each(|n| p.want(w, n));
}

/// The file the runtime reads: "O2NLOD04", what the things are known by, what is known of the game's vertex shaders (`shaders`, the port's own
/// table), and the things one after the other, with the lists `lists` names.
pub fn build(p: &Paks, shaders: &[u8], lists: &str, threads: usize, going: &(dyn Fn() -> bool + Sync)) -> Res<Vec<u8>> {
    let wanted = chosen(lists).ok_or_else(|| Fail::damaged("lod.lists"))?;
    let mut all = Vec::new();
    for n in things(p) {
        let t = model(n, &p.asset(n)?.0).ok_or_else(|| Fail::damaged(&format!("{n}: another kind of model")))?;
        let name = n.rsplit('/').next().unwrap_or(n).trim_end_matches(".uasset");
        let made = record(&t, wanted.get(name).map_or(&[], |w| w), threads, &|| !going());
        let (tables, longest, body) = made.ok_or_else(|| if going() { Fail::damaged(&format!("lod.lists: {name}")) } else { Fail::new(Kind::Stopped, "while the largest models were made") })?;
        all.push((t.head, t.points.len() as u32, t.key, tables, longest, body));
    }
    if all.is_empty() || shaders.len() % 16 != 0 {
        return Err(Fail::damaged("the largest models are not in the archives"));
    }
    all.sort_by_key(|a| (a.0, std::cmp::Reverse(a.1), a.2));
    let start = (64 + 32 * all.len() + shaders.len()).next_multiple_of(16);
    let mut out = b"O2NLOD04".to_vec();
    for v in [all.len(), all.iter().map(|a| a.3).max().unwrap_or(0), all.iter().map(|a| a.4).max().unwrap_or(0), 0] {
        out.extend((v as u32).to_le_bytes());
    }
    out.extend(((start + all.iter().map(|a| a.5.len()).sum::<usize>()) as u64).to_le_bytes());
    out.extend((shaders.len() as u32 / 16).to_le_bytes());
    out.resize(64, 0);
    let mut at = start;
    for (head, v, key, tables, _, body) in &all {
        out.extend(head.to_le_bytes());
        out.extend(key.to_le_bytes());
        for w in [*v, (at / 16) as u32, *tables as u32, 0] {
            out.extend(w.to_le_bytes());
        }
        at += body.len();
    }
    out.extend(shaders);
    out.resize(start, 0);
    all.iter().for_each(|a| out.extend(&a.5));
    Ok(out)
}

/// Every list of every way and step, for choosing among them (examples/huge.rs): calls `each` with the part, the way, the step (-1: the whole part),
/// the list and how far it is off.
pub fn every(p: &Paks, name: &str, threads: usize, each: &(dyn Fn(usize, usize, i32, &[u32], f32) + Sync)) -> Res<usize> {
    let n = things(p).into_iter().find(|n| n.contains(name)).ok_or_else(|| Fail::damaged(name))?;
    let t = model(n, &p.asset(n)?.0).ok_or_else(|| Fail::damaged(n))?;
    let (c, next) = (cut(&t), AtomicUsize::new(0));
    std::thread::scope(|s| {
        for _ in 0..threads {
            s.spawn(|| {
                while let Some((k, (_, tri, _))) = Some(next.fetch_add(1, Ordering::Relaxed)).and_then(|k| c.heaps.get(k).map(|h| (k, h))) {
                    each(k, 0, -1, tri, 0.0);
                    let shape = Shape::new(&t, tri, &c.place, &c.seam);
                    for way in 0..WAYS.len() {
                        let mut last = tri.len();
                        for step in 0..16 {
                            let Some((x, e)) = shape.list(way, step) else { break };
                            if x.len() as f64 > last as f64 * 0.97 {
                                break;
                            }
                            last = x.len();
                            each(k, way, step, &x, e);
                        }
                    }
                }
            });
        }
    });
    Ok(c.heaps.len())
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A tube along x, flat facets: every triangle has points of its own.
    fn tube(rings: usize, sides: usize) -> Thing {
        let at = |r: usize, s: usize| {
            let a = s as f32 / sides as f32 * std::f32::consts::TAU;
            [r as f32 * 2.0, a.cos() * 5.0, a.sin() * 5.0]
        };
        let (mut points, mut normals) = (Vec::new(), Vec::new());
        for r in 0..rings {
            for s in 0..sides {
                let (a, b, c, d) = (at(r, s), at(r + 1, s), at(r + 1, (s + 1) % sides), at(r, (s + 1) % sides));
                for t in [[a, b, c], [a, c, d]] {
                    let n = cross(minus(t[1], t[0]), minus(t[2], t[0]));
                    let l = dot(n, n).sqrt();
                    points.extend(t);
                    normals.extend([n.map(|x| -x / l); 3]);
                }
            }
        }
        let list: Vec<u32> = (0..points.len() as u32).collect();
        let marks = points.iter().map(|p: &Point| [p[0], p[1]]).collect();
        Thing { head: 0, key: 0, sections: vec![(0, list.len() / 3)], lists: vec![list.clone(), Vec::new(), list, Vec::new()], wide: true, points, normals, marks, bones: None }
    }

    /// A nought with a minus is another number to the runtime, which sums the words as the game wrote them.
    #[test]
    fn a_thing_is_known_by_the_games_own_words() {
        let words = |minus: bool| (0..180).flat_map(|k| (if k == 4 && minus { 0x8000_0000u32 } else { k % 4 }).to_le_bytes()).collect::<Vec<u8>>();
        let ((a, b), (c, d)) = (numbers(&words(false), 60), numbers(&words(true), 60));
        assert!(a != c && b == d); // the second place is among the first three, not among the sixteen
        assert_eq!(a, mix((0..9).map(|k| k % 4)));
    }

    #[test]
    fn every_way_shortens_a_tube() {
        let t = tube(200, 16);
        let c = cut(&t);
        let shape = Shape::new(&t, &c.heaps[0].1, &c.place, &c.seam);
        for way in 5..WAYS.len() {
            let lists: Vec<_> = (0..4).map_while(|s| shape.list(way, s)).collect();
            assert!(lists.len() == 4 && lists.windows(2).all(|w| w[1].0.len() < w[0].0.len() && w[1].1 >= w[0].1), "way {way}");
            assert!(lists.iter().flat_map(|l| &l.0).all(|i| c.heaps[0].1.contains(i)));
        }
    }

    /// A model with bones as the engine writes it, of two sections: noughts in front, the records with other lengths between them, the list, the points and
    /// their looks, the weights. The first section goes with its bone 2 but for `astray` of its points.
    fn with_bones(astray: usize) -> Vec<u8> {
        let t = tube(400, 16);
        let (n, v) = (t.lists[0].len(), t.points.len());
        let cut = n / 2;
        let mut b = vec![0u8; 33];
        let mut word = |b: &mut Vec<u8>, w: &[u32]| b.extend(w.iter().flat_map(|x| x.to_le_bytes()));
        for (first, many, bones) in [(0, cut, 3usize), (cut, n - cut, 1)] {
            b.extend([7, 0]);
            word(&mut b, &[first as u32, many as u32 / 3, 0]);
            b.push(1);
            word(&mut b, &[1, first as u32, 0, bones as u32]);
            b.extend((0..bones as u16).flat_map(|k| (k + 40).to_le_bytes()));
            word(&mut b, &[many as u32, 4, 0, 0, u32::MAX]);
            b.extend(vec![0u8; 1000]);
        }
        b.extend([4, 4, 0, 0, 0]);
        word(&mut b, &[n as u32]);
        word(&mut b, &t.lists[0]);
        word(&mut b, &[12, v as u32, 12, v as u32]);
        b.extend(t.points.iter().flatten().flat_map(|x| x.to_le_bytes()));
        b.extend([1, 0]);
        word(&mut b, &[1, v as u32, 1, 0, 8, v as u32]);
        b.extend(t.normals.iter().flat_map(|q| [0, 0, 0, 0, (q[0] * 127.0) as i8 as u8, (q[1] * 127.0) as i8 as u8, (q[2] * 127.0) as i8 as u8, 127]));
        word(&mut b, &[8, v as u32]);
        b.extend(t.marks.iter().flatten().flat_map(|x| x.to_le_bytes()));
        b.extend([1, 0]);
        word(&mut b, &[0, 4, 4 * v as u32, v as u32, 0]);
        b.extend([1, 0]);
        word(&mut b, &[1, 8 * v as u32]);
        b.extend((0..v).flat_map(|i| if i >= cut { [0, 0, 0, 0, 255, 0, 0, 0] } else if i < astray { [2, 1, 0, 0, 200, 55, 0, 0] } else { [2, 0, 0, 0, 255, 0, 0, 0] }));
        b
    }

    #[test]
    fn a_thing_with_bones() {
        let t = read_bones(&with_bones(0)).unwrap();
        let n = t.lists[0].len();
        assert_eq!((t.sections.clone(), t.wide, t.points.len()), (vec![(0, n / 6), (n / 2, n / 6)], true, n));
        assert!(t.points == tube(400, 16).points && t.bones.as_ref().unwrap()[0] == [2, 0, 0, 0, 255, 0, 0, 0]);
        let parts = cut(&t).heaps.len();
        let want = vec![vec![(5, 1, [2.0f32, 3.0])]; parts];
        let row = |b: &[u8], k: usize| {
            let at = 64 + 24 * u16::from_le_bytes([b[16], b[17]]) as usize + 48 * k;
            (f32::from_bits(u32_at(b, at + 12)), u16::from_le_bytes([b[at + 38], b[at + 39]]), u32_at(b, at + 40))
        };
        // all of it goes with its sections' bones: as what stands still
        let b = record(&t, &want, 2, &|| false).unwrap().2;
        assert!(b[21] == STIFF && row(&b, 0).1 == 1 && row(&b, 0).2 == 2 && row(&b, parts - 1).2 == 0 && row(&b, 0).0 < 2000.0);
        // many of its points go with others: nothing is left out for where it is, and it is a little nearer than it looks
        let b = record(&read_bones(&with_bones(n / 2)).unwrap(), &want, 2, &|| false).unwrap().2;
        assert!(b[21] == 0 && row(&b, 0).1 == 1);
        // no bytes of it, no thing
        assert!(read_bones(&with_bones(0)[..200_000]).is_none() && read_bones(&[12, 0, 0, 0]).is_none());
    }

    /// Few of the points go with another bone: their part is in every view and never shortened.
    #[test]
    fn what_goes_astray_stays() {
        let mut t = tube(14000, 16);
        let n = t.points.len();
        t.bones = Some((0..n).map(|i| if i < 24 { [0, 0, 0, 0, 255, 0, 0, 0] } else { [3, 0, 0, 0, 255, 0, 0, 0] }).collect());
        let parts = cut(&t).heaps.len();
        assert!(parts > 10);
        let b = record(&t, &vec![vec![(5, 1, [2.0f32, 3.0])]; parts], 4, &|| false).unwrap().2;
        let rows = 64 + 24 * u16::from_le_bytes([b[16], b[17]]) as usize;
        let all: Vec<_> = (0..parts).map(|k| (f32::from_bits(u32_at(&b, rows + 48 * k + 12)) >= AFAR, u16::from_le_bytes([b[rows + 48 * k + 38], b[rows + 48 * k + 39]]))).collect();
        assert!(b[21] == STIFF && all.iter().filter(|a| a.0).count() == 1 && all.iter().all(|a| a.0 == (a.1 == 0)));
    }

    #[test]
    fn numbers_of_sixteen_bits() {
        assert_eq!([0x3C00, 0xC000, 0x3555, 0x0001, 0x8000].map(half), [1.0, -2.0, 0.33325195, 5.9604645e-8, 0.0]);
    }

    #[test]
    fn what_the_port_has_chosen() {
        let c = chosen("# a word\n= A\n5.3 1.5 2 7.0 0.25 0\n\n= B\n0.1 1 1\n").unwrap();
        assert_eq!(c["A"], [vec![(5, 3, [1.5, 2.0]), (7, 0, [0.25, 0.0])], vec![]]);
        assert_eq!(c["B"].len(), 1);
        assert!(chosen("= A\n9.1 1 1").is_none() && chosen("= A\n5.1 1").is_none() && chosen("5.1 1 1").is_none());
    }

    #[test]
    fn the_file_holds_together() {
        let t = tube(1200, 16);
        let parts = cut(&t).heaps.len();
        let want = vec![vec![(5, 1, [2.0f32, 3.0]), (5, 4, [0.5, 1.0])]; parts];
        let (tables, longest, b) = record(&t, &want, 4, &|| false).unwrap();
        let w = |at: usize| u32_at(&b, at) as usize;
        let (levels, start, bytes, ranges, parts) = (w(4), w(8), w(12), u16::from_le_bytes([b[16], b[17]]) as usize, u16::from_le_bytes([b[18], b[19]]) as usize);
        assert_eq!((w(0), tables), (t.points.len(), 64 + 24 * ranges + 48 * parts + 20 * levels));
        assert!(parts > 1 && start >= tables && b.len() >= start + bytes && longest <= bytes);
        // the parts have all of the triangles between them
        let row = |k: usize| 64 + 24 * ranges + 48 * k;
        assert_eq!((0..parts).map(|k| w(row(k) + 28)).sum::<usize>(), t.lists[0].len());
        for k in 0..levels {
            let l = 64 + 24 * ranges + 48 * parts + 20 * k;
            let (count, at, coded) = (w(l + 8), w(l + 12), w(l + 16) >> 8);
            assert!(count % 3 == 0 && at + coded <= bytes && b[start + at] == 0xE1);
        }
        // the same bytes again, however many work on it
        assert!(record(&t, &want, 1, &|| false).unwrap().2 == b);
        // a choice made for another cut is not taken
        assert!(record(&t, &want[1..], 1, &|| false).is_none());
        assert_eq!(levels, 2 * parts);
    }
}
