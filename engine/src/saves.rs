//! The player's own saves: found on this computer, looked into, made into the console's. What a save is made of stands in
//! runtime/src/common/save_steam.c: the port itself reads them with the same code.

use std::path::{Path, PathBuf};

#[repr(C)]
#[derive(Clone, Copy, Default)]
struct Head {
    slot: u32,
    month: u32,
    day: u32,
    level: u32,
    played: u32,
}

unsafe extern "C" {
    fn o2n_save_kind(d: *const u8, n: usize) -> i32;
    fn o2n_save_head(d: *const u8, n: usize, h: *mut Head) -> bool;
    fn o2n_save_from_steam(d: *const u8, n: usize, when: u32, out: *mut usize, why: *mut *const std::ffi::c_char) -> *mut u8;
    fn o2n_save_rename(d: *mut u8, n: usize, to: *const std::ffi::c_char) -> bool;
    fn free(p: *mut std::ffi::c_void);
}

/// No save of the game comes near it.
const MOST: u64 = 4 << 20;

#[derive(Clone, Debug)]
pub struct Save {
    pub path: PathBuf,
    pub slot: u32,
    pub month: u32,
    pub day: u32,
    pub level: u32,
    /// Seconds.
    pub played: u32,
}

/// What a file is a save of, if it is one of this game, from a PC or from a console: one that the console will have, and nothing else.
pub fn read(path: &Path) -> Option<Save> {
    let m = path.metadata().ok()?;
    if !m.is_file() || m.len() > MOST {
        return None;
    }
    let d = std::fs::read(path).ok()?;
    let h = head(&d)?;
    // a save copied to another place by hand still has its old one inside: the game goes by the file's name
    let slot = named(path).filter(|n| (*n > 1000) == (h.slot > 1000)).unwrap_or(h.slot);
    let s = Save { path: path.into(), slot, month: h.month, day: h.day, level: h.level, played: h.played };
    // 1 to 15, and 1001 to 1015 for the second story: the port passes over any other (runtime/src/runtime/saves.c)
    (matches!(slot % 1000, 1..=15) && slot < 2000 && console(&s).is_some()).then_some(s)
}

fn head(d: &[u8]) -> Option<Head> {
    let mut h = Head::default();
    unsafe { o2n_save_head(d.as_ptr(), d.len(), &mut h) }.then_some(h)
}

/// The slot in a file's name: "SaveData007.sav", "SaveData1003".
fn named(path: &Path) -> Option<u32> {
    let name = path.file_name()?.to_str()?.to_lowercase();
    let n = name.strip_suffix(".sav").unwrap_or(&name).strip_prefix("savedata")?;
    let v = n.parse().ok().filter(|v| *v > 0)?;
    (n == format!("{v:03}")).then_some(v)
}

/// The saves among some files and in some folders, by their slots. Of several of one slot the one the game itself opens, by its name; without such a
/// name, the one last written to.
pub fn given(paths: &[PathBuf]) -> Vec<Save> {
    let inside = |p: &PathBuf| std::fs::read_dir(p).into_iter().flatten().flatten().map(|e| e.path());
    let mut all: Vec<Save> = paths.iter().flat_map(|p| if p.is_dir() { inside(p).collect() } else { vec![p.clone()] }).filter_map(|p| read(&p)).collect();
    all.sort_by_cached_key(|s| (s.slot, named(&s.path).is_none(), std::cmp::Reverse(newest(s))));
    all.dedup_by_key(|s| s.slot);
    all
}

/// Are there saves among these names of files?
pub fn among_names(names: &[&str]) -> bool {
    names.iter().any(|n| named(Path::new(n.rsplit(['/', '\\']).next().unwrap_or(n))).is_some() && n.to_ascii_lowercase().ends_with(".sav"))
}

/// The saves in an archive, or anywhere below a folder; `to`: where they lie until they are wanted.
pub fn inside(p: &Path, to: &Path) -> Vec<Save> {
    given(&crate::mods::pulled(p, ".sav", to))
}

fn newest(s: &Save) -> Option<std::time::SystemTime> {
    s.path.metadata().and_then(|m| m.modified()).ok()
}

/// The saves of the PC's own game, whichever shop it came from: of all places it keeps them in, the one last written to.
pub fn find() -> Vec<Save> {
    let env = |v: &str| std::env::var_os(v).map(PathBuf::from);
    let (roaming, local) = (env("APPDATA"), env("LOCALAPPDATA"));
    let mut steam: Vec<_> = [&roaming, &local].into_iter().flatten().map(|d| d.join("SEGA/P3R")).collect();
    if !cfg!(windows) {
        steam.extend(env("HOME").iter().flat_map(|h| proton(h)));
    }
    among(&steam, &local.map(|d| d.join("Packages")).unwrap_or_default())
}

/// On Linux, the Steam Deck among it, Steam gives the game a small Windows of its own, in whichever of its libraries the game lies.
fn proton(home: &Path) -> Vec<PathBuf> {
    let own = [".local/share/Steam", ".steam/steam", ".var/app/com.valvesoftware.Steam/.local/share/Steam"].map(|d| home.join(d));
    let mut all = own.to_vec();
    for s in &own {
        let list = std::fs::read_to_string(s.join("steamapps/libraryfolders.vdf")).unwrap_or_default();
        all.extend(list.lines().filter_map(|l| l.trim().strip_prefix("\"path\"")?.trim().strip_prefix('"')?.strip_suffix('"').map(PathBuf::from)));
    }
    all.iter().map(|s| s.join("steamapps/compatdata/2161700/pfx/drive_c/users/steamuser/AppData/Roaming/SEGA/P3R")).collect()
}

fn among(steam: &[PathBuf], packages: &Path) -> Vec<Save> {
    let mut places = Vec::new();
    for d in steam {
        let mut dirs = Vec::new();
        below(d, 3, &mut dirs);
        places.extend(dirs.into_iter().map(|d| vec![d]));
    }
    // the Microsoft Store's: a folder for each player, and in it one for each thing kept
    let inside = |d: &Path| std::fs::read_dir(d).into_iter().flatten().flatten();
    for e in inside(packages).filter(|e| e.file_name().to_string_lossy().starts_with("SEGA")) {
        for player in inside(&e.path().join("SystemAppData/wgs")) {
            let mut dirs = Vec::new();
            below(&player.path(), 2, &mut dirs);
            places.push(dirs);
        }
    }
    places.iter().map(|d| given(d)).filter(|s| !s.is_empty()).max_by_key(|s| s.iter().filter_map(newest).max()).unwrap_or_default()
}

fn below(dir: &Path, deep: u32, out: &mut Vec<PathBuf>) {
    if dir.is_dir() {
        out.push(dir.into());
        if deep > 0 {
            for e in std::fs::read_dir(dir).into_iter().flatten().flatten() {
                below(&e.path(), deep - 1, out);
            }
        }
    }
}

/// The file as the console keeps it, and its name there.
pub fn console(s: &Save) -> Option<(String, Vec<u8>)> {
    let mut d = std::fs::read(&s.path).ok()?;
    let name = format!("SaveData{:03}", s.slot);
    if unsafe { o2n_save_kind(d.as_ptr(), d.len()) } == 2 {
        let (mut n, mut why) = (0usize, std::ptr::null());
        unsafe {
            let p = o2n_save_from_steam(d.as_ptr(), d.len(), 0, &mut n, &mut why);
            if p.is_null() {
                return None;
            }
            d = std::slice::from_raw_parts(p, n).to_vec();
            free(p.cast());
        }
    }
    if head(&d)?.slot != s.slot {
        let to = std::ffi::CString::new(name.as_str()).ok()?;
        unsafe { o2n_save_rename(d.as_mut_ptr(), d.len(), to.as_ptr()) }.then_some(())?;
    }
    Some((name, d))
}

/// Where the port looks for saves on the console's card.
pub const PLACE: &str = "switch/ounce2nx/games/p3r/save-import";

#[cfg(test)]
mod tests {
    use super::*;

    fn folder(dir: &Path) -> Vec<Save> {
        given(&[dir.into()])
    }

    fn string(o: &mut Vec<u8>, s: &str) {
        o.extend((s.len() as u32 + 1).to_le_bytes());
        o.extend(s.as_bytes());
        o.push(0);
    }

    fn number(o: &mut Vec<u8>, name: &str, kind: &str, index: u32, v: u32) {
        string(o, name);
        string(o, kind);
        o.extend(4u32.to_le_bytes());
        o.extend(index.to_le_bytes());
        o.push(0);
        o.extend(v.to_le_bytes());
    }

    /// The block of the field: its numbers, and where the first of its five transforms lies in the area made up here.
    const FIELD: u32 = 0xD20;
    const FIRST: u32 = 122 + 0xCD0;

    /// Where the first page to go back to begins; twelve numbers about it stand before.
    const BACK: u32 = 32780;

    /// A Steam save made up here: the head, one page of four blocks, its end, and a page to go back to.
    fn steam() -> Vec<u8> {
        locked(plain())
    }

    fn plain() -> Vec<u8> {
        let mut o = b"GVAS".to_vec();
        o.extend([0u8; 18]);
        string(&mut o, "++UE4+Release-4.27");
        o.extend(3u32.to_le_bytes());
        o.extend(0u32.to_le_bytes());
        string(&mut o, "/Script/xrd777.XRD777SaveGame");
        let mut h = Vec::new();
        string(&mut h, "SaveSlotName");
        string(&mut h, "StrProperty");
        h.extend(16u32.to_le_bytes());
        h.extend(0u32.to_le_bytes());
        h.push(0);
        string(&mut h, "SaveData007");
        number(&mut h, "Month", "IntProperty", 0, 5);
        number(&mut h, "Day", "IntProperty", 0, 15);
        number(&mut h, "PlayerLevel", "UInt32Property", 0, 42);
        number(&mut h, "PlayTime", "UInt32Property", 0, 30 * 3600);
        string(&mut h, "None");
        string(&mut o, "SaveDataHeadder");
        string(&mut o, "StructProperty");
        o.extend((h.len() as u32).to_le_bytes());
        o.extend(0u32.to_le_bytes());
        string(&mut o, "SaveGameHeadder");
        o.extend([0u8; 17]);
        o.extend(&h);
        // {0x10000: 0x180 bytes}, {0x10005: 64 bytes, all bits on}, {0x10031: the field}, {0x10200: the settings}, the end
        let mut w = vec![(0, 5), (1, 0x10000), (2, 1), (3, 0x180), (4, 77), (100, 0x10005), (101, 1), (102, 64)];
        w.extend((103..119).map(|i| (i, u32::MAX)));
        // the field: a number before the hero's place, and in each of the five ten numbers, the PC's hole after the seventh
        w.extend([(119, 0x10031), (120, 1), (121, 4 * FIELD), (FIRST - 1, 11)]);
        for s in 0..5 {
            w.extend((0..7).chain(8..11).map(|i| (FIRST + 16 * s + i, 1000 * (s + 1) + i)));
            w.extend([(FIRST + 16 * s + 12, 13), (FIRST + 16 * s + 13, 14)]);
        }
        let on = FIELD + 3;
        w.extend([(on + 119, 0x10200), (on + 120, 1), (on + 121, 0x810), (on + 200, 9), (on + 638, 0xF0F0F0F0)]);
        w.extend((0..12).map(|i| (BACK - 12 + i, 60 + i)));
        w.extend([(BACK, 5), (BACK + 1, 0x20000), (BACK + 2, 1), (BACK + 3, 0x180), (BACK + 4, 78), (BACK + 100, 0xF0F0F0F0)]);
        for (i, v) in w {
            number(&mut o, "SaveDataArea", "UInt32Property", i, v);
        }
        string(&mut o, "None");
        o.extend([0u8; 4]);
        o
    }

    /// Locked as Steam's are: the way there is the way back with the two steps changed about.
    fn locked(o: Vec<u8>) -> Vec<u8> {
        let key = b"ae5zeitaix1joowooNgie3fahP5Ohph";
        o.iter().enumerate().map(|(i, b)| ((b >> 4 & 3) | (b & 3) << 4 | (b & 0xCC)) ^ key[i % key.len()]).collect()
    }

    #[test]
    fn a_copy_beside_a_save_is_not_taken_for_it() {
        let dir = std::env::temp_dir().join(format!("p3r-copies-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let put = |name: &str, old: u64| {
            std::fs::write(dir.join(name), steam()).unwrap();
            let t = std::time::SystemTime::now() - std::time::Duration::from_secs(old);
            std::fs::File::options().write(true).open(dir.join(name)).unwrap().set_modified(t).unwrap();
        };
        // without its own name (the Microsoft Store's have none): the newest, whatever order the folder gives
        for i in 0..8 {
            put(&format!("{i}"), if i == 5 { 10 } else { 1000 + i });
        }
        assert_eq!(folder(&dir)[0].path, dir.join("5"));
        // with it: that one
        put("SaveData007 - Copy.sav", 5);
        put("SaveData007.sav", 500);
        let all = folder(&dir);
        assert_eq!((all.len(), &all[0].path), (1, &dir.join("SaveData007.sav")));
        // copied to another place: that place, and its name inside as well
        put("SaveData012.sav", 5);
        let all = folder(&dir);
        assert_eq!(all.iter().map(|s| s.slot).collect::<Vec<_>>(), [7, 12]);
        let (name, d) = console(&all[1]).unwrap();
        assert_eq!((name.as_str(), super::head(&d).unwrap().slot), ("SaveData012", 12));
        // some of them in hand, not the folder
        assert_eq!(given(&[dir.join("SaveData012.sav"), dir.join("SaveData007.sav")]).len(), 2);
        // the console has no such place
        put("SaveData016.sav", 5);
        assert_eq!(folder(&dir).len(), 2);
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn the_microsoft_stores_lie_in_a_folder_each() {
        let dir = std::env::temp_dir().join(format!("p3r-store-{}", std::process::id()));
        let player = dir.join("Packages/SEGAofAmericaInc.x_y/SystemAppData/wgs/000901F_0");
        for (folder, slot) in [("A1", "SaveData003"), ("B2", "SaveData001"), ("C3", "SaveData002")] {
            std::fs::create_dir_all(player.join(folder)).unwrap();
            let mut d = plain();
            let at = d.windows(11).position(|b| b == b"SaveData007").unwrap();
            d[at..at + 11].copy_from_slice(slot.as_bytes());
            std::fs::write(player.join(folder).join("container.1"), [1u8; 200]).unwrap();
            std::fs::write(player.join(folder).join("0A1B2C3D4E5F"), d).unwrap();
        }
        let all = among(&[dir.join("none")], &dir.join("Packages"));
        assert_eq!(all.iter().map(|s| s.slot).collect::<Vec<_>>(), [1, 2, 3]);
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn steams_own_windows_on_linux() {
        let dir = std::env::temp_dir().join(format!("p3r-proton-{}", std::process::id()));
        let card = dir.join("card");
        let apps = dir.join(".local/share/Steam/steamapps");
        std::fs::create_dir_all(&apps).unwrap();
        std::fs::write(apps.join("libraryfolders.vdf"), format!("\"libraryfolders\"\n{{\n\t\"1\"\n\t{{\n\t\t\"path\"\t\t\"{}\"\n\t}}\n}}\n", card.display())).unwrap();
        let player = card.join("steamapps/compatdata/2161700/pfx/drive_c/users/steamuser/AppData/Roaming/SEGA/P3R/Steam/765");
        std::fs::create_dir_all(&player).unwrap();
        std::fs::write(player.join("SaveData007.sav"), steam()).unwrap();
        assert_eq!(among(&proton(&dir), &dir.join("none")).iter().map(|s| s.slot).collect::<Vec<_>>(), [7]);
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn a_steam_save_becomes_the_consoles() {
        let dir = std::env::temp_dir().join(format!("p3r-saves-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("SaveData007.sav"), steam()).unwrap();
        std::fs::write(dir.join("notes.txt"), b"nothing of the kind, but long enough to be looked at: it must be passed over without a word").unwrap();
        let all = folder(&dir);
        assert_eq!(all.len(), 1);
        let s = &all[0];
        assert_eq!((s.slot, s.month, s.day, s.level, s.played), (7, 5, 15, 42, 3600));
        let (name, d) = console(s).unwrap();
        assert_eq!(name, "SaveData007");
        let at = d.len() - 9 - 4 - 917_888;
        let w = |i: usize| u32::from_le_bytes(d[at + 4 * i..][..4].try_into().unwrap());
        assert_eq!((w(0), w(4), w(103)), (5, 77, u32::MAX));
        // the ninth add-on's mark is out, the settings are the console's, the end has moved up
        assert_eq!(w(103 + 5), u32::MAX ^ 1 << 7);
        let on = FIELD as usize + 3;
        assert_eq!((w(on + 119), w(on + 121), w(on + 123)), (0x10201, 0x10, 1_700_003_600));
        assert_eq!(w(on + 126), 0xF0F0F0F0);
        // the hero stands as on the console: the turn and the place as they were, the scale right behind them, and nothing else has moved
        assert_eq!((w(119), w(121), w(FIRST as usize - 1)), (0x10031, 4 * FIELD, 11));
        for s in 0..5 {
            let got: Vec<u32> = (0..16).map(|i| w(FIRST as usize + 16 * s + i)).collect();
            let v = 1000 * (s as u32 + 1);
            assert_eq!(got, [v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6, v + 8, v + 9, v + 10, 0, 0, 13, 14, 0, 0], "transform {s}");
        }
        // the page to go back to, and what the game lists it by
        let back: Vec<u32> = (0..17).map(|i| w(BACK as usize - 12 + i)).collect();
        assert_eq!(back, [60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 71, 5, 0x20000, 1, 0x180, 78]);
        // what came out is a save as well, and goes through as it is
        std::fs::write(dir.join("SaveData007"), &d).unwrap();
        assert_eq!(console(&read(&dir.join("SaveData007")).unwrap()).unwrap().1, d);
        // the PC's form without Steam's lock is made over as well
        std::fs::write(dir.join("SaveData007"), plain()).unwrap();
        assert!(console(&read(&dir.join("SaveData007")).unwrap()).unwrap().1 == d);
        // cut short: refused, not guessed at
        let whole = steam();
        std::fs::write(dir.join("SaveData008.sav"), &whole[..whole.len() - 100]).unwrap();
        assert!(read(&dir.join("SaveData008.sav")).is_none());
        std::fs::write(dir.join("SaveData008.sav"), &d[..d.len() - 100]).unwrap();
        assert!(read(&dir.join("SaveData008.sav")).is_none());
        // the page of the save itself begins with something else: refused, not left empty
        let mut other = plain();
        let at = other.windows(4).position(|b| b == 0x180u32.to_le_bytes()).unwrap();
        other[at] = 0x84;
        std::fs::write(dir.join("SaveData008.sav"), locked(other)).unwrap();
        assert!(read(&dir.join("SaveData008.sav")).is_none());
        std::fs::remove_dir_all(&dir).unwrap();
    }
}
