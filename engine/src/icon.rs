//! The icon for the HOME menu, made from the game's own pictures in the dump: the title's name, the hero as the menus show him, the full moon behind him.

use crate::exact::{exp, hypot, pow, sin};
use crate::paks::Paks;
use crate::{Fail, Res, u32_at, u64_at};

pub const SIDE: usize = 1024;
/// The largest icon the console takes, in bytes.
const MOST: usize = 0x20000;

/// Whether a file is an icon as the console wants it.
pub fn fits(b: &[u8]) -> bool {
    let mut at = 2;
    while b.starts_with(&[0xFF, 0xD8]) && b.len() <= MOST && at + 9 < b.len() && b[at] == 0xFF {
        if matches!(b[at + 1], 0xC0..=0xC2) {
            return b[at + 5..at + 9] == [1, 0, 1, 0];
        }
        at += 2 + u16::from_be_bytes([b[at + 2], b[at + 3]]) as usize;
    }
    false
}

/// Red, green, blue, opacity, 0 to 1, not multiplied.
pub struct Pic {
    pub w: usize,
    pub h: usize,
    pub px: Vec<[f32; 4]>,
}

impl Pic {
    fn flat(w: usize, h: usize, c: [f32; 4]) -> Self {
        Self { w, h, px: vec![c; w * h] }
    }

    fn cut(&self, x0: usize, y0: usize, x1: usize, y1: usize) -> Pic {
        Pic { w: x1 - x0, h: y1 - y0, px: (y0..y1).flat_map(|y| self.px[y * self.w + x0..y * self.w + x1].iter().copied()).collect() }
    }

    /// Another size, Lanczos with three lobes, colours weighted by their opacity.
    fn size(&self, w: usize, h: usize) -> Pic {
        let lob = |x: f32| if x.abs() < 1e-6 { 1.0 } else if x.abs() >= 3.0 { 0.0 } else { let p = std::f32::consts::PI * x; 3.0 * sin(p) * sin(p / 3.0) / (p * p) };
        let steps = |from: usize, to: usize| -> Vec<(usize, Vec<f32>)> {
            let k = from as f32 / to as f32;
            let r = 3.0 * k.max(1.0);
            (0..to)
                .map(|i| {
                    let c = (i as f32 + 0.5) * k;
                    let (a, b) = (((c - r).floor().max(0.0)) as usize, ((c + r).ceil() as usize).min(from));
                    let mut v: Vec<f32> = (a..b).map(|j| lob((j as f32 + 0.5 - c) / k.max(1.0))).collect();
                    let s: f32 = v.iter().sum();
                    v.iter_mut().for_each(|x| *x /= s);
                    (a, v)
                })
                .collect()
        };
        let (sx, sy) = (steps(self.w, w), steps(self.h, h));
        let mut mid = vec![[0f32; 4]; w * self.h];
        for y in 0..self.h {
            let row = &self.px[y * self.w..(y + 1) * self.w];
            for (x, (a, v)) in sx.iter().enumerate() {
                let mut c = [0f32; 4];
                for (p, k) in row[*a..].iter().zip(v) {
                    for i in 0..3 {
                        c[i] += p[i] * p[3] * k;
                    }
                    c[3] += p[3] * k;
                }
                mid[y * w + x] = c;
            }
        }
        let mut px = vec![[0f32; 4]; w * h];
        for (y, (a, v)) in sy.iter().enumerate() {
            for x in 0..w {
                let mut c = [0f32; 4];
                for (j, k) in v.iter().enumerate() {
                    let p = mid[(a + j) * w + x];
                    for i in 0..4 {
                        c[i] += p[i] * k;
                    }
                }
                let o = c[3].clamp(0.0, 1.0);
                px[y * w + x] = if o > 1e-4 { [(c[0] / c[3]).clamp(0.0, 1.0), (c[1] / c[3]).clamp(0.0, 1.0), (c[2] / c[3]).clamp(0.0, 1.0), o] } else { [0.0; 4] };
            }
        }
        Pic { w, h, px }
    }

    fn wide(&self, w: usize) -> Pic {
        self.size(w, (self.h as f32 * w as f32 / self.w as f32).round() as usize)
    }

    /// Lays another picture over this one with its corner at (x, y).
    fn lay(&mut self, o: &Pic, x: i32, y: i32) {
        for v in 0..o.h as i32 {
            for u in 0..o.w as i32 {
                let (a, b) = (x + u, y + v);
                if a >= 0 && b >= 0 && a < self.w as i32 && b < self.h as i32 {
                    over(&mut self.px[b as usize * self.w + a as usize], o.px[v as usize * o.w + u as usize]);
                }
            }
        }
    }

    /// The parts of the picture that are there, by their opacity.
    fn bounds(&self) -> (usize, usize, usize, usize) {
        let (mut x0, mut y0, mut x1, mut y1) = (self.w, self.h, 0, 0);
        for (i, p) in self.px.iter().enumerate() {
            if p[3] > 40.0 / 255.0 {
                let (x, y) = (i % self.w, i / self.w);
                (x0, y0, x1, y1) = (x0.min(x), y0.min(y), x1.max(x + 1), y1.max(y + 1));
            }
        }
        (x0, y0, x1.max(x0 + 1), y1.max(y0 + 1))
    }

    pub fn bytes(&self) -> Vec<u8> {
        self.px.iter().flat_map(|p| [p[0], p[1], p[2]]).map(|v| (v.clamp(0.0, 1.0) * 255.0 + 0.5) as u8).collect()
    }

    pub fn from_rgb(w: usize, h: usize, rgb: &[u8]) -> Self {
        Self { w, h, px: rgb.chunks_exact(3).map(|p| [p[0] as f32 / 255.0, p[1] as f32 / 255.0, p[2] as f32 / 255.0, 1.0]).collect() }
    }

    /// As the console wants it: 256 pixels square, JPEG, no larger than it takes.
    pub fn jpeg(&self) -> Res<Vec<u8>> {
        let small = self.size(256, 256).bytes();
        for quality in [95, 88, 78, 60] {
            let mut out = Vec::new();
            let mut e = jpeg_encoder::Encoder::new(&mut out, quality);
            e.set_sampling_factor(jpeg_encoder::SamplingFactor::F_1_1);
            e.encode(&small, 256, 256, jpeg_encoder::ColorType::Rgb).map_err(|e| Fail::damaged(&e.to_string()))?;
            if out.len() <= MOST {
                return Ok(out);
            }
        }
        Err(Fail::damaged("the icon"))
    }
}

fn over(d: &mut [f32; 4], s: [f32; 4]) {
    let a = s[3] + d[3] * (1.0 - s[3]);
    if a > 0.0 {
        for i in 0..3 {
            d[i] = (s[i] * s[3] + d[i] * d[3] * (1.0 - s[3])) / a;
        }
    }
    d[3] = a;
}

/// A picture of the game: its largest level, unpacked. This game stores them row by row.
pub fn texture(p: &Paks, path: &str) -> Res<Pic> {
    let (b, k, i) = p.asset(path)?;
    let bad = || Fail::damaged(&format!("{path}: not a picture as expected"));
    let at = (12..b.len().saturating_sub(64))
        .find(|&o| b[o + 4..].starts_with(b"PF_") && {
            let n = u32_at(&b, o) as usize;
            (6..20).contains(&n) && b.get(o + 3 + n) == Some(&0) && (1..=8192).contains(&u32_at(&b, o - 12)) && (1..=8192).contains(&u32_at(&b, o - 8))
        })
        .ok_or_else(bad)?;
    let (w, h, n) = (u32_at(&b, at - 12) as usize, u32_at(&b, at - 8) as usize, u32_at(&b, at) as usize);
    let format = std::str::from_utf8(&b[at + 4..at + 3 + n]).map_err(|_| bad())?.to_string();
    let o = at + 4 + n + 8;
    let flags = u32_at(&b, o + 4);
    let (size, from, head) = if flags & 0x2000 != 0 { (u64_at(&b, o + 16), u64_at(&b, o + 24), 32) } else { (u32_at(&b, o + 12) as u64, u64_at(&b, o + 16), 24) };
    let far = flags & 0x900 != 0;
    let raw = if far {
        let mut id = p.tocs[k].0.chunks[i].id;
        let mut got = None;
        for kind in 3..=5 {
            id[11] = kind;
            if let Some(&j) = p.tocs[k].0.index.get(&id) {
                got = Some(p.chunk(k, j)?);
                break;
            }
        }
        let c = got.ok_or_else(bad)?;
        c.get(from as usize..(from + size) as usize).map(|v| v.to_vec()).unwrap_or(c)
    } else {
        b.get(o + head..o + head + size as usize).ok_or_else(bad)?.to_vec()
    };
    let bytes = match format.as_str() {
        "PF_BC7" | "PF_DXT5" => 16,
        "PF_DXT1" => 8,
        _ => return Err(bad()),
    };
    if w % 4 != 0 || h % 4 != 0 || raw.len() < w / 4 * (h / 4) * bytes {
        return Err(bad());
    }
    let mut px = vec![[0f32; 4]; w * h];
    let mut out = [0u8; 64];
    for (n, c) in raw.chunks_exact(bytes).take(w / 4 * (h / 4)).enumerate() {
        match bytes {
            8 => bcdec_rs::bc1(c, &mut out, 16),
            _ if format == "PF_BC7" => bcdec_rs::bc7(c, &mut out, 16),
            _ => bcdec_rs::bc3(c, &mut out, 16),
        }
        let (x, y) = (n % (w / 4) * 4, n / (w / 4) * 4);
        for v in 0..4 {
            for u in 0..4 {
                let s = &out[(v * 4 + u) * 4..];
                px[(y + v) * w + x + u] = [s[0] as f32 / 255.0, s[1] as f32 / 255.0, s[2] as f32 / 255.0, s[3] as f32 / 255.0];
            }
        }
    }
    Ok(Pic { w, h, px })
}

/// The moon's middle and radius in parts of the icon: the window's empty circle is the same one.
pub const MOON: (f32, f32, f32) = (0.5, 0.455, 0.44);

fn moon(p: &Pic, side: usize) -> Pic {
    let s = p.size(side, side);
    let (light, dark) = ([236.0 / 255.0, 247.0 / 255.0, 1.0], 0.62);
    let half = side as f32 / 2.0;
    let px = s
        .px
        .iter()
        .enumerate()
        .map(|(i, c)| {
            let v = c[0] * 0.299 + c[1] * 0.587 + c[2] * 0.114;
            let v = dark + (1.0 - dark) * pow(((v - 0.2) / 0.62).clamp(0.0, 1.0), 0.9);
            let (x, y) = ((i % side) as f32 - half + 0.5, (i / side) as f32 - half + 0.5);
            let edge = ((side as f32 * 0.452 - hypot(x, y)) / (side as f32 * 0.004)).clamp(0.0, 1.0);
            [light[0] * v, light[1] * v, light[2] * v, edge]
        })
        .collect();
    Pic { w: side, h: side, px }
}

/// The game's blue, `w` by `h`, the moon at (cx, cy) with the radius r and its light on it.
fn sky(disc: &Pic, w: usize, h: usize, (cx, cy, r): (f32, f32, f32)) -> Pic {
    let (top, bottom) = ([0.0, 18.0, 214.0], [0.0, 132.0, 255.0]);
    let mut out = Pic::flat(w, h, [0.0, 0.0, 0.0, 1.0]);
    for y in 0..h {
        let t = pow(y as f32 / (h - 1) as f32, 1.2);
        for x in 0..w {
            let d = hypot(x as f32 + 0.5 - cx, y as f32 + 0.5 - cy) - r;
            // the light around the disc, fading as a blur would
            let g = 0.5 * 0.5 * (1.0 - erf(d / (46.0 * std::f32::consts::SQRT_2)));
            let c = [0, 1, 2].map(|i| (top[i] + (bottom[i] - top[i]) * t) / 255.0);
            let l = [150.0 / 255.0, 215.0 / 255.0, 1.0];
            out.px[y * w + x] = [c[0] + (l[0] - c[0]) * g, c[1] + (l[1] - c[1]) * g, c[2] + (l[2] - c[2]) * g, 1.0];
        }
    }
    out.lay(disc, (cx - disc.w as f32 / 2.0).round() as i32, (cy - disc.h as f32 / 2.0).round() as i32);
    out
}

fn erf(x: f32) -> f32 {
    let t = 1.0 / (1.0 + 0.3275911 * x.abs());
    let y = 1.0 - (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t * exp(-x * x);
    y.copysign(x)
}

const UI: &str = "xrd777/Content/xrd777/";

fn art(p: &Paks, s: &str) -> Res<Pic> {
    texture(p, &format!("{UI}{s}.uasset"))
}

fn hero(p: &Paks) -> Res<Pic> {
    Ok(art(p, "UI/Camp/Status/Textures/T_UI_Camp_Status_Character_0001")?.cut(470, 600, 1700, 1830))
}

/// The title's name without what floats above it.
fn name(p: &Paks) -> Res<Pic> {
    let logo = art(p, "Field/Resource/TitleBG/T_UI_Title_Logo")?.cut(330, 0, 1730, 960);
    let (x0, y0, x1, y1) = logo.bounds();
    let logo = logo.cut(x0, y0, x1, y1);
    Ok(logo.cut(0, (logo.h as f32 * 0.585).round() as usize, logo.w, logo.h))
}

fn disc(p: &Paks, r: f32) -> Res<Pic> {
    Ok(moon(&art(p, "Field/Resource/TitleBG/T_Title_SkyMoon")?, (2.0 * r / 0.904).round() as usize))
}

/// The blue across the foot, a white line along its upper edge, which goes from `y` up by `rise`.
fn foot(o: &mut Pic, y: f32, rise: f32) {
    for x in 0..o.w {
        let edge = y - rise * (x as f32 + 0.5) / o.w as f32;
        for v in (y - rise) as usize - 25..o.h {
            let below = |e: f32| (v as f32 + 1.0 - e).clamp(0.0, 1.0);
            let p = &mut o.px[v * o.w + x];
            over(p, [1.0, 1.0, 1.0, below(edge - 9.0)]);
            over(p, [0.0, 20.0 / 255.0, 210.0 / 255.0, below(edge)]);
        }
    }
}

/// The hero before the moon, the title's name below him.
pub fn icon(p: &Paks) -> Res<Pic> {
    let n = SIDE;
    let at = (MOON.0 * n as f32, MOON.1 * n as f32, MOON.2 * n as f32);
    let mut o = sky(&disc(p, at.2)?, n, n, at);
    let h = hero(p)?.wide(880);
    o.lay(&h, 100, n as i32 - h.h as i32 - 150);
    foot(&mut o, 765.0, 60.0);
    let words = name(p)?.wide(770);
    o.lay(&words, (n - words.w) as i32 / 2 + 4, 772);
    Ok(o)
}

/// What the card in the window holds: the hero and the title's name, each on nothing, with room about the name for its blur.
pub fn inside(p: &Paks) -> Res<[Pic; 2]> {
    let words = name(p)?.size(1024, 263);
    let mut o = Pic::flat(1434, 526, [0.0; 4]);
    o.lay(&words, 205, 131);
    Ok([hero(p)?.wide(1024), o])
}

#[cfg(test)]
mod tests {
    use super::*;
    use sha2::{Digest, Sha256};

    /// The icon lies in the title, whose checksum is known.
    #[test]
    fn the_same_on_every_computer() {
        let rgb: Vec<u8> = (0..700u32 * 500).flat_map(|i| [(i % 700 / 3) as u8, (i / 700 * i % 239) as u8, (i.wrapping_mul(2_654_435_761) >> 25) as u8]).collect();
        let j = Pic::from_rgb(700, 500, &rgb).jpeg().unwrap();
        assert_eq!((fits(&j), j.len(), format!("{:x?}", &Sha256::digest(&j)[..8])), (true, 85341, "[51, 95, e5, 4c, 19, 28, d9, 43]".into()));
    }
}
