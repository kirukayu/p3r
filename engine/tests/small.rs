//! The smaller game's two halves, tried on things made here: an archive laid down anew, and a film packed anew.

use std::io::{Cursor, Read};

use engine::archive::{Anew, Archive, FOOT, Fate, Plan};
use engine::films;
use sha1::{Digest, Sha1};

/// A number that looks like chance and is always the same.
struct Chance(u64);

impl Chance {
    fn next(&mut self) -> u64 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        self.0
    }
}

fn lists(b: &[u8]) -> Archive {
    let foot = &b[b.len() - FOOT..];
    let (first, locked) = Archive::foot(foot).unwrap();
    assert!(!locked);
    let cut = |at: u64, n: u64| &b[at as usize..(at + n) as usize];
    let list = cut(first.at, first.size);
    let [h, l] = Archive::more(list).unwrap();
    Archive::read(foot, list, cut(h.at, h.size), cut(l.at, l.size)).unwrap()
}

fn anew(a: &Archive, p: &Plan, old: &[u8], new: &[Vec<u8>]) -> Vec<u8> {
    let new: Vec<Vec<u8>> = new.to_vec();
    let mut out = Vec::new();
    Anew::new(a, p, old.len() as u64, Box::new(Cursor::new(old.to_vec())), Box::new(move |i| Ok(Box::new(Cursor::new(new[i].clone())) as _)), Box::new(|_| None)).read_to_end(&mut out).unwrap();
    out
}

#[test]
fn archives() {
    let mut c = Chance(7);
    let files: Vec<(String, Vec<u8>)> = (0..40).map(|i| (format!("x/{}/Stream/{}file{i}.awb", i % 3, if i % 4 == 0 { "en/" } else { "" }), (0..c.next() % 5000).map(|k| (k * 31 + i) as u8).collect())).collect();
    let old = engine::config::archive_of(&files);
    let a = lists(&old);
    assert_eq!(a.entries.len(), files.len());
    // nothing changed: every file is where it was and the same
    let same = a.plan(&vec![Fate::Stays; files.len()]);
    let b = anew(&a, &same, &old, &[]);
    assert_eq!(b.len() as u64, same.size);
    let bytes = |b: &[u8], a: &Archive, name: &str| a.entries.iter().find(|e| e.path == name).map(|e| b[e.at as usize + 53..][..e.size as usize].to_vec());
    for (n, d) in &files {
        assert_eq!(bytes(&b, &lists(&b), n).as_ref(), Some(d));
    }
    // some go, some get a new form
    let new: Vec<Vec<u8>> = (0..files.len()).map(|i| vec![i as u8 ^ 0x5A; i * 97 + 1]).collect();
    let fates: Vec<Fate> = (0..files.len()).map(|i| match i % 5 { 0 => Fate::Goes, 1 => Fate::New(new[i].len() as u64, Sha1::digest(&new[i]).into()), _ => Fate::Stays }).collect();
    let p = a.plan(&fates);
    let b = anew(&a, &p, &old, &new);
    assert_eq!(b.len() as u64, p.size);
    let l = lists(&b);
    for (i, e) in a.entries.iter().enumerate() {
        let want = match fates[i] { Fate::Goes => None, Fate::New(..) => Some(new[i].clone()), Fate::Stays => bytes(&old, &a, &e.path), Fate::Sounds(_) => unreachable!() };
        assert_eq!(bytes(&b, &l, &e.path), want, "{}", e.path);
        if let Some(x) = l.entries.iter().find(|x| x.path == e.path) {
            assert_eq!(b[x.at as usize + 28..x.at as usize + 48], Sha1::digest(&b[x.at as usize + 53..][..x.size as usize])[..]);
        }
    }
    // the old one cut short, or longer than it says
    for wrong in [&old[..old.len() - 1], &[&old[..], b"x"].concat()] {
        let mut out = Vec::new();
        assert!(Anew::new(&a, &p, old.len() as u64, Box::new(Cursor::new(wrong.to_vec())), Box::new({ let new = new.clone(); move |i| Ok(Box::new(Cursor::new(new[i].clone())) as _) }), Box::new(|_| None)).read_to_end(&mut out).is_err());
    }
}

/// A table as the films have them: names, kinds (s a text, else the bytes of a number), rows.
fn table(name: &str, columns: &[(&str, char)], rows: &[Vec<u64>]) -> Vec<u8> {
    let (mut text, mut heads, mut body) = (b"<NULL>\0".to_vec(), Vec::new(), Vec::new());
    let mut said = |s: &str| { let at = text.len() as u32; text.extend(s.bytes()); text.push(0); at };
    let own = said(name);
    for (n, k) in columns {
        heads.push(0x50 | match k { '2' => 2, '4' => 4, '8' => 6, _ => 10 });
        heads.extend(said(n).to_be_bytes());
    }
    for r in rows {
        for (v, (_, k)) in r.iter().zip(columns) {
            match k { '2' => body.extend((*v as u16).to_be_bytes()), '8' => body.extend(v.to_be_bytes()), _ => body.extend((*v as u32).to_be_bytes()) }
        }
    }
    let wide = if rows.is_empty() { 0 } else { body.len() / rows.len() };
    let (rows_at, text_at) = (24 + heads.len(), 24 + heads.len() + body.len());
    let mut t = b"@UTF".to_vec();
    for v in [(text_at + text.len()) as u32, rows_at as u32, text_at as u32, (text_at + text.len()) as u32, own] { t.extend(v.to_be_bytes()); }
    t.extend((columns.len() as u16).to_be_bytes());
    t.extend((wide as u16).to_be_bytes());
    t.extend((rows.len() as u32).to_be_bytes());
    [t, heads, body, text].concat()
}

fn part(what: &[u8; 4], kind: u8, time: u32, body: &[u8]) -> Vec<u8> {
    let size = (32 + body.len()).next_multiple_of(32);
    let pad = size - 32 - body.len();
    let mut b = what.to_vec();
    b.extend((size as u32 - 8).to_be_bytes());
    b.extend([0, 24]);
    b.extend((pad as u16).to_be_bytes());
    b.extend([0, 0, 0, kind]);
    b.extend(time.to_be_bytes());
    b.extend(2997u32.to_be_bytes());
    b.extend([0; 8]);
    b.extend(body);
    b.resize(size, 0);
    b
}

const W: usize = 192;
const H: usize = 112;

/// Something that moves, with a little noise over it.
fn pictures(n: usize, c: &mut Chance) -> Vec<u8> {
    let mut out = Vec::new();
    for t in 0..n {
        for y in 0..H { for x in 0..W { out.push((((x + 3 * t) * 2) ^ (y * 3)) as u8 / 2 + 40 + (c.next() % 12) as u8); } }
        for p in 0..2 { for y in 0..H / 2 { for x in 0..W / 2 { out.push((100 + p * 20 + (x + t) / 4 + y / 3) as u8); } } }
    }
    out
}

/// A film with sound: where its pictures stand for themselves, and its bytes.
fn film(pictures: &[Vec<u8>], keys: &[usize], c: &mut Chance) -> Vec<u8> {
    let sound: Vec<Vec<u8>> = (0..pictures.len()).map(|_| (0..c.next() % 900).map(|k| (k * 7) as u8).collect()).collect();
    let make = |places: &[u64], whole: u64| {
        let (sum, most) = (pictures.iter().map(Vec::len).sum::<usize>() as u64, pictures.iter().map(Vec::len).max().unwrap() as u64);
        let mut head = part(b"CRID", 1, 0, &table("CRIUSF_DIR_STREAM", &[("filename", 's'), ("filesize", '4'), ("minbuf", '4'), ("avbps", '4')], &[vec![0, whole, most + 5000, 7_000_000], vec![0, sum, most, 6_000_000], vec![0, 77, 78, 79]]));
        head.extend(part(b"@SFV", 1, 0, &table("VIDEO_HDRINFO", &[("mpeg_codec", '2'), ("total_frames", '4'), ("framerate_n", '4'), ("framerate_d", '4'), ("ixsize", '4')], &[vec![5, pictures.len() as u64, 29970, 1000, most + 32]])));
        head.extend(part(b"@SFV", 2, 0, b"#HEADER END     ===============\0"));
        head.extend(part(b"@SFV", 3, 0, &table("VIDEO_SEEKINFO", &[("ofs_byte", '8'), ("ofs_frmid", '4'), ("num_skip", '2')], &keys.iter().zip(places).map(|(k, p)| vec![*p, *k as u64, 0]).collect::<Vec<_>>())));
        head
    };
    let (mut body, mut places) = (Vec::new(), Vec::new());
    let first = make(&vec![0; keys.len()], 0).len();
    for (i, p) in pictures.iter().enumerate() {
        if keys.contains(&i) { places.push((first + body.len()) as u64); }
        body.extend(part(b"@SFV", 0, i as u32 * 100, p));
        body.extend(part(b"@SFA", 0, i as u32 * 100, &sound[i]));
    }
    body.extend(part(b"@SFV", 2, 0, b"#CONTENTS END   ===============\0"));
    let whole = (first + body.len()) as u64;
    [make(&places, whole), body].concat()
}

/// The parts of a film: what, kind, time, the thing itself.
fn parts(b: &[u8]) -> Vec<(usize, [u8; 4], u8, u32, Vec<u8>)> {
    let (mut at, mut out) = (0, Vec::new());
    while at < b.len() {
        let w = |k: usize| u32::from_be_bytes(b[at + k..at + k + 4].try_into().unwrap());
        let (size, pad) = (w(4) as usize + 8, u16::from_be_bytes([b[at + 10], b[at + 11]]) as usize);
        assert_eq!(size % 32, 0);
        out.push((at, b[at..at + 4].try_into().unwrap(), b[at + 15], w(16), b[at + 32..at + size - pad].to_vec()));
        at += size;
    }
    assert_eq!(at, b.len());
    out
}

#[test]
fn a_film() {
    let mut c = Chance(99);
    let keys = [0usize, 30, 60, 61, 95];
    let raw = pictures(110, &mut c);
    let mut old = Vec::new();
    for (k, a) in keys.iter().enumerate() {
        let z = keys.get(k + 1).copied().unwrap_or(110);
        let one = W * H * 3 / 2;
        // (one scene its maker had to write down coarsely, and one that is as close as the new form would be)
        let close = match *a { 30 => 240, 95 => 140, _ => 60 };
        old.extend(films::written(&raw[a * one..z * one], (W, H), &(*a..z).map(|i| i == *a).collect::<Vec<_>>(), close, true).unwrap());
    }
    let was = film(&old, &keys, &mut c);
    assert!(films::wide(&was[..8192], 1 << 40) && !films::wide(&was[..8192], 110 * 40_000));
    let run = |threads: usize| {
        let mut out = Cursor::new(Vec::new());
        let list = films::shrink([&was, &was[..1 << 9].to_vec().repeat(0), &was].into_iter().filter(|f| !f.is_empty()).map(|f| Ok((f.len() as u64, Box::new(Cursor::new(f.clone())) as Box<dyn Read>))), &mut out, threads, &|_| true).unwrap();
        (list, out.into_inner())
    };
    let (list, out) = run(1);
    assert_eq!(run(5), (list.clone(), out.clone()));
    let (at, size) = list[0].unwrap();
    assert!(list.len() == 2 && list[1] == Some((size, size)) && at == 0 && size * 100 < was.len() as u64 * 85, "{list:?} of {}", was.len());
    let now = &out[..size as usize];
    assert_eq!(now, &out[size as usize..2 * size as usize]);
    let (a, b) = (parts(&was), parts(now));
    assert_eq!(a.len(), b.len());
    for (x, y) in a.iter().zip(&b) {
        assert!(x.1 == y.1 && x.2 == y.2 && x.3 == y.3, "a part has changed its place");
        assert!(x.2 == 1 || x.2 == 3 || &x.1 == b"@SFV" && x.2 == 0 || x.4 == y.4, "the sound is not as it was");
    }
    // the pictures: each can be read, and where one stood for itself one does
    let new: Vec<&[u8]> = b.iter().filter(|p| &p.1 == b"@SFV" && p.2 == 0).map(|p| &p.4[..]).collect();
    // those two scenes are as they were, to the byte, the others are not
    let same = |r: std::ops::Range<usize>| r.clone().all(|i| new[i] == old[i]);
    let hard = |r: std::ops::Range<usize>| films::hardness(&old[r].iter().map(|b| &b[..]).collect::<Vec<_>>()).unwrap();
    assert!(hard(30..60) >= 1600 && hard(0..30) < 1600 && hard(61..95) < 1600, "{} {} {}", hard(30..60), hard(0..30), hard(61..95));
    assert!(same(30..60) && same(95..110) && !same(0..30) && !same(60..95));
    let back = films::opened(&new).unwrap();
    assert_eq!(back.0, (W, H));
    let wrong: f64 = raw.iter().zip(&back.1).map(|(a, b)| (*a as f64 - *b as f64).powi(2)).sum::<f64>() / raw.len() as f64;
    assert!(wrong < 20.0, "{wrong}");
    // what the film says of itself
    let of = |b: &[u8]| b.windows(4).enumerate().filter(|(_, w)| w == b"@UTF").map(|(i, _)| i).collect::<Vec<_>>();
    let t = of(now);
    let row = |t: usize, r: usize, wide: usize, at: usize, n: usize| { let p = t + 8 + u32::from_be_bytes(now[t + 8..t + 12].try_into().unwrap()) as usize + r * wide + at; now[p..p + n].iter().fold(0u64, |v, x| v << 8 | *x as u64) };
    let (sum, most) = (new.iter().map(|p| p.len()).sum::<usize>() as u64, new.iter().map(|p| p.len()).max().unwrap() as u64);
    assert_eq!((row(t[0], 0, 16, 4, 4), row(t[0], 1, 16, 4, 4), row(t[0], 1, 16, 8, 4)), (size, sum, most));
    assert_eq!(row(t[0], 1, 16, 12, 4), sum * 8 * 29970 / (110 * 1000));
    assert_eq!(row(t[0], 0, 16, 12, 4), 1_000_000 + sum * 8 * 29970 / (110 * 1000));
    assert_eq!(row(t[0], 2, 16, 4, 12), 77 << 32 << 32 | 78 << 32 | 79);
    assert_eq!(row(t[1], 0, 18, 14, 4), (most + 32).next_multiple_of(32));
    let places: Vec<u64> = b.iter().filter(|p| &p.1 == b"@SFV" && p.2 == 0).map(|p| p.0 as u64).collect();
    for (k, i) in keys.iter().enumerate() {
        assert_eq!((row(t[2], k, 14, 0, 8), row(t[2], k, 14, 8, 4)), (places[*i], *i as u64));
    }
    // stopped on the way
    assert_eq!(films::shrink([Ok((was.len() as u64, Box::new(Cursor::new(was.clone())) as Box<dyn Read>))].into_iter(), &mut Cursor::new(Vec::new()), 2, &|_| false).unwrap_err().kind(), std::io::ErrorKind::Interrupted);
}

/// A film that tells of its buffers, as the one of the credits does: the reader refuses that part of a film's rules, and is given them without it.
#[test]
fn rules_that_tell_of_buffers() {
    let mut c = Chance(7);
    let mut all = films::written(&pictures(6, &mut c), (W, H), &[true, false, false, false, false, false], 60, true).unwrap();
    let open = |all: &[Vec<u8>]| films::opened(&all.iter().map(|b| &b[..]).collect::<Vec<_>>());
    let was = open(&all).unwrap();
    // its rules, bit by bit, up to the word whether anything follows of colours, time and buffers
    let at = all[0].windows(4).position(|w| w[..3] == [0, 0, 1] && w[3] & 31 == 7).unwrap() + 4;
    let end = at + all[0][at..].windows(3).position(|w| w[..2] == [0, 0] && w[2] < 2).unwrap();
    let mut clean: Vec<u8> = Vec::new();
    for v in &all[0][at..end] {
        if !(*v == 3 && clean.ends_with(&[0, 0])) { clean.push(*v); }
    }
    let bits: Vec<u8> = clean.iter().flat_map(|v| (0..8).map(move |k| v >> (7 - k) & 1)).collect();
    let count = |p: &mut usize| {
        let n = bits[*p..].iter().position(|b| *b == 1).unwrap();
        let v = bits[*p + n..*p + 2 * n + 1].iter().fold(0usize, |v, b| v << 1 | *b as usize) - 1;
        *p += 2 * n + 1;
        v
    };
    let mut p = 24;
    (0..4).for_each(|_| drop(count(&mut p)));
    p += 2;
    count(&mut p);
    if count(&mut p) == 0 { count(&mut p); }
    count(&mut p);
    p += 1;
    count(&mut p);
    count(&mut p);
    assert_eq!(bits[p..p + 3], [1, 1, 0], "whole pictures, nothing cut off");
    p += 3;
    // nothing of colours and time, one buffer, then the end
    let tail = "1 0 0 0 0 0 1 1 0000 0000 1 1 1 10111 10111 10111 00000 0 0 0 1";
    let mut with: Vec<u8> = bits[..p].iter().copied().chain(tail.bytes().filter(|b| *b != b' ').map(|b| b - b'0')).collect();
    while with.len() % 8 != 0 { with.push(0); }
    let mut rules: Vec<u8> = Vec::new();
    for v in with.chunks(8).map(|b| b.iter().fold(0u8, |v, b| v << 1 | *b)) {
        if v < 4 && rules.ends_with(&[0, 0]) { rules.push(3); }
        rules.push(v);
    }
    all[0].splice(at..end, rules);
    assert!(open(&all).unwrap() == was);
}

#[test]
fn the_same_without_the_processors_own_ways() {
    let mut c = Chance(5);
    let raw = pictures(12, &mut c);
    let keys: Vec<bool> = (0..12).map(|i| i % 6 == 0).collect();
    for close in [120, 180, 260] {
        assert!(films::written(&raw, (W, H), &keys, close, true) == films::written(&raw, (W, H), &keys, close, false), "{close}");
    }
}

/// Larger ones, with everything in them that a film has: even light, a disc on its way, lines after the cut, a little noise.
fn scene(w: usize, h: usize, n: usize, c: &mut Chance) -> Vec<u8> {
    let mut out = Vec::with_capacity(n * w * h * 3 / 2);
    for t in 0..n {
        let s = t % 20;
        for y in 0..h {
            for x in 0..w {
                let disc = (40 + 6 * s).abs_diff(x).pow(2) + (h / 2).abs_diff(y).pow(2) < 900;
                let line = t / 20 % 2 == 1 && (x + 2 * s) % 32 < 3;
                out.push((60 + x * 90 / w + y * 40 / h + disc as usize * 30 + line as usize * 25 + (c.next() % 6) as usize) as u8);
            }
        }
        for p in 0..2 { for y in 0..h / 2 { for x in 0..w / 2 { out.push((118 + 8 * p + (x + s) % 64 / 8 + y * 10 / h) as u8); } } }
    }
    out
}

/// On Windows, Linux and macOS, on a processor of Intel's, AMD's or Apple's: the same bytes there and back. The sum comes from Windows.
#[test]
fn the_same_on_every_computer() {
    let (w, h, n) = (640, 352, 44);
    let raw = scene(w, h, n, &mut Chance(11));
    let keys: Vec<bool> = (0..n).map(|i| i == 0 || i == 24).collect();
    let mut sum = Sha1::new();
    for close in [110, 133, 220] {
        let new = films::written(&raw, (w, h), &keys, close, true).unwrap();
        new.iter().for_each(|b| sum.update(b));
        sum.update(films::opened(&new.iter().map(|b| &b[..]).collect::<Vec<_>>()).unwrap().1);
    }
    assert_eq!(sum.finalize().iter().map(|b| format!("{b:02x}")).collect::<String>(), "ebbf0f7cd235c056ac6ca3ae3f67e71da3eca2a1");
}

/// What a picture of a film takes: cargo test --release -p engine --test small -- --ignored --nocapture
#[test]
#[ignore]
fn how_fast() {
    let (w, h, n) = (1920, 1088, 24);
    let raw = scene(w, h, n, &mut Chance(3));
    let keys: Vec<bool> = (0..n).map(|i| i == 0).collect();
    for quick in [true, false] {
        let t = std::time::Instant::now();
        let new = films::written(&raw, (w, h), &keys, 133, quick).unwrap();
        let there = t.elapsed();
        films::opened(&new.iter().map(|b| &b[..]).collect::<Vec<_>>()).unwrap();
        println!("{}: {:.1} ms to write a picture, {:.1} ms to read it", if quick { "the processor's own ways" } else { "plain C" }, there.as_secs_f64() * 1e3 / n as f64, (t.elapsed() - there).as_secs_f64() * 1e3 / n as f64);
    }
}
