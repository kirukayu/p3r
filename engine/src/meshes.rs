//! Shorter lists of triangles for the shadows of the game's characters. A shadow needs the outline, not the folds: a list that leaves out what
//! is smaller than 4 or 8 millimetres casts the same one and costs a third. The points stay the game's own; only which of them are joined changes.

use std::collections::{BTreeMap, HashMap};
use std::sync::Mutex;
use std::sync::atomic::{AtomicUsize, Ordering};

use sha2::{Digest, Sha256};

use crate::paks::{Paks, Wanted};
use crate::{Fail, Kind, Res, u32_at};

unsafe extern "C" {
    #[allow(clippy::too_many_arguments)]
    fn meshopt_simplifyWithAttributes(
        out: *mut u32, indices: *const u32, index_count: usize, positions: *const f32, vertex_count: usize, positions_stride: usize, attributes: *const f32, attributes_stride: usize, weights: *const f32,
        attribute_count: usize, lock: *const u8, target: usize, error: f32, options: u32, result_error: *mut f32,
    ) -> usize;
    fn meshopt_optimizeVertexCache(out: *mut u32, indices: *const u32, index_count: usize, vertex_count: usize);
}

/// One detail level of a character: its triangles, its points, and the parts it is drawn in (first index, triangles).
struct Level {
    indices: Vec<u32>,
    wide: bool,
    points: Vec<[f32; 3]>,
    parts: Vec<(usize, usize)>,
    end: usize,
}

fn find(b: &[u8], what: &[u8], from: usize, to: usize) -> Option<usize> {
    let to = to.min(b.len());
    if from >= to {
        return None;
    }
    memchr::memmem::find(&b[from..to], what).map(|p| p + from)
}

/// The last place that begins at `from` or later and ends at `to` or before.
fn find_back(b: &[u8], what: &[u8], from: usize, to: usize) -> Option<usize> {
    let to = to.min(b.len());
    if from >= to {
        return None;
    }
    memchr::memmem::rfind(&b[from..to], what).map(|p| p + from)
}

/// The engine writes a level as a table of parts, some lists, the indices and right behind them the points. Both blocks name their own sizes.
fn levels(b: &[u8]) -> Vec<Level> {
    let (mut out, mut at): (Vec<Level>, usize) = (Vec::new(), 0);
    while let Some(p) = find(b, &[12, 0, 0, 0], at, b.len()) {
        at = p;
        if at + 16 > b.len() {
            break;
        }
        let (v, e, c) = (u32_at(b, at + 4) as usize, u32_at(b, at + 8), u32_at(b, at + 12) as usize);
        if e != 12 || v != c || !(3..1 << 20).contains(&v) || at + 16 + 12 * v > b.len() {
            at += 1;
            continue;
        }
        let points: Vec<[f32; 3]> = b[at + 16..at + 16 + 12 * v].chunks_exact(12).map(|c| [0, 4, 8].map(|o| f32::from_le_bytes(c[o..o + 4].try_into().unwrap()))).collect();
        if points.iter().flatten().any(|x| !x.is_finite() || x.abs() > 1e5) {
            at += 1;
            continue;
        }
        let mut found = None;
        'search: for gap in [2usize, 0, 4, 6, 8] {
            let Some(end) = at.checked_sub(gap) else { continue };
            for size in [2usize, 4] {
                let low = end.saturating_sub(9 + size * 1_800_000);
                let h = [size as u8, size as u8, 0, 0, 0];
                let mut q = find_back(b, &h, low, end);
                for _ in 0..200 {
                    let Some(k) = q else { break };
                    if k + 9 <= b.len() {
                        let n = u32_at(b, k + 5) as i32;
                        if n > 0 && n % 3 == 0 && k + 9 + size * n as usize == end {
                            found = Some((k, n as usize, size));
                            break 'search;
                        }
                    }
                    q = find_back(b, &h, low, k + 4);
                }
            }
        }
        let Some((q, n, size)) = found else {
            at += 4;
            continue;
        };
        let raw = &b[q + 9..q + 9 + size * n];
        let indices: Vec<u32> = if size == 2 { raw.chunks_exact(2).map(|c| u16::from_le_bytes([c[0], c[1]]) as u32).collect() } else { raw.chunks_exact(4).map(|c| u32_at(c, 0)).collect() };
        if indices.iter().any(|&i| i as usize >= v) {
            at += 4;
            continue;
        }
        let parts = parts(b, out.last().map_or(0, |l| l.end), q, n);
        let end = at + 16 + 12 * v;
        out.push(Level { indices, wide: size == 4, points, parts, end });
        at = end;
    }
    out
}

/// The chain of parts that adds up to n: each begins where the one before ends. A wrong turn is taken back.
fn parts(b: &[u8], start: usize, stop: usize, n: usize) -> Vec<(usize, usize)> {
    let (mut first, mut got, mut from, mut at): (usize, Vec<(usize, usize)>, Vec<usize>, usize) = (0, Vec::new(), Vec::new(), start);
    while first < n {
        let mut q = at;
        let t = loop {
            match find(b, &(first as u32).to_le_bytes(), q, stop) {
                Some(k) => {
                    q = k;
                    if q + 12 <= b.len() {
                        let (t, flag) = (u32_at(b, q + 4) as usize, u32_at(b, q + 8));
                        if t > 0 && t <= (n - first) / 3 && flag <= 1 {
                            break t;
                        }
                    }
                    q += 1;
                }
                None => {
                    let Some((f, _)) = got.pop() else { return Vec::new() };
                    q = from.pop().unwrap() + 1;
                    first = f;
                }
            }
        };
        got.push((first, t));
        from.push(q);
        (first, at) = (first + 3 * t, q + 8);
    }
    got
}

fn simplify(points: &[[f32; 3]], indices: &[u32], target: usize, error: f32, options: u32) -> Vec<u32> {
    let none = vec![0f32; points.len() * 5];
    let (weights, mut out, mut e) = ([0f32; 5], vec![0u32; indices.len()], 0f32);
    // SAFETY: every length is that of the slice beside it, and every index lies inside the points (`levels` checked them).
    let n = unsafe {
        meshopt_simplifyWithAttributes(
            out.as_mut_ptr(), indices.as_ptr(), indices.len(), points.as_ptr().cast(), points.len(), 12, none.as_ptr(), 20, weights.as_ptr(), 5, std::ptr::null(), target, error, options, &mut e,
        )
    };
    out.truncate(n);
    out
}

struct List {
    count: u32,
    /// Four of the original's indices, to know it by.
    check: [(u32, u16); 4],
    data: Vec<u8>,
}

type Lists = BTreeMap<(u64, u8), List>;

/// The same triangles may stand in several files, over other points. The first file by name decides, whichever thread comes first.
fn lists_of(b: &[u8], file: usize, seen: &Mutex<HashMap<u64, u64>>, out: &Mutex<Lists>) {
    const PRUNE: u32 = 8;
    let mut turn = (file as u64) << 32;
    for l in levels(b) {
        for &(first, t) in &l.parts {
            turn += 1;
            let Some(w) = l.indices.get(first..first + 3 * t).filter(|_| t >= 100 && !l.wide) else { continue };
            let bytes: Vec<u8> = w.iter().flat_map(|&i| (i as u16).to_le_bytes()).collect();
            let key = u64::from_be_bytes(Sha256::digest(&bytes)[..8].try_into().unwrap());
            {
                let mut s = seen.lock().unwrap();
                let first = s.entry(key).or_insert(u64::MAX);
                if *first <= turn {
                    continue;
                }
                *first = turn;
            }
            let mut made = Vec::new();
            let mut used: Vec<u32> = w.to_vec();
            used.sort_unstable();
            used.dedup();
            let i: Vec<u32> = w.iter().map(|v| used.binary_search(v).unwrap() as u32).collect();
            let p: Vec<[f32; 3]> = used.iter().map(|&u| l.points[u as usize]).collect();
            let span = |k: usize| p.iter().map(|v| v[k]).fold(f32::NEG_INFINITY, f32::max) - p.iter().map(|v| v[k]).fold(f32::INFINITY, f32::min);
            let size = span(0).max(span(1)).max(span(2)) as f64;
            for (level, cm) in [(0u8, 0.4f64), (1, 0.8)] {
                let mut j = simplify(&p, &i, 0, (cm / size.max(1e-3)).min(1.0) as f32, PRUNE);
                if j.len() < 3 {
                    j = simplify(&p, &i, 12, 1.0, 0);
                }
                if j.len() < 3 || j.len() > i.len() * 2 / 3 {
                    continue;
                }
                let mut o = vec![0u32; j.len()];
                // SAFETY: as above.
                unsafe { meshopt_optimizeVertexCache(o.as_mut_ptr(), j.as_ptr(), j.len(), p.len()) };
                let at = [0, w.len() / 3, w.len() / 2, w.len() - 1];
                let list = List { count: w.len() as u32, check: at.map(|k| (k as u32, w[k] as u16)), data: o.iter().flat_map(|&v| (used[v as usize] as u16).to_le_bytes()).collect() };
                made.push(((key, level), list));
            }
            let (s, mut o) = (seen.lock().unwrap(), out.lock().unwrap());
            if s[&key] == turn {
                for level in 0..2 {
                    o.remove(&(key, level));
                }
                o.extend(made);
            }
        }
    }
}

/// The packages of everybody's models.
fn models(p: &Paks) -> Vec<&String> {
    let mut names: Vec<&String> = p.names.keys().filter(|n| n.contains("/SK_") && n.contains("/Characters/") && n.ends_with(".uasset")).collect();
    names.sort();
    names
}

/// What `build` will read of the archives.
pub fn want(p: &Paks, w: &mut Wanted) {
    models(p).iter().for_each(|n| p.want(w, n));
}

/// The file the runtime reads its lists from. `more` are lists of the same make that came from the console (the crowd's): the port's own.
pub fn build(p: &Paks, more: &[u8], threads: usize, tell: &(dyn Fn(usize, usize) -> bool + Sync)) -> Res<Vec<u8>> {
    let names = models(p);
    let (seen, out, next, fail) = (Mutex::default(), Mutex::<Lists>::default(), AtomicUsize::new(0), Mutex::new(None::<Fail>));
    std::thread::scope(|s| {
        for _ in 0..threads {
            s.spawn(|| {
                loop {
                    let i = next.fetch_add(1, Ordering::Relaxed);
                    let Some(n) = names.get(i) else { break };
                    if fail.lock().unwrap().is_some() {
                        break;
                    }
                    match p.asset(n) {
                        Ok((b, _, _)) => lists_of(&b, i, &seen, &out),
                        Err(e) => *fail.lock().unwrap() = Some(e),
                    }
                    if !tell(i + 1, names.len()) {
                        fail.lock().unwrap().get_or_insert(Fail::new(Kind::Stopped, "while the models were made"));
                    }
                }
            });
        }
    });
    if let Some(e) = fail.into_inner().unwrap() {
        return Err(e);
    }
    pack(out.into_inner().unwrap(), more)
}

/// "O2NIL002": the lists' table sorted by mark and level, then their indices.
fn pack(lists: Lists, more: &[u8]) -> Res<Vec<u8>> {
    let mut data: Vec<u8> = Vec::new();
    let mut rows: BTreeMap<(u64, u8), Vec<u8>> = BTreeMap::new();
    for ((key, level), l) in &lists {
        let mut e = key.to_le_bytes().to_vec();
        for v in [l.count, *level as u32, l.data.len() as u32 / 2, data.len() as u32] {
            e.extend(v.to_le_bytes());
        }
        e.extend(l.check.iter().flat_map(|c| c.0.to_le_bytes()));
        e.extend(l.check.iter().flat_map(|c| c.1.to_le_bytes()));
        data.extend(&l.data);
        rows.insert((*key, *level), e);
    }
    if !more.is_empty() {
        let bad = || Fail::damaged("the port's own lists do not hold together");
        if more.len() < 16 || &more[..8] != b"O2NIL002" {
            return Err(bad());
        }
        let n = u32_at(more, 8) as usize;
        let base = 16 + 48 * n;
        for k in 0..n {
            let e = more.get(16 + 48 * k..64 + 48 * k).ok_or_else(bad)?;
            let id = (u64::from_le_bytes(e[..8].try_into().unwrap()), u32_at(e, 12) as u8);
            let (len, at) = (u32_at(e, 16) as usize * 2, u32_at(e, 20) as usize);
            if rows.contains_key(&id) {
                continue;
            }
            let mut e = e.to_vec();
            e[20..24].copy_from_slice(&(data.len() as u32).to_le_bytes());
            data.extend(more.get(base + at..base + at + len).ok_or_else(bad)?);
            rows.insert(id, e);
        }
    }
    let mut out = b"O2NIL002".to_vec();
    out.extend((rows.len() as u32).to_le_bytes());
    out.extend((data.len() as u32).to_le_bytes());
    out.extend(rows.into_values().flatten());
    out.extend(data);
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Lists for the shadows lie in the title, whose checksum is known: every computer has to make the same ones, whatever its processor.
    #[test]
    fn the_same_on_every_computer() {
        let (n, mut x) = (90u32, 1u32);
        let mut rough = || {
            x = x.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
            (x >> 16) as f32 / 65536.0
        };
        let points: Vec<[f32; 3]> = (0..n * n).map(|i| [(i % n) as f32 * 0.9 + rough() * 0.3, (i / n) as f32 * 1.1 + rough() * 0.3, crate::exact::sin(i as f32 * 0.013) * 6.0 + rough() * 0.8]).collect();
        let square = |i: u32| [i, i + 1, i + n, i + 1, i + n + 1, i + n];
        let indices: Vec<u32> = (0..n - 1).flat_map(|y| (0..n - 1).flat_map(move |x| square(y * n + x))).collect();
        let made: Vec<u8> = [0.004f32, 0.008, 0.03].iter().flat_map(|&e| simplify(&points, &indices, 0, e, 8)).flat_map(u32::to_le_bytes).collect();
        assert_eq!((made.len() / 12, format!("{:x?}", &Sha256::digest(&made)[..8])), (4573, "[7b, f6, 4e, a3, 9a, 97, 2f, cc]".into()));
    }
}
