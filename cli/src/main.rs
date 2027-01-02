//! The builder without its window: the same engine, the same file. Started without a word (by a double click) it asks for what it needs.
//!   p3r-cli <dump: a .nup or a folder> [--keys <prod.keys>] [--out <folder>] [--icon <JPEG of 256x256>] [--update] [--voices en|ja|both] [--original-films] [--loose] [--parts <folder>] [--home <folder with port and bin>] [--seals <file>]
//!   p3r-cli --mod <a mod: its folder, .7z, .zip or .pak> [more of them] [--out <the card, or a folder>]
//!   p3r-cli --saves [saves of the PC version: files, their folder, .7z or .zip] [--out <the card, or a folder>]   without any: those of the game on this computer
//! --parts <folder>: lay the port's finished files out there too; --reuse: take the shaders and the models that lie there already (the port and the
//! dump must be the same as then). --update: only the port, for a console that has the game from before. --title <number>: a second title for trying things out.

use std::io::{IsTerminal, Write};
use std::path::{Path, PathBuf};
use std::sync::Mutex;
use std::sync::atomic::AtomicBool;
use std::time::Instant;

use engine::build::{Kept, Order, Progress, run};
use engine::saves;
use engine::small::{Choice, Voices};

const STEPS: [&str; 6] = ["dump", "game code", "shaders", "models", "packing", "final check"];

fn main() {
    let mut all: Vec<String> = std::env::args().skip(1).collect();
    let alone = all.is_empty() && std::io::stdin().is_terminal();
    if alone {
        all = talk();
    }
    match all.first().map(String::as_str) {
        Some("--mod") => end(alone, mods(&all[1..])),
        Some("--saves") => end(alone, saves(&all[1..])),
        _ => {}
    }
    let mut dump = None;
    let (mut keys, mut out, mut icon, mut home, mut parts, mut whole, mut title, mut reuse, mut seals) = (None, PathBuf::from("."), None, None, None, true, None, false, None);
    let mut small = Choice::default();
    let mut a = all.into_iter();
    while let Some(x) = a.next() {
        let mut next = || a.next().unwrap_or_else(|| usage());
        match x.as_str() {
            "--keys" => keys = Some(PathBuf::from(next())),
            "--out" => out = next().into(),
            "--icon" => icon = Some(std::fs::read(next()).ok().filter(|b| engine::icon::fits(b)).unwrap_or_else(|| usage())),
            "--home" => home = Some(PathBuf::from(next())),
            "--update" => whole = false,
            "--reuse" => reuse = true,
            "--voices" => small.voices = match next().as_str() { "en" => Voices::English, "ja" => Voices::Japanese, "both" => Voices::Both, _ => usage() },
            "--original-films" => small.films = false,
            "--loose" => small.loose = true,
            "--title" => title = Some(u64::from_str_radix(&next(), 16).unwrap_or_else(|_| usage())),
            "--parts" => parts = Some(PathBuf::from(next())),
            "--seals" => seals = Some(PathBuf::from(next())),
            _ if x.starts_with("--") || dump.is_some() => usage(),
            _ => dump = Some(PathBuf::from(x)),
        }
    }
    let dump = dump.unwrap_or_else(|| usage());
    let home = home.or_else(|| std::env::current_exe().ok().and_then(|p| p.parent().map(|p| p.to_path_buf()))).unwrap_or_default();
    let (t0, last) = (Instant::now(), Mutex::new((usize::MAX, 0u64, Instant::now())));
    let tell = |p: Progress| {
        let mut l = last.lock().unwrap();
        let share = (p.part * 20.0) as u64;
        if l.0 != p.step || share != l.1 {
            if l.0 != p.step && l.0 != usize::MAX {
                println!("  {:.0} s", l.2.elapsed().as_secs_f64());
                l.2 = Instant::now();
            }
            if l.0 != p.step {
                println!("{}", STEPS[p.step]);
            }
            if p.of > 0 && share > 0 {
                println!("  {} %", share * 5);
            }
            (l.0, l.1) = (p.step, share);
        }
    };
    let mut kept = match &parts {
        Some(p) if reuse => Kept::from(&dump, p),
        _ => Kept::default(),
    };
    let order = Order { dump, keys, out, port: home.join("port"), tools: home.join("bin"), icon, whole, small, title, parts, seals };
    match run(&order, &mut kept, &AtomicBool::new(false), &tell) {
        Ok(m) => {
            println!("done in {:.0} s: {} ({} bytes)", t0.elapsed().as_secs_f64(), m.file.display(), m.size);
            println!("{} parts compared with the reference, {} came out otherwise {:?}", m.known, m.other.len(), m.other);
            if alone {
                println!("\nPut that file on the card of your Switch and install it there.");
            }
            end(alone, Ok(()))
        }
        Err(e) => end(alone, Err(e.to_string())),
    }
}

/// The last words. Started by a double click the window stays until they are read.
fn end(alone: bool, r: Result<(), String>) -> ! {
    if let Err(e) = &r {
        eprintln!("{e}");
    }
    if alone {
        ask("Enter closes this window");
    }
    std::process::exit(r.is_err() as i32)
}

fn ask(what: &str) -> String {
    print!("{what}\n> ");
    let (_, mut s) = (std::io::stdout().flush(), String::new());
    if std::io::stdin().read_line(&mut s).unwrap_or(0) == 0 {
        std::process::exit(2); // (the window is being closed)
    }
    println!();
    s.trim().into()
}

/// One of a few; nothing but Enter is the first.
fn choose(what: &str, of: &[&str]) -> usize {
    let list: String = of.iter().enumerate().map(|(i, s)| format!("\n  {}  {s}", i + 1)).collect();
    loop {
        let a = ask(&format!("{what}{list}"));
        match a.parse::<usize>() {
            _ if a.is_empty() => return 0,
            Ok(n) if (1..=of.len()).contains(&n) => return n - 1,
            _ => println!("1 to {}, or Enter for the first.\n", of.len()),
        }
    }
}

/// The same words as on a command line, asked for one after the other.
fn talk() -> Vec<String> {
    println!("0x1A P3R\nPersona 3 Reload on the first Nintendo Switch, from your own dump of the Switch 2 version.\n");
    let own = if saves::find().is_empty() { "" } else { "\nEnter alone: the saves of the game on this computer." };
    let (kind, dump) = loop {
        let p = dropped(&ask(&format!("Drag your dump into this window, a .nup or a folder with exefs and romfs, and press Enter.\nA mod, or saves of the PC version, go onto the card of the Switch the same way.{own}")));
        if p.is_empty() && !own.is_empty() {
            return vec!["--saves".into(), "--out".into(), folder(CARD)];
        }
        if !p.is_empty() && Path::new(&p).exists() {
            break (kind(Path::new(&p)), p);
        }
        println!("There is nothing at \"{p}\".\n");
    };
    if !kind.is_empty() {
        return vec![kind.into(), dump, "--out".into(), folder(CARD)];
    }
    let mut a = vec![dump];
    if choose("What to build?", &["The whole game", "The port alone, for a Switch that has the game from before"]) == 1 {
        a.push("--update".into());
    } else {
        if let n @ 1.. = choose("Voices?", &["Both", "English", "Japanese"]) {
            a.extend(["--voices", ["en", "ja"][n - 1]].map(String::from));
        }
        if choose("Videos?", &["Compressed: a smaller game, no difference to be seen", "Original"]) == 1 {
            a.push("--original-films".into());
        }
    }
    a.extend(["--out".into(), folder("Where to? Drag a folder here")]);
    a
}

const CARD: &str = "Where to? Drag the card of the Switch here";

fn folder(what: &str) -> String {
    loop {
        let p = dropped(&ask(&format!("{what}, or press Enter for the folder this program lies in.")));
        let at = if p.is_empty() { std::env::current_exe().ok().and_then(|p| p.parent().map(Path::to_path_buf)).unwrap_or_default() } else { p.into() };
        if at.is_dir() {
            return at.to_string_lossy().into_owned();
        }
        println!("There is no folder \"{}\".\n", at.display());
    }
}

/// What was dragged in, as the word for it on a command line: saves, a mod, or else a dump.
fn kind(p: &Path) -> &'static str {
    let room = room();
    let found = saves_in(&[p.into()], &room);
    let _ = std::fs::remove_dir_all(&room);
    if !found.is_empty() {
        "--saves"
    } else if engine::mods::may_be(p) {
        "--mod"
    } else {
        ""
    }
}

/// What a terminal makes of a file that is dragged into it: quotes around it, or a backslash before every space (never on Windows, where that is what parts folders).
fn dropped(s: &str) -> String {
    for q in ["'", "\""] {
        if let Some(t) = s.strip_prefix(q).and_then(|t| t.strip_suffix(q)) {
            return t.replace("'\\''", "'");
        }
    }
    if cfg!(windows) { s.into() } else { plain(s) }
}

fn plain(s: &str) -> String {
    let (mut o, mut c) = (String::new(), s.chars());
    while let Some(x) = c.next() {
        o.push(if x == '\\' { c.next().unwrap_or(x) } else { x });
    }
    o
}

/// What is to go, and where to.
fn parted(a: &[String]) -> (Vec<PathBuf>, PathBuf) {
    let at = a.iter().position(|x| x == "--out");
    let out = at.map_or_else(|| ".".into(), |i| a.get(i + 1).map(PathBuf::from).unwrap_or_else(|| usage()));
    (a[..at.unwrap_or(a.len())].iter().map(PathBuf::from).collect(), out)
}

/// A place for what is unpacked on the way.
fn room() -> PathBuf {
    std::env::temp_dir().join(format!("0x1A-P3R-{}", std::process::id()))
}

fn put(f: &Path, b: &engine::mods::Body) -> Result<(), String> {
    let done = std::fs::create_dir_all(f.parent().unwrap_or(f)).and_then(|_| match b {
        engine::mods::Body::Bytes(b) => std::fs::write(f, b),
        engine::mods::Body::File(from, _) => std::fs::rename(from, f),
    });
    done.map_err(|e| format!("{}: {e}", f.display()))
}

/// Mods for the PC, laid down as they have to lie on the card.
fn mods(a: &[String]) -> Result<(), String> {
    let (all, out) = parted(a);
    if all.is_empty() {
        usage();
    }
    for p in all {
        let sorry = |w: engine::mods::Wrong| format!("{}: {}", p.display(), w.told());
        let found = engine::mods::look(&p).map_err(sorry)?;
        // (what there is to choose from besides is the window's to ask for)
        let mut want: Vec<_> = found.iter().filter(|m| m.on || m.clothes.is_some()).collect();
        want.sort_by_key(|m| std::cmp::Reverse(m.rank));
        let room = out.join(format!("mod-{}", std::process::id()));
        let laid = engine::mods::make_all(&want, &room, &|_, _| ()).map_err(sorry).and_then(|made| {
            for m in made {
                let d = out.join(engine::mods::PLACE).join(&m.folder);
                for (n, b) in &m.files {
                    put(&d.join(n), b)?;
                }
                println!("{}{}", d.display(), if m.part { " (some of it runs only on a PC)" } else { "" });
            }
            Ok(())
        });
        let _ = std::fs::remove_dir_all(&room);
        laid?;
    }
    Ok(())
}

/// The saves in what was given: files of them, the folder they lie in, or an archive.
fn saves_in(all: &[PathBuf], room: &Path) -> Vec<saves::Save> {
    let found = saves::given(all);
    if !found.is_empty() {
        return found;
    }
    let packed = all.iter().enumerate().filter(|(_, p)| p.extension().is_some_and(|e| e.eq_ignore_ascii_case("zip") || e.eq_ignore_ascii_case("7z")));
    packed.flat_map(|(i, p)| saves::inside(p, &room.join(i.to_string()))).collect()
}

/// Saves of the PC version, or of another console, laid where the port takes them from.
fn saves(a: &[String]) -> Result<(), String> {
    let ((all, out), room) = (parted(a), room());
    let found = if all.is_empty() { saves::find() } else { saves_in(&all, &room) };
    let made: Vec<_> = found.iter().filter_map(|s| Some((s, saves::console(s)?))).collect();
    let _ = std::fs::remove_dir_all(&room);
    if made.is_empty() {
        return Err("There is no save of the game.".into());
    }
    let d = out.join(saves::PLACE);
    for (s, (name, b)) in made {
        put(&d.join(&name), &b.into())?;
        println!("{name}: {}/{}, level {}, {} h {} min", s.month, s.day, s.level, s.played / 3600, s.played / 60 % 60);
    }
    println!("{}\nAt the next start they are in the game's list; a slot that is taken is never written over.", d.display());
    Ok(())
}

fn usage() -> ! {
    eprintln!("p3r-cli <dump: a .nup or a folder> [--keys <prod.keys>] [--out <folder>] [--icon <JPEG of 256x256>] [--update] [--voices en|ja|both] [--original-films] [--loose] [--parts <folder>] [--home <folder with port and bin>] [--seals <file>]");
    eprintln!("p3r-cli --mod <a mod: its folder, .7z, .zip or .pak> [more of them] [--out <the card, or a folder>]");
    eprintln!("p3r-cli --saves [saves of the PC version: files, their folder, .7z or .zip] [--out <the card, or a folder>]");
    std::process::exit(2)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_dragged_file() {
        assert_eq!(dropped("'/home/a b/it'\\''s here.nup'"), "/home/a b/it's here.nup");
        assert_eq!(dropped("\"C:\\my dump\\P3R.nup\""), "C:\\my dump\\P3R.nup");
        assert_eq!(plain("/Volumes/My\\ Dump/P3R\\ \\(1\\).nup"), "/Volumes/My Dump/P3R (1).nup");
        assert_eq!(dropped("/plain/way"), "/plain/way");
    }

    #[test]
    fn a_dump_is_not_taken_for_a_mod() {
        let d = std::env::temp_dir().join(format!("p3r-kind-{}", std::process::id()));
        for (n, want) in [("dump/exefs", ""), ("dump/romfs", ""), ("mod/P3R", "--mod")] {
            std::fs::create_dir_all(d.join(n)).unwrap();
            assert_eq!(kind(&d.join(n.split('/').next().unwrap())), want);
        }
        std::fs::write(d.join("game.nup"), b"PFS0").unwrap();
        std::fs::write(d.join("mod.pak"), b"").unwrap();
        assert_eq!((kind(&d.join("game.nup")), kind(&d.join("mod.pak"))), ("", "--mod"));
        std::fs::remove_dir_all(&d).unwrap();
    }
}
