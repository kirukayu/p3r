//! Pictures that a mod has left unpacked, four bytes a point: they go to the console as the game's own do (BC7, one byte a point, with nothing to see of it).
//! The console has a quarter of a PC's memory. And what hangs in the world gets the smaller ones of itself that the game's own have: seen from afar one
//! without them flickers, and costs time.

use super::package;

unsafe extern "C" {
    fn bc7_ready();
    fn bc7_blocks(from: *const u8, to: *mut u8, n: usize);
}

/// A package as it goes to the console.
pub fn slim(stem: &str, b: Vec<u8>) -> Vec<u8> {
    let low = stem.to_ascii_lowercase();
    let mut way = low.split('/');
    let world = way.next() == Some("costumes") || way.next().is_some_and(|w| ["characters", "field", "props"].contains(&w));
    let make = |w: usize, h: usize, d: &[u8], colours: bool| {
        // the smallest are as well off as they are
        (w * h >= 64 * 64).then(|| ("PF_BC7", packed(w, h, d, world, colours)))
    };
    if b.len() < 4 * 64 * 64 { b } else { package::picture(&b, &make).unwrap_or(b) }
}

fn packed(w: usize, h: usize, d: &[u8], smaller: bool, colours: bool) -> Vec<(usize, usize, Vec<u8>)> {
    let mut out = vec![(w, h, bc7(w, h, &|x, y| d[4 * (y * w + x)..][..4].try_into().unwrap()))];
    if !smaller {
        return out;
    }
    // light adds up, and the numbers in a picture of colours are not light
    let light: Vec<f32> = (0..256).map(|i| i as f32 / 255.0).map(|v| if !colours { v } else if v <= 0.04045 { v / 12.92 } else { ((v + 0.055) / 1.055).powf(2.4) }).collect();
    let back = |v: f32| ((if !colours { v } else if v <= 0.0031308 { v * 12.92 } else { 1.055 * v.powf(1.0 / 2.4) - 0.055 }) * 255.0 + 0.5) as u8;
    let first = |x: usize, y: usize| -> [f32; 4] {
        let p = &d[4 * (y * w + x)..][..4];
        [light[p[0] as usize], light[p[1] as usize], light[p[2] as usize], p[3] as f32 / 255.0]
    };
    let mut last = half(w, h, &first);
    loop {
        let (w, h, all) = &last;
        out.push((*w, *h, bc7(*w, *h, &|x, y| {
            let p = all[y * w + x];
            [back(p[0]), back(p[1]), back(p[2]), (p[3] * 255.0 + 0.5) as u8]
        })));
        if *w == 1 && *h == 1 {
            return out;
        }
        last = half(*w, *h, &|x, y| all[y * w + x]);
    }
}

type Points = Vec<[f32; 4]>;

/// Half as large, each point the mean of what it covers: two and two, or where a side is odd a little more.
fn half(w: usize, h: usize, at: &dyn Fn(usize, usize) -> [f32; 4]) -> (usize, usize, Points) {
    let (w2, h2) = ((w / 2).max(1), (h / 2).max(1));
    // for every new point the old ones it covers, and how much of each
    let cover = |n: usize, m: usize| -> Vec<Vec<(usize, f32)>> {
        let r = n as f32 / m as f32;
        (0..m)
            .map(|i| {
                let (a, b) = (i as f32 * r, (i + 1) as f32 * r);
                (a as usize..(b.ceil() as usize).min(n)).map(|k| (k, (b.min(k as f32 + 1.0) - a.max(k as f32)) / r)).filter(|c| c.1 > 1e-4).collect()
            })
            .collect()
    };
    let (cx, cy) = (cover(w, w2), cover(h, h2));
    let mut out = Vec::with_capacity(w2 * h2);
    for ys in &cy {
        for xs in &cx {
            let mut s = [0.0f32; 4];
            for (y, a) in ys {
                for (x, b) in xs {
                    let p = at(*x, *y);
                    (0..4).for_each(|k| s[k] += p[k] * a * b);
                }
            }
            out.push(s.map(|v| v.clamp(0.0, 1.0)));
        }
    }
    (w2, h2, out)
}

/// The points come as blue, green, red, alpha.
fn bc7(w: usize, h: usize, at: &dyn Fn(usize, usize) -> [u8; 4]) -> Vec<u8> {
    static ONCE: std::sync::Once = std::sync::Once::new();
    ONCE.call_once(|| unsafe { bc7_ready() });
    let (across, down) = (w.div_ceil(4), h.div_ceil(4));
    let mut out = vec![0u8; 16 * across * down];
    let mut row = vec![0u8; 64 * across];
    for (y, to) in out.chunks_mut(16 * across).enumerate() {
        for x in 0..across {
            for k in 0..16 {
                let p = at((4 * x + k % 4).min(w - 1), (4 * y + k / 4).min(h - 1));
                row[64 * x + 4 * k..][..4].copy_from_slice(&[p[2], p[1], p[0], p[3]]);
            }
        }
        // SAFETY: as many blocks as both rows have room for.
        unsafe { bc7_blocks(row.as_ptr(), to.as_mut_ptr(), across) };
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    /// How far a packed picture is from the one it was made of, as the mean of the squares.
    fn off(w: usize, h: usize, d: &[u8], z: &[u8]) -> f64 {
        let mut sum = 0.0;
        for (i, b) in z.chunks(16).enumerate() {
            let mut p = [0u8; 64];
            bcdec_rs::bc7(b, &mut p, 16);
            let (x, y) = (i % w.div_ceil(4) * 4, i / w.div_ceil(4) * 4);
            for k in 0..16 {
                let (x, y) = (x + k % 4, y + k / 4);
                if x < w && y < h {
                    let (a, b) = (&d[4 * (y * w + x)..][..4], &p[4 * k..][..4]);
                    sum += [(a[0], b[2]), (a[1], b[1]), (a[2], b[0]), (a[3], b[3])].iter().map(|(a, b)| (*a as f64 - *b as f64).powi(2)).sum::<f64>();
                }
            }
        }
        sum / (4 * w * h) as f64
    }

    #[test]
    fn a_picture_stays_what_it_is() {
        let (w, h) = (131, 77);
        let d: Vec<u8> = (0..w * h).flat_map(|i| [(i % w) as u8, (i / w * 3) as u8, ((i % w) * (i / w) / 40) as u8, 255 - (i % w) as u8 / 2]).collect();
        let all = packed(w, h, &d, true, true);
        assert_eq!(all.iter().map(|p| (p.0, p.1)).collect::<Vec<_>>(), [(131, 77), (65, 38), (32, 19), (16, 9), (8, 4), (4, 2), (2, 1), (1, 1)]);
        assert!(all.iter().all(|p| p.2.len() == p.0.div_ceil(4) * p.1.div_ceil(4) * 16));
        assert!(off(w, h, &d, &all[0].2) < 6.0, "{}", off(w, h, &d, &all[0].2));
        assert_eq!(packed(w, h, &d, false, true).len(), 1);
        // one colour stays that colour in every size, whether it is light or not
        for colours in [true, false] {
            let d: Vec<u8> = [90u8, 160, 30, 255].repeat(100 * 50);
            for (w, h, z) in packed(100, 50, &d, true, colours) {
                assert!(off(w, h, &d[..4 * w * h], &z) < 1.5, "{w} {h} {}", off(w, h, &d[..4 * w * h], &z));
            }
        }
    }
}
