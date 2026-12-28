//! The builder without its window: the same engine, the same file.
//!   p3r-cli <dump: a .nup or a folder> [--keys <prod.keys>] [--out <folder>] [--icon <JPEG of 256x256>] [--update] [--parts <folder>] [--home <folder with port and bin>] [--seals <file>]
//! --parts <folder>: lay the port's finished files out there too; --reuse: take the shaders and the models that lie there already (the port and the
//! dump must be the same as then). --update: only the port, for a console that has the game from before. --title <number>: a second title for trying things out.

use std::path::PathBuf;
use std::sync::Mutex;
use std::sync::atomic::AtomicBool;
use std::time::Instant;

use engine::build::{Kept, Order, Progress, run};

const STEPS: [&str; 6] = ["dump", "game code", "shaders", "models", "packing", "final check"];

fn main() {
    let mut dump = None;
    let (mut keys, mut out, mut icon, mut home, mut parts, mut whole, mut title, mut reuse, mut seals) = (None, PathBuf::from("."), None, None, None, true, None, false, None);
    let mut a = std::env::args().skip(1);
    while let Some(x) = a.next() {
        let mut next = || a.next().unwrap_or_else(|| usage());
        match x.as_str() {
            "--keys" => keys = Some(PathBuf::from(next())),
            "--out" => out = next().into(),
            "--icon" => icon = Some(std::fs::read(next()).ok().filter(|b| engine::icon::fits(b)).unwrap_or_else(|| usage())),
            "--home" => home = Some(PathBuf::from(next())),
            "--update" => whole = false,
            "--reuse" => reuse = true,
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
    let order = Order { dump, keys, out, port: home.join("port"), tools: home.join("bin"), icon, whole, title, parts, seals };
    match run(&order, &mut kept, &AtomicBool::new(false), &tell) {
        Ok(m) => {
            println!("done in {:.0} s: {} ({} bytes)", t0.elapsed().as_secs_f64(), m.file.display(), m.size);
            println!("{} parts compared with the reference, {} came out otherwise {:?}", m.known, m.other.len(), m.other);
        }
        Err(e) => {
            eprintln!("{e}");
            std::process::exit(1);
        }
    }
}

fn usage() -> ! {
    eprintln!("p3r-cli <dump: a .nup or a folder> [--keys <prod.keys>] [--out <folder>] [--icon <JPEG of 256x256>] [--update] [--parts <folder>] [--home <folder with port and bin>] [--seals <file>]");
    std::process::exit(2)
}
