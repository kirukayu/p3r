//! Dumps of every kind a player may bring: made here, small, with nothing of the game in them.
use engine::Kind;
use engine::dump::{BUILD, Dump, GAME, VERSION};
use sha2::{Digest, Sha256};
use std::path::{Path, PathBuf};

const EXEFS: [&str; 5] = ["main", "main.npdm", "rtld", "sdk", "subsdk0"];

/// As much of a program as is looked at: its mark.
fn program() -> Vec<u8> {
    [&[0x5A; 0x40][..], &BUILD, &[0; 16], b"main"].concat()
}

fn game_files() -> Vec<(String, Vec<u8>)> {
    let mut f: Vec<_> = EXEFS.iter().map(|n| (format!("exefs/{n}"), if *n == "main" { program() } else { n.as_bytes().to_vec() })).collect();
    for k in 0..6 {
        for e in ["pak", "ucas", "utoc"] {
            f.push((format!("romfs/xrd777/Content/Paks/pakchunk{k}-Sage.{e}"), vec![k as u8; 100 + k]));
        }
    }
    f
}

/// A zstd frame of one raw block.
fn framed(d: &[u8]) -> Vec<u8> {
    let mut z = vec![0x28, 0xB5, 0x2F, 0xFD, 0xA0];
    z.extend((d.len() as u32).to_le_bytes());
    z.extend(&((d.len() as u32) << 3 | 1).to_le_bytes()[..3]);
    z.extend(d);
    z
}

struct Package {
    title: u64,
    version: u32,
    kind: u8,
    files: Vec<(String, Vec<u8>)>,
}

/// A container as the format's paper describes it.
fn nup(packages: &[Package], pack: bool) -> Vec<u8> {
    #[derive(Default)]
    struct Dir {
        name: String,
        dirs: Vec<usize>,
        files: Vec<(String, Vec<u8>)>,
    }
    let mut dirs: Vec<Dir> = Vec::new();
    let mut roots = Vec::new();
    for p in packages {
        let root = dirs.len();
        dirs.push(Dir { name: "root".into(), ..Default::default() });
        for (path, data) in &p.files {
            let mut at = root;
            let parts: Vec<&str> = path.split('/').collect();
            for d in &parts[..parts.len() - 1] {
                at = match dirs[at].dirs.iter().copied().find(|&i| dirs[i].name == *d) {
                    Some(i) => i,
                    None => {
                        dirs.push(Dir { name: d.to_string(), ..Default::default() });
                        let i = dirs.len() - 1;
                        dirs[at].dirs.push(i);
                        i
                    }
                };
            }
            dirs[at].files.push((parts.last().unwrap().to_string(), data.clone()));
        }
        roots.push(root);
    }
    let nfiles: usize = dirs.iter().map(|d| d.files.len()).sum();
    let slots: usize = dirs.iter().map(|d| d.files.len() + d.dirs.len()).sum();
    let (d0, f0) = (0x30 + 0x40 * packages.len(), 0x30 + 0x40 * packages.len() + 0x18 * dirs.len());
    let (c0, names0) = (f0 + 0x50 * nfiles, f0 + 0x50 * nfiles + 4 * slots);
    let names_size: usize = dirs.iter().map(|d| d.name.len() + d.files.iter().map(|f| f.0.len()).sum::<usize>()).sum();
    let mut t = vec![0u8; names0];
    let put = |t: &mut Vec<u8>, at: usize, b: &[u8]| t[at..at + b.len()].copy_from_slice(b);
    put(&mut t, 0, b"TOC\x01");
    put(&mut t, 4, &(packages.len() as u32).to_le_bytes());
    for (at, v) in [(8, dirs.len()), (0x10, nfiles), (0x18, names0), (0x20, names_size)] {
        put(&mut t, at, &(v as u64).to_le_bytes());
    }
    for (k, p) in packages.iter().enumerate() {
        let at = 0x30 + 0x40 * k;
        put(&mut t, at, &p.title.to_le_bytes());
        put(&mut t, at + 8, &(roots[k] as u32).to_le_bytes());
        put(&mut t, at + 0x14, &p.version.to_le_bytes());
        t[at + 0x18] = p.kind;
    }
    let blob = (0x80 + names0 + names_size).next_multiple_of(16);
    let (mut names, mut data, mut slot, mut file) = (Vec::<u8>::new(), Vec::<u8>::new(), 0usize, 0usize);
    for (i, d) in dirs.iter().enumerate() {
        let at = d0 + 0x18 * i;
        for (o, v) in [(0, names.len()), (4, d.name.len()), (8, slot), (12, d.files.len() + d.dirs.len())] {
            put(&mut t, at + o, &(v as u32).to_le_bytes());
        }
        names.extend(d.name.as_bytes());
        for c in &d.dirs {
            put(&mut t, c0 + 4 * slot, &(*c as u32).to_le_bytes());
            slot += 1;
        }
        for (n, b) in &d.files {
            put(&mut t, c0 + 4 * slot, &((dirs.len() + file) as u32).to_le_bytes());
            let at = f0 + 0x50 * file;
            let stored = if pack { framed(b) } else { b.clone() };
            put(&mut t, at, &(names.len() as u32).to_le_bytes());
            put(&mut t, at + 4, &(n.len() as u32).to_le_bytes());
            for (o, v) in [(8, b.len()), (0x10, blob + data.len()), (0x18, stored.len())] {
                put(&mut t, at + o, &(v as u64).to_le_bytes());
            }
            put(&mut t, at + 0x20, &Sha256::digest(b));
            t[at + 0x40] = pack as u8;
            names.extend(n.as_bytes());
            data.extend(stored);
            data.resize(data.len().next_multiple_of(16), 0);
            slot += 1;
            file += 1;
        }
    }
    t.extend(names);
    let mut h = vec![0u8; 0x80];
    put(&mut h, 0, b"NUP\x01");
    put(&mut h, 4, &0x80u16.to_le_bytes());
    for (at, v) in [(8, 0x80), (0x10, t.len()), (0x38, blob), (0x40, blob + data.len())] {
        put(&mut h, at, &(v as u64).to_le_bytes());
    }
    put(&mut h, 0x18, &Sha256::digest(&t));
    h.extend(t);
    h.resize(blob, 0);
    h.extend(data);
    h
}

fn whole(version: u32) -> Vec<Package> {
    vec![
        Package { title: GAME, version: 0, kind: 0, files: vec![("exefs/main".into(), b"old".to_vec())] },
        Package { title: GAME + 0x800, version, kind: 1, files: game_files() },
        Package { title: GAME + 0x1001, version: 0, kind: 2, files: vec![("romfs/dlc_01_x".into(), vec![])] },
    ]
}

struct Folder(PathBuf);

impl Folder {
    fn new(name: &str) -> Self {
        let p = std::env::temp_dir().join(format!("p3r-test-{}-{name}", std::process::id()));
        let _ = std::fs::remove_dir_all(&p);
        std::fs::create_dir_all(&p).unwrap();
        Self(p)
    }

    fn put(&self, at: &str, b: &[u8]) -> PathBuf {
        let p = self.0.join(at);
        std::fs::create_dir_all(p.parent().unwrap()).unwrap();
        std::fs::write(&p, b).unwrap();
        p
    }
}

impl Drop for Folder {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

fn kind(p: &Path) -> Option<Kind> {
    Dump::open(p).err().map(|e| e.kind)
}

#[test]
fn a_container_raw_and_packed() {
    let f = Folder::new("nup");
    for pack in [false, true] {
        let p = f.put("game.nup", &nup(&whole(VERSION), pack));
        let d = Dump::open(&p).unwrap();
        assert_eq!((d.version, d.files.len()), (VERSION, 23));
        assert_eq!(d.addons, [(1, "dlc_01_x".to_string())]);
        assert_eq!(d.whole("exefs/main").unwrap(), program());
        assert_eq!(d.whole("romfs/xrd777/Content/Paks/pakchunk5-Sage.ucas").unwrap(), vec![5; 105]);
    }
}

/// Files that lie packed in the container are read here and there all the same: from memory, on the way through, from a passing file.
#[test]
fn any_place_of_a_packed_file() {
    let f = Folder::new("places");
    let (pak, ucas) = ("romfs/xrd777/Content/Paks/pakchunk1-Sage.pak", "romfs/xrd777/Content/Paks/pakchunk1-Sage.ucas");
    let data: Vec<u8> = (0..70_000u32).map(|i| (i.wrapping_mul(i) >> 7) as u8).collect();
    let mut w = whole(VERSION);
    for (n, b) in &mut w[1].files {
        if n == pak || n == ucas {
            *b = data.clone();
        }
    }
    // what is gathered beforehand comes from memory, whatever is asked for besides from the file
    let places = [(3, 4), (60_000, 10_000)].into();
    for (pack, gather) in [(false, false), (true, false), (true, true), (false, true)] {
        let p = f.put("game.nup", &nup(&w, pack));
        let d = Dump::open(&p).unwrap();
        assert_eq!(d.packed() > 0, pack);
        for n in [pak, ucas] {
            let mut r = d.random(n).unwrap();
            if gather {
                assert_eq!(r.walk(&places), if pack && n == ucas { 70_000 } else { 0 });
                r.gather(&places, &mut |_| true).unwrap();
                assert_eq!(r.gather(&[(69_999, 2)].into(), &mut |_| true).is_err(), pack && n == ucas);
            }
            // forward, back again, past the end
            for (at, len) in [(5usize, 100usize), (60_000, 10_000), (3, 4), (0, 70_000), (69_999, 1)] {
                assert_eq!(r.read_at(at as u64, len).unwrap(), data[at..at + len], "{n} {pack} {gather} {at}");
            }
            assert!(r.read_at(69_999, 2).is_err());
            assert!(r.read_at(u64::MAX, 2).is_err());
        }
    }
}

#[test]
fn containers_that_will_not_do() {
    let f = Folder::new("bad");
    // each in a folder of its own: what lies beside a container is looked at, too
    let alone = |n: &str, b: &[u8]| f.put(&format!("{n}/game.nup"), b);
    let good = nup(&whole(VERSION), false);
    assert_eq!(kind(&alone("anything", &[7; 4000])), Some(Kind::NotADump));
    // downloads that are not whole: all of it, the beginning, the end, a piece of the table is missing
    assert_eq!(kind(&alone("empty", b"")), Some(Kind::Unfinished));
    let mut b = good.clone();
    b[..0x80].fill(0);
    assert_eq!(kind(&alone("no beginning", &b)), Some(Kind::Unfinished));
    assert_eq!(kind(&alone("no end", &good[..good.len() - 1])), Some(Kind::Unfinished));
    let mut b = good.clone();
    let toc = u64::from_le_bytes(good[0x10..0x18].try_into().unwrap()) as usize;
    b[0x80 + toc / 2..0x80 + toc].fill(0);
    assert_eq!(kind(&alone("half a table", &b)), Some(Kind::Unfinished));
    // other things under that name
    for (first, want) in [(&b"PK\x03\x04"[..], Kind::Archive), (b"Rar!\x1A\x07", Kind::Archive), (b"7z\xBC\xAF", Kind::Archive), (b"PFS0", Kind::Locked)] {
        let mut b = vec![1; 4000];
        b[..first.len()].copy_from_slice(first);
        assert_eq!(kind(&alone("other", &b)), Some(want));
    }
    let mut b = vec![1; 4000];
    b[0x100..0x104].copy_from_slice(b"HEAD");
    assert_eq!(kind(&alone("card", &b)), Some(Kind::Locked));
    let mut b = good.clone();
    b[0x90] ^= 1;
    assert!(matches!(kind(&alone("table", &b)), Some(Kind::Damaged(_))));
    // a byte of a file changed: seen when the file is read
    let mut b = good.clone();
    let at = b.windows(4).rposition(|w| w == b"main").unwrap();
    b[at] ^= 1;
    let d = Dump::open(&alone("byte", &b)).unwrap();
    assert!(EXEFS.iter().any(|n| d.whole(&format!("exefs/{n}")).is_err_and(|e| matches!(e.kind, Kind::Damaged(_)))));
    assert_eq!(kind(&alone("newer", &nup(&whole(65536), false))), Some(Kind::OtherVersion(65536)));
    assert_eq!(kind(&alone("first", &nup(&whole(VERSION)[..1], false))), Some(Kind::OtherVersion(0)));
    let other = Package { title: 0x0100_0000_0001_0000, version: 0, kind: 0, files: game_files() };
    assert_eq!(kind(&alone("other game", &nup(&[other], false))), Some(Kind::OtherGame(0x0100_0000_0001_0000)));
    let mut p = whole(VERSION);
    p[1].files.retain(|x| !x.0.ends_with("pakchunk3-Sage.ucas"));
    assert!(matches!(kind(&alone("less", &nup(&p, false))), Some(Kind::Missing(n)) if n.ends_with("pakchunk3-Sage.ucas")));
    // the update does not bring it, the base does
    p[0].files.push(("romfs/xrd777/Content/Paks/pakchunk3-Sage.ucas".into(), b"from the base".to_vec()));
    assert_eq!(Dump::open(&alone("base", &nup(&p, true))).unwrap().whole("romfs/xrd777/Content/Paks/pakchunk3-Sage.ucas").unwrap(), b"from the base");
}

/// The game, its update and its add-ons in a container each, as `nup pack --split` writes them; and the folder they lie in.
#[test]
fn a_dump_in_several_files() {
    let f = Folder::new("split");
    let [base, update, addons] = whole(VERSION).try_into().ok().unwrap();
    f.put("P3R/readme.txt", b"hello");
    let only = f.put("dlc/game.dlc.nup", &nup(&[addons], false));
    assert_eq!(kind(&only), Some(Kind::OnlyAddons));
    let names = ["game.nup", "game.update.262144.nup", "game.dlc.nup"];
    f.put(&format!("P3R/{}", names[0]), &nup(&[base], true));
    f.put(&format!("P3R/{}", names[1]), &nup(&[update], true));
    std::fs::copy(&only, f.0.join("P3R").join(names[2])).unwrap();
    // an older copy, another game, a broken file in the same folder: nobody minds
    f.put("P3R/older.nup", &nup(&whole(65536)[1..2], false));
    f.put("P3R/zelda.nup", &nup(&[Package { title: 0x0100_0000_0001_0000, version: 0, kind: 0, files: game_files() }], false));
    f.put("P3R/broken.nup", &[0; 5000]);
    for at in ["P3R", "P3R/game.nup", "P3R/game.update.262144.nup", "P3R/game.dlc.nup", "P3R/older.nup"] {
        let d = Dump::open(&f.0.join(at)).unwrap_or_else(|e| panic!("{at}: {e}"));
        assert_eq!((d.version, d.files.len()), (VERSION, 23), "{at}");
        assert_eq!(d.addons, [(1, "dlc_01_x".to_string())], "{at}");
        assert_eq!(d.whole("exefs/main").unwrap(), program(), "{at}");
    }
    // the folder of a download that is not whole
    f.put("late/game.nup", &[0; 5000]);
    assert_eq!(kind(&f.0.join("late")), Some(Kind::Unfinished));
}

#[test]
fn a_container_with_a_name_that_climbs_out() {
    let f = Folder::new("climb");
    let mut p = whole(VERSION);
    p[1].files.push(("romfs/..\\..\\x".into(), vec![1]));
    assert!(matches!(kind(&f.put("a.nup", &nup(&p, false))), Some(Kind::Damaged(_))));
}

/// A folder that lies in itself: refused, not walked for ever.
#[test]
fn a_container_whose_folders_go_round() {
    let f = Folder::new("round");
    let good = nup(&whole(VERSION), false);
    let toc = u64::from_le_bytes(good[0x10..0x18].try_into().unwrap()) as usize;
    let word = |at: usize| u32::from_le_bytes(good[0x80 + at..][..4].try_into().unwrap()) as usize;
    let (dirs, files, names) = (word(8), word(0x10), word(0x18));
    let slots = 0x30 + 0x40 * word(4) + 0x18 * dirs + 0x50 * files;
    for at in (slots..names).step_by(4) {
        for d in 0..dirs {
            let mut b = good.clone();
            b[0x80 + at..][..4].copy_from_slice(&(d as u32).to_le_bytes());
            let sum = Sha256::digest(&b[0x80..0x80 + toc]);
            b[0x18..0x38].copy_from_slice(&sum);
            let _ = Dump::open(&f.put("a.nup", &b));
        }
    }
}

#[test]
fn every_byte_of_the_table_may_be_wrong() {
    let f = Folder::new("fuzz");
    let good = nup(&whole(VERSION), false);
    let toc = u64::from_le_bytes(good[0x10..0x18].try_into().unwrap()) as usize;
    for k in (0..toc).step_by(3) {
        let mut b = good.clone();
        b[0x80 + k] ^= 0xFF;
        let sum = Sha256::digest(&b[0x80..0x80 + toc]);
        b[0x18..0x38].copy_from_slice(&sum);
        if let Ok(d) = Dump::open(&f.put("a.nup", &b)) {
            for n in d.files.keys() {
                let _ = d.whole(n);
            }
        }
    }
}

#[test]
fn folders() {
    let f = Folder::new("folder");
    for (n, b) in game_files() {
        f.put(&format!("updates/{VERSION}/{n}"), &b);
    }
    f.put("base/exefs/main", b"old");
    f.put(&format!("dlc/{:016x}/0/romfs/dlc_07_music", GAME + 0x1007), b"");
    // the top folder, the update's own, one inside it: all the same dump
    for at in ["", &format!("updates/{VERSION}"), &format!("updates/{VERSION}/romfs")] {
        let d = Dump::open(&f.0.join(at)).unwrap_or_else(|e| panic!("{at}: {e}"));
        assert_eq!((d.version, d.files.len()), (VERSION, 23), "{at}");
        assert_eq!(d.addons, [(7, "dlc_07_music".to_string())], "{at}");
    }
    // a newer update beside it changes nothing
    f.put("updates/327680/exefs/main", b"newer");
    f.put("updates/327680/romfs/x", b"");
    assert_eq!(Dump::open(&f.0).unwrap().version, VERSION);
    // another game in the same shape, and a bare folder of it
    let mut b = program();
    b[0x41] ^= 1;
    f.put(&format!("updates/{VERSION}/exefs/main"), &b);
    assert_eq!(kind(&f.0), Some(Kind::OtherGame(0)));
    let g = Folder::new("bare");
    for (n, b) in game_files() {
        g.put(&n, &b);
    }
    assert_eq!(Dump::open(&g.0).unwrap().version, VERSION);
    assert_eq!(Dump::open(&g.0.join("romfs")).unwrap().files.len(), 23);
    g.put("exefs/main", &b);
    assert_eq!(kind(&g.0), Some(Kind::OtherVersion(0)));
    let e = Folder::new("empty");
    e.put("readme.txt", b"hello");
    assert_eq!(kind(&e.0), Some(Kind::NotADump));
    assert!(Dump::open(&e.0.join("nowhere")).is_err());
}
