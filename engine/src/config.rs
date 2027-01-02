//! Two settings files of the game with the port's lines in them. They come out of the dump, are changed, and go into a small archive the engine lays
//! over its own (a `_P.pak`, version 11, unlocked), as its makers do for a patch. `port/config.txt` says what is changed.

use std::collections::BTreeMap;

use sha1::{Digest, Sha1};

use crate::dump::Random;
use crate::paks::Paks;
use crate::{Fail, Res};

/// The older archive beside the others. Two of its files and the engine's own shaders are wanted of it.
pub const ARCHIVE: &str = "romfs/xrd777/Content/Paks/pakchunk0-Sage.pak";
const FOLDER: &str = "xrd777/Platforms/Sage/Config/";
/// Where version 1.0.3 has them: the place, the bytes stored, the bytes unpacked.
const FILES: [(&str, u64, usize, usize); 2] = [("SageDeviceProfiles.ini", 6_687_439_161, 480, 1692), ("SageEngine.ini", 6_687_439_721, 1328, 3730)];

/// The changes to one file.
struct Changes<'a> {
    /// The section the lines go to, and what stands in front of each name there; without one the line has to be in the file already.
    section: Option<(&'a str, &'a str)>,
    lines: Vec<(&'a str, &'a str)>,
    end: Vec<&'a str>,
}

/// What `build` will read of the archive.
pub fn wanted() -> BTreeMap<u64, usize> {
    FILES.iter().map(|&(_, at, stored, _)| (at, stored.next_multiple_of(16))).collect()
}

pub fn build(list: &str, f: &Random, p: &Paks) -> Res<Vec<u8>> {
    let wrong = || Fail::damaged("the list of the game's settings is not understood");
    let mut out = Vec::new();
    for (name, at, stored, size) in FILES {
        let mut b = f.read_at(at, stored.next_multiple_of(16))?;
        p.lock.open(&mut b);
        let b = crate::z::unpack(&b[..stored], size).filter(|b| b.len() == size).ok_or_else(|| Fail::damaged("the game's settings are not where they should be"))?;
        let text = String::from_utf8(b).map_err(|_| Fail::damaged("the game's settings are not text"))?;
        let c = changes(list, name).ok_or_else(wrong)?;
        out.push((format!("{FOLDER}{name}"), change(&text.replace("\r\n", "\n"), &c).ok_or_else(|| Fail::damaged("the game's settings lack a line the port changes"))?.replace('\n', "\r\n").into_bytes()));
    }
    Ok(archive(&out))
}

fn changes<'a>(list: &'a str, name: &str) -> Option<Changes<'a>> {
    let mut c: Option<Changes> = None;
    for l in list.lines().filter(|l| !l.starts_with('#') && !l.is_empty()) {
        if let Some(h) = l.strip_prefix("@ ") {
            if c.is_some() {
                break;
            }
            let (n, rest) = h.split_once(' ').unwrap_or((h, ""));
            if n == name {
                c = Some(Changes { section: rest.split_once("] ").map(|(s, before)| (&rest[..s.len() + 1], before)), lines: Vec::new(), end: Vec::new() });
            }
        } else if let Some(c) = &mut c {
            match l.strip_prefix('+') {
                Some(e) => c.end.push(e),
                None => c.lines.push(l.split_once('=')?),
            }
        }
    }
    c
}

fn change(text: &str, c: &Changes) -> Option<String> {
    let mut lines: Vec<String> = text.trim_end_matches('\n').split('\n').map(String::from).collect();
    match c.section {
        Some((section, before)) => {
            let from = lines.iter().position(|l| l == section)? + 1;
            let mut end = lines[from..].iter().position(|l| l.starts_with('[')).map_or(lines.len(), |i| from + i);
            let mut left = c.lines.clone();
            for l in &mut lines[from..end] {
                let Some((name, _)) = l.strip_prefix(before).and_then(|r| r.split_once('=')) else { continue };
                if let Some(i) = left.iter().position(|x| x.0 == name) {
                    let (n, v) = left.remove(i);
                    *l = format!("{before}{n}={v}");
                }
            }
            while end > from && lines[end - 1].trim().is_empty() {
                end -= 1;
            }
            lines.splice(end..end, left.iter().map(|(n, v)| format!("{before}{n}={v}")));
        }
        None => {
            for (n, v) in &c.lines {
                let mut hits = lines.iter_mut().filter(|l| l.strip_prefix(n).is_some_and(|r| r.starts_with('=')));
                let l = hits.next()?;
                if hits.next().is_some() {
                    return None;
                }
                *l = format!("{n}={v}");
            }
        }
    }
    lines.extend(c.end.iter().map(|l| l.to_string()));
    Some(lines.join("\n") + "\n")
}

fn string(out: &mut Vec<u8>, s: &str) {
    out.extend((s.len() as u32 + 1).to_le_bytes());
    out.extend(s.as_bytes());
    out.push(0);
}

/// An archive of version 11 with these files, neither packed nor locked.
pub(crate) fn archive(files: &[(String, Vec<u8>)]) -> Vec<u8> {
    let mut out = Vec::new();
    let mut places = vec![0u64; files.len()];
    for (i, (_, b)) in files.iter().enumerate().rev() {
        // the same bytes under a second name lie there once
        if let Some(k) = (i + 1..files.len()).find(|&k| files[k].1 == *b) {
            places[i] = places[k];
            continue;
        }
        places[i] = out.len() as u64;
        out.extend(before(b.len() as u64, &Sha1::digest(b).into()));
        out.extend(b);
    }
    let all: Vec<_> = files.iter().zip(&places).map(|((n, b), at)| (n.clone(), *at, b.len() as u64)).collect();
    let end = behind(&all, out.len() as u64);
    out.extend(end);
    out
}

/// For the tests.
#[doc(hidden)]
pub fn archive_of(files: &[(String, Vec<u8>)]) -> Vec<u8> {
    archive(files)
}

/// What stands before a file in such an archive.
pub(crate) fn before(len: u64, sum: &[u8; 20]) -> Vec<u8> {
    let mut out = 0u64.to_le_bytes().to_vec();
    out.extend(len.to_le_bytes());
    out.extend(len.to_le_bytes());
    out.extend(0u32.to_le_bytes());
    out.extend(sum);
    out.extend([0; 5]);
    out
}

/// What stands behind all of them: the lists, by which each is found (name, place, size). `index_at`: where the files end.
pub(crate) fn behind(files: &[(String, u64, u64)], index_at: u64) -> Vec<u8> {
    let sum = |b: &[u8]| -> [u8; 20] { Sha1::digest(b).into() };
    // where each file is: 32-bit numbers, no packing, no lock
    let entries: Vec<u8> = files.iter().flat_map(|(_, at, len)| [0xE000_0000, *at as u32, *len as u32]).flat_map(u32::to_le_bytes).collect();
    let mut hashes = (files.len() as u32).to_le_bytes().to_vec();
    for (i, (n, ..)) in files.iter().enumerate() {
        let h = n.to_lowercase().encode_utf16().flat_map(u16::to_le_bytes).fold(0xCBF2_9CE4_8422_2325u64, |h, c| (h ^ c as u64).wrapping_mul(0x100_0000_01B3));
        hashes.extend(h.to_le_bytes());
        hashes.extend((12 * i as u32).to_le_bytes());
    }
    hashes.extend(0u32.to_le_bytes());
    // every folder on the way to a file, the upper ones first
    let mut folders: Vec<(&str, Vec<usize>)> = Vec::new();
    for (k, (n, ..)) in files.iter().enumerate() {
        for (i, _) in n.match_indices('/') {
            if !folders.iter().any(|f| f.0 == &n[..=i]) {
                folders.push((&n[..=i], Vec::new()));
            }
        }
        let own = &n[..n.rfind('/').map_or(0, |i| i + 1)];
        folders.iter_mut().filter(|f| f.0 == own).for_each(|f| f.1.push(k));
    }
    let mut names = (folders.len() as u32 + 1).to_le_bytes().to_vec();
    string(&mut names, "/");
    names.extend(0u32.to_le_bytes());
    for (dir, here) in &folders {
        string(&mut names, dir);
        names.extend((here.len() as u32).to_le_bytes());
        for &i in here {
            string(&mut names, &files[i].0[dir.len()..]);
            names.extend((12 * i as u32).to_le_bytes());
        }
    }
    let mut index = Vec::new();
    string(&mut index, "../../../");
    index.extend((files.len() as u32).to_le_bytes());
    index.extend(0u64.to_le_bytes());
    // the two lists stand behind the index, whose length is known: 14 + 12 + 2 * 40 + 4 + entries + 4
    let mut at = index_at + 14 + 12 + 80 + 4 + entries.len() as u64 + 4;
    for l in [&hashes, &names] {
        index.extend(1u32.to_le_bytes());
        index.extend(at.to_le_bytes());
        index.extend((l.len() as u64).to_le_bytes());
        index.extend(sum(l));
        at += l.len() as u64;
    }
    index.extend((entries.len() as u32).to_le_bytes());
    index.extend(entries);
    index.extend(0u32.to_le_bytes());
    let mut end = vec![0u8; 17];
    end.extend(0x5A6F_12E1u32.to_le_bytes());
    end.extend(11u32.to_le_bytes());
    end.extend(index_at.to_le_bytes());
    end.extend((index.len() as u64).to_le_bytes());
    end.extend(sum(&index));
    end.extend([0; 160]);
    [index, hashes, names, end].concat()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn lines_go_where_they_belong() {
        let list = "# words\n@ A.ini [Two] +CVars=\nx=9\nnew=1\n@ B.ini\nsize=2\n+\n+[End]\n";
        let a = changes(list, "A.ini").unwrap();
        assert_eq!(change("[One]\n+CVars=x=1\n[Two]\n+CVars=x=1\n+CVars=y=2\n\n[Three]\n", &a).unwrap(), "[One]\n+CVars=x=1\n[Two]\n+CVars=x=9\n+CVars=y=2\n+CVars=new=1\n\n[Three]\n");
        assert!(change("[One]\n", &a).is_none());
        let b = changes(list, "B.ini").unwrap();
        assert_eq!(change("sizes=1\nsize=1\n\n", &b).unwrap(), "sizes=1\nsize=2\n\n[End]\n");
        assert!(change("size=1\nsize=3\n", &b).is_none());
        assert!(changes(list, "C.ini").is_none());
    }
}
