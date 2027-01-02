//! Small changes inside the game's own packages: the menu's background at the screen's size, a crowd that costs less. The changed blocks go into files
//! of their own; the runtime serves them in place of the game's, which stay as they are.

use std::collections::BTreeMap;

use aes::Aes256;
use aes::cipher::{Array, BlockCipherEncrypt, KeyInit};
use sha2::{Digest, Sha256};

use crate::dump::Dump;
use crate::nso::Module;
use crate::paks::{Paks, Wanted, key};
use crate::{Fail, Res};

fn bad(m: &str) -> Fail {
    Fail::damaged(m)
}

fn fnv(b: &[u8]) -> u64 {
    b.iter().fold(0xCBF2_9CE4_8422_2325, |h, &c| (h ^ c as u64).wrapping_mul(0x100_0000_01B3))
}

fn hex(s: &str) -> Option<Vec<u8>> {
    (0..s.len() / 2).map(|i| u8::from_str_radix(s.get(2 * i..2 * i + 2)?, 16).ok()).collect()
}

/// What is done to one block: the checksum its unpacked bytes begin with, and the places with our bytes for them.
#[derive(Default)]
struct Change {
    check: Vec<u8>,
    puts: Vec<(usize, Vec<u8>)>,
}

/// The changed blocks of one file of the list: (archive, block).
type Changes = BTreeMap<(usize, usize), Change>;

/// What `build` will read of the archives.
pub fn want(list: &str, p: &Paks, w: &mut Wanted) {
    for l in list.lines().filter_map(|l| l.strip_prefix("= ")) {
        if let [Ok(a), Ok(k)] = l.split(' ').take(2).map(str::parse).collect::<Vec<_>>()[..] {
            p.want_block(w, a, k);
        }
    }
}

/// The file of the same changes for a game whose archives are packed anew (tight.rs).
pub const PLAIN: &str = "changes.bin";

/// That file: for each choice in the port's menu, which bytes go where: in which piece (`place`: archive and block to the piece's number and the place in it), and ours.
pub fn plain(list: &str, place: &dyn Fn(usize, usize) -> Option<(u32, usize)>) -> Res<Vec<u8>> {
    let (mut sets, mut rows, mut body): (Vec<[u32; 2]>, Vec<[u32; 4]>, Vec<u8>) = Default::default();
    for (_, c) in read(list)? {
        let first = rows.len();
        for (&(a, k), c) in &c {
            let (piece, at) = place(a, k).ok_or_else(|| bad("a script of the game is not where it should be"))?;
            for (o, put) in &c.puts {
                rows.push([piece, (at + o) as u32, put.len() as u32, body.len() as u32]);
                body.extend(put);
            }
        }
        rows[first..].sort();
        sets.push([first as u32, (rows.len() - first) as u32]);
    }
    let mut o = b"O2NPUTS1".to_vec();
    for v in [sets.len(), rows.len(), body.len(), 0] {
        o.extend((v as u32).to_le_bytes());
    }
    sets.iter().flatten().chain(rows.iter().flatten()).for_each(|v| o.extend(v.to_le_bytes()));
    o.extend(body);
    Ok(o)
}

/// Every file the list names, made from the player's dump.
pub fn build(list: &str, d: &Dump, p: &Paks, main: &Module) -> Res<Vec<(String, Vec<u8>)>> {
    let lock = Aes256::new(&Array(key(main)?));
    read(list)?.into_iter().map(|(n, c)| Ok((n, file(&c, d, p, &lock)?))).collect()
}

/// The list: each file's name and its changes.
fn read(list: &str) -> Res<Vec<(String, Changes)>> {
    let wrong = || bad("a line of the scripts' list is not understood");
    let mut files: Vec<(String, Changes)> = Vec::new();
    let mut at = (0, 0);
    for l in list.lines().filter(|l| !l.starts_with('#') && !l.is_empty()) {
        if let Some(n) = l.strip_prefix("@ ") {
            files.push((n.into(), Changes::new()));
            continue;
        }
        let f = &mut files.last_mut().ok_or_else(wrong)?.1;
        if let Some(b) = l.strip_prefix("= ") {
            let [a, k, check] = b.split(' ').collect::<Vec<_>>()[..] else { return Err(wrong()) };
            at = (a.parse().map_err(|_| wrong())?, k.parse().map_err(|_| wrong())?);
            f.insert(at, Change { check: hex(check).ok_or_else(wrong)?, puts: Vec::new() });
        } else {
            let (place, new) = l.split_once(' ').ok_or_else(wrong)?;
            f.get_mut(&at).ok_or_else(wrong)?.puts.push((usize::from_str_radix(place, 16).map_err(|_| wrong())?, hex(new).ok_or_else(wrong)?));
        }
    }
    Ok(files)
}

fn file(changes: &Changes, d: &Dump, p: &Paks, lock: &Aes256) -> Res<Vec<u8>> {
    const HEAD: usize = 0x10;
    const ENTRY: usize = 0x140;
    let mut head = b"O2NROVL1".to_vec();
    head.extend((changes.len() as u32).to_le_bytes());
    head.extend((ENTRY as u32).to_le_bytes());
    let first = (HEAD + ENTRY * changes.len()).next_multiple_of(16);
    let mut body: Vec<u8> = Vec::new();
    // by path, then by place, as the runtime looks them up
    let mut rows = Vec::new();
    for (&(a, k), c) in changes {
        let (at, stored, plain) = p.block(a, k)?;
        let mut new = plain;
        if c.check.is_empty() || !Sha256::digest(&new).starts_with(&c.check) {
            return Err(bad("a script of the game is not the one expected"));
        }
        for (o, put) in &c.puts {
            new.get_mut(*o..*o + put.len()).ok_or_else(|| bad("a change past the end of its block"))?.copy_from_slice(put);
        }
        // it has to fit where the old one was
        let mut z = crate::z::pack(&new);
        if z.len() > stored.size {
            return Err(bad("a changed script does not fit into its place"));
        }
        z.resize(stored.size.next_multiple_of(16), 0);
        for c in z.chunks_exact_mut(16) {
            lock.encrypt_block(c.try_into().unwrap());
        }
        let path = format!("xrd777/Content/Paks/pakchunk{a}-Sage.ucas");
        let size = d.files[&format!("romfs/{path}")].size;
        rows.push((path, at, size, fnv(&stored.locked[..stored.locked.len().min(4096)]), z));
    }
    rows.sort_by(|x, y| (&x.0, x.1).cmp(&(&y.0, y.1)));
    for (path, at, size, check, z) in rows {
        let mut e = vec![0u8; ENTRY];
        e[..path.len()].copy_from_slice(path.as_bytes());
        for (i, v) in [size, at, z.len() as u64, (first + body.len()) as u64, check].into_iter().enumerate() {
            e[0x100 + 8 * i..0x108 + 8 * i].copy_from_slice(&v.to_le_bytes());
        }
        head.extend(e);
        body.extend(z);
        body.resize(body.len().next_multiple_of(16), 0);
    }
    head.resize(first, 0);
    head.extend(body);
    Ok(head)
}
