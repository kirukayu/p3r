//! The player's own keys, from the file every tool of the scene knows. Two of them are needed, to pack the title; they are read, used and forgotten.

use std::path::{Path, PathBuf};

use crate::{Fail, Kind, Res};

pub struct Keys {
    pub header: [u8; 32],
    /// The application key area key of the first generation.
    pub area: [u8; 16],
}

fn hex<const N: usize>(s: &str) -> Option<[u8; N]> {
    let s = s.trim();
    if s.len() != 2 * N || !s.is_ascii() {
        return None;
    }
    let mut b = [0; N];
    for (i, v) in b.iter_mut().enumerate() {
        *v = u8::from_str_radix(&s[2 * i..2 * i + 2], 16).ok()?;
    }
    Some(b)
}

pub fn read(p: &Path) -> Res<Keys> {
    let text = String::from_utf8_lossy(&std::fs::read(p)?).into_owned();
    let find = |n: &str| text.lines().filter_map(|l| l.split_once('=')).find(|(k, _)| k.trim().eq_ignore_ascii_case(n)).map(|x| x.1);
    let missing = |n: &str| Fail::new(Kind::Keys(n.into()), "not in the key file");
    Ok(Keys { header: find("header_key").and_then(hex).ok_or_else(|| missing("header_key"))?, area: find("key_area_key_application_00").and_then(hex).ok_or_else(|| missing("key_area_key_application_00"))? })
}

/// Where the file usually is: the scene's own folder, beside the dump, beside the program. Nowhere else is looked.
pub fn find(dump: Option<&Path>) -> Option<PathBuf> {
    let home = std::env::var_os("USERPROFILE").or_else(|| std::env::var_os("HOME")).map(|h| PathBuf::from(h).join(".switch"));
    let beside = dump.map(|d| if d.is_dir() { d.to_path_buf() } else { d.parent().unwrap_or(d).to_path_buf() });
    let own = std::env::current_exe().ok().and_then(|p| p.parent().map(|p| p.to_path_buf()));
    [home, beside, own].into_iter().flatten().map(|d| d.join("prod.keys")).find(|p| read(p).is_ok())
}
