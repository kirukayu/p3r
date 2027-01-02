//! For whoever makes the pictures of the window: every state of it, drawn into a file, and a film of a build that is only acted. None of this is in the
//! released program: it is built with `--features pictures` only.

use super::*;
use crate::gfx::{Kit, Surface};
use crate::scene::{H, Id, Moving, Page, Scene, State, W};
use windows::core::Result;

/// A picture as a .bmp file: rows of blue, green, red, nothing, the topmost first.
fn bmp(file: &str, w: u32, h: u32, px: &[u8]) {
    let mut out = Vec::with_capacity(54 + px.len());
    out.extend_from_slice(b"BM");
    for v in [54 + px.len() as u32, 0, 54, 40, w, (-(h as i32)) as u32, 1 | 32 << 16, 0, px.len() as u32, 2835, 2835, 0, 0] {
        out.extend_from_slice(&v.to_le_bytes());
    }
    out.extend_from_slice(px);
    let _ = std::fs::write(file, out);
}

/// `--picture <file.bmp> <state> <ru|en> <scale> [progress] [own icon]`: the window drawn into a file.
pub fn picture(a: &[String]) -> Result<()> {
    let kit = Kit::new()?;
    let get = |i: usize, d: &str| a.get(i).cloned().unwrap_or_else(|| d.to_string());
    let (file, state, lang, scale) = (get(0, "window.bmp"), get(1, "empty"), get(2, "ru"), get(3, "2").parse().unwrap_or(2.0));
    let mut scene = Scene::new(fresh(if lang == "en" { Lang::En } else { Lang::Ru }));
    scene.page = pose(&mut scene.model, &state, get(4, "0.46").parse().unwrap_or(0.46));
    scene.model.own = a.get(5).and_then(|p| own(Path::new(p)));
    scene.drag = state == "drag";
    let mut s = Surface::memory(&kit, (W, H), scale)?;
    for now in [0.0, 8.0] {
        scene.stale = true;
        scene.draw(&kit, &mut s, now)?;
    }
    bmp(&file, (W * scale).round() as u32, (H * scale).round() as u32, &s.fog.pixels()?);
    Ok(())
}

/// `--shelf <file.bmp> <ru|en> <scale> [tab] [rows down] [search] [more]`: the page of all mods as it really is now, out of the net, drawn into a file. More: `states`, the first of them at every point of their way;
/// `there`, some of them on a Switch; `one=<number>`, that mod's own page; `side=1`, its other side; `at=<state>`, how far it is; `down=<steps>` of the wheel on it; `on=<n,n>` parts pressed.
pub fn shelf(a: &[String]) -> Result<()> {
    use crate::shop::{At, Shop, Stock};
    let kit = Kit::new()?;
    let get = |i: usize, d: &str| a.get(i).cloned().unwrap_or_else(|| d.to_string());
    let more = |name: &str| a.iter().find_map(|x| x.strip_prefix(name).and_then(|r| r.strip_prefix('=')).map(str::to_string));
    let scale: f32 = get(2, "2").parse().unwrap_or(2.0);
    let mut scene = Scene::new(fresh(if get(1, "ru") == "en" { Lang::En } else { Lang::Ru }));
    (scene.page, scene.tab, scene.query) = (Page::Mods, get(3, "0").parse().unwrap_or(0), get(5, ""));
    let mut shop = Shop::open(HWND::default(), scale);
    let mut s = Surface::memory(&kit, (W, H), scale)?;
    let t = Instant::now();
    let (mut now, mut quiet, mut pressed) = (0.0, Instant::now(), false);
    let states = [At::Shop, At::Waits, At::Loads(0.62, 200), At::Stands(0.44), At::Held, At::Goes(0.4), At::There, At::Partly, At::Failed, At::Unfit];
    while t.elapsed().as_secs() < 45 {
        let before = scene.model.shelf.faces.len() + scene.model.shelf.all.len();
        shop.apply(&mut scene.model.shelf);
        let m = &mut scene.model.shelf;
        if m.faces.len() + m.all.len() != before {
            quiet = Instant::now();
        }
        if m.stock == Stock::Here
            && m.one.is_none()
            && let Some(id) = more("one").and_then(|v| v.parse().ok())
        {
            shop.visit(m, id);
            quiet = Instant::now();
        }
        if a.iter().any(|x| x == "there") && m.all.len() > 12 && m.there.is_empty() {
            let id = |n: usize| m.all[n].id;
            let there = vec![(format!("One, Hero gb{}", id(1)), true), ("Made by hand".into(), true), (format!("Two, Aigis gb{}", id(1)), true), (format!("Three gb{}", id(4)), false), (format!("Four gb{}", id(7)), true)];
            (m.there, m.switch) = (there, true);
        }
        if let Some(o) = &mut m.one
            && o.stock == Stock::Here
            && !pressed
        {
            pressed = true;
            more("on").unwrap_or_default().split(',').filter_map(|v| v.parse().ok()).for_each(|n| o.turn(n));
            let (id, side) = (o.id, more("side").map_or(0, |v| v.parse().unwrap_or(0)));
            if let Some(n) = more("at").and_then(|v| v.parse::<usize>().ok())
                && let Some(i) = m.item(id)
            {
                i.at = states[n];
            }
            scene.open(side);
            scene.draw(&kit, &mut s, now)?;
            scene.roll(more("down").and_then(|v| v.parse().ok()).unwrap_or(0.0));
        }
        if a.iter().any(|x| x == "states") && scene.model.shelf.all.len() > 12 {
            let first = scene.wanted.clone();
            for (i, at) in first.iter().zip(states) {
                scene.model.shelf.all[*i].at = at;
            }
        }
        (scene.stale, now) = (true, now + 0.1);
        if now < 0.35 && scene.shelved() {
            scene.roll(get(4, "0").parse().unwrap_or(0.0) / 0.72 / 3.0);
        }
        scene.draw(&kit, &mut s, now)?;
        if scene.shelved() || scene.visited() {
            shop.show(&mut scene.model.shelf, &scene.wanted);
        }
        if scene.model.shelf.stock != Stock::Asked && quiet.elapsed().as_secs() >= 4 && now > 3.0 {
            break;
        }
        std::thread::sleep(Duration::from_millis(40));
    }
    println!("{} mods, {} pictures, {:?}, {:.1} s", scene.model.shelf.all.len(), scene.model.shelf.faces.len(), scene.model.shelf.stock, t.elapsed().as_secs_f32());
    bmp(&get(0, "shelf.bmp"), (W * scale).round() as u32, (H * scale).round() as u32, &s.fog.pixels()?);
    Ok(())
}

/// `--carry <number> [more] [away | stand | pages]`: these mods of the list all the way onto whatever card is there, and what is heard of them on the way. `stand`: each is laid aside for three seconds in the middle; `pages`: what each has to choose from.
pub fn carry(a: &[String]) -> Result<()> {
    use crate::shop::{At, Shelf, Shop, Stock};
    let (mut s, mut shop, t) = (Shelf::default(), Shop::open(HWND::default(), 1.0), Instant::now());
    let said = |w: &str| a.iter().any(|x| x == w);
    while s.stock != Stock::Here && t.elapsed().as_secs() < 30 {
        shop.apply(&mut s);
        std::thread::sleep(Duration::from_millis(50));
    }
    let ids: Vec<u32> = a.iter().filter_map(|v| v.parse().ok()).collect();
    println!("{} mods, a card: {}, on it: {:?}", s.all.len(), s.switch, s.there);
    if said("pages") {
        for &id in &ids {
            shop.visit(&mut s, id);
            while s.one.as_ref().is_some_and(|o| o.stock == Stock::Asked) && t.elapsed().as_secs() < 60 {
                shop.apply(&mut s);
                std::thread::sleep(Duration::from_millis(30));
            }
            let Some(o) = &s.one else { continue };
            println!("{:6.1} {id}: {:?}, {} pictures, {} paragraphs", t.elapsed().as_secs_f32(), o.stock, o.pictures(), o.text.len());
            for p in &o.packs {
                println!("   {} {} MB, {:?}", p.id, p.size / 1_000_000, p.parts.iter().map(|m| (m.name.as_str(), m.on)).collect::<Vec<_>>());
            }
        }
        return Ok(());
    }
    for &id in &ids {
        if said("away") { shop.away_one(&mut s, id) } else { shop.take(&mut s, id) }
    }
    let (mut last, mut stood) = (std::collections::HashMap::new(), std::collections::HashMap::new());
    while t.elapsed().as_secs() < 400 {
        shop.apply(&mut s);
        let mut busy = false;
        for &id in &ids {
            let Some(i) = s.of(id) else { println!("{id} is not in the list"); return Ok(()) };
            let (at, name) = (i.at, i.name.clone());
            busy |= !matches!(at, At::There | At::Partly | At::Failed | At::Unfit | At::Shop);
            if said("stand") {
                match (at, stood.get(&id).copied()) {
                    (At::Loads(v, _), None) if v > 0.3 => {
                        shop.stand(&mut s, id);
                        stood.insert(id, t.elapsed().as_secs_f32());
                        println!("{:6.1} {id} is laid aside at {:.0} %", t.elapsed().as_secs_f32(), v * 100.0);
                    }
                    (At::Stands(v), Some(since)) if since > 0.0 && t.elapsed().as_secs_f32() > since + 3.0 => {
                        shop.go_on(&mut s, id);
                        stood.insert(id, 0.0);
                        println!("{:6.1} {id} goes on from {:.0} %", t.elapsed().as_secs_f32(), v * 100.0);
                    }
                    _ => {}
                }
            }
            let word = match at {
                At::Loads(v, n) => format!("Loads {} %, {n} s", (v * 10.0) as u32 * 10),
                At::Goes(_) => "Goes".into(),
                _ => format!("{at:?}"),
            };
            let key = word.split(',').next().unwrap_or_default().to_string();
            if last.get(&id) != Some(&key) {
                println!("{:6.1} {id} {name}: {word}", t.elapsed().as_secs_f32());
                last.insert(id, key);
            }
        }
        if !busy && t.elapsed().as_secs() > 3 {
            break;
        }
        std::thread::sleep(Duration::from_millis(30));
    }
    std::thread::sleep(Duration::from_secs(2));
    shop.apply(&mut s);
    println!("on it: {:?}", s.there);
    Ok(())
}

/// `--film <ru|en> <scale> <seconds>`: a build from the empty window to the finished file, sixty raw pictures a second on the standard output.
pub fn film(a: &[String]) -> Result<()> {
    use std::io::Write;
    let kit = Kit::new()?;
    let scale = a.get(1).and_then(|v| v.parse().ok()).unwrap_or(1.0);
    let secs: f64 = a.get(2).and_then(|v| v.parse().ok()).unwrap_or(19.0);
    let mut scene = Scene::new(fresh(if a.first().is_some_and(|l| l == "en") { Lang::En } else { Lang::Ru }));
    let mut s = Surface::memory(&kit, (W, H), scale)?;
    let mut out = std::io::stdout().lock();
    for f in 0..(60.0 * secs) as u32 {
        let now = f as f64 / 60.0;
        play(&mut scene, now);
        scene.draw(&kit, &mut s, now + 1.0)?;
        if out.write_all(&s.fog.pixels()?).is_err() {
            break;
        }
    }
    Ok(())
}

/// The film's script: what the player does at each moment.
pub fn play(s: &mut Scene, t: f64) {
    let at = |from: f64| (t - from).abs() < 1.0 / 120.0;
    s.drag = (1.6..2.7).contains(&t);
    if at(2.7) {
        s.model.state = State::Looking;
    } else if at(3.9) {
        pose(&mut s.model, "ready", 0.0);
    } else if at(9.0) {
        s.hover = Some(Id::Build);
    } else if at(9.6) {
        s.hover = None;
        s.model.begin();
    } else if (9.7..16.2).contains(&t) {
        pose(&mut s.model, "building", (((t - 9.9) / 6.3) as f32).clamp(0.0, 1.0));
    } else if at(16.2) {
        pose(&mut s.model, "done", 1.0);
    }
    s.stale = true;
}

/// A state as it looks in the middle of the work, for pictures of the window.
pub fn pose(m: &mut Model, state: &str, progress: f32) -> Page {
    m.keys = Some(PathBuf::from("D:\\switch\\prod.keys"));
    (m.out, m.free, m.asked) = (PathBuf::from("D:\\"), 412_300_000_000, false);
    m.opened = !matches!(state, "empty" | "drag" | "looking");
    if m.opened {
        (m.addons, m.usual) = (14, true);
    }
    m.size = 23_522_632_032;
    m.state = match state {
        "looking" => State::Looking,
        "ready" | "nokeys" | "tight" => State::Ready,
        "building" | "leaving" => State::Building,
        "done" | "unmatched" | "how" => State::Done,
        s if s.starts_with("failed") => State::Failed,
        _ => State::Empty,
    };
    (m.matched, m.leaving) = (state != "unmatched", state == "leaving");
    match state {
        "nokeys" => (m.keys, m.asked, m.usual) = (None, true, false),
        "tight" => (m.out, m.free) = (PathBuf::from("C:\\Users\\somebody with a long name\\Downloads"), 9_000_000_000),
        _ => {}
    }
    if m.state == State::Failed {
        use engine::Kind::*;
        let kind = match state {
            "failed.space" => NoSpace,
            "failed.small" => SmallFiles,
            "failed.keys" => Keys("header_key".into()),
            "failed.unlike" => Unlike,
            "failed.unfinished" => Unfinished,
            "failed.archive" => Archive,
            "failed.locked" => Locked,
            "failed.addons" => OnlyAddons,
            "failed.parts" => Incomplete("bin/translate.exe".into()),
            "failed.bytes" => Damaged("romfs/xrd777/Content/Paks/pakchunk0-Sage.ucas".into()),
            _ => OtherVersion(0),
        };
        m.trouble = Some(engine::Fail::new(kind, ""));
    }
    if m.state == State::Building {
        (m.progress, m.left) = (progress, Some((1.0 - progress as f64) * SECONDS.iter().sum::<f64>()));
    }
    if state.starts_with("saves") {
        let made = |i: u32| engine::saves::Save { path: PathBuf::new(), slot: i + 1, month: 4 + i / 6, day: 6 + i * 11 % 23, level: 1 + i * 3, played: 340 + i * i * 260 };
        m.saves = if state == "saves.real" { engine::saves::find() } else { (0..if state == "saves.few" { 4 } else { 15 }).map(made).collect() }.into_iter().map(|s| (s, true)).collect();
        for i in [3usize, 4, 9] {
            if state == "saves.some" {
                m.saves[i].1 = false;
            }
        }
        if state == "saves.none" {
            m.saves.clear();
        }
        m.moving = match state {
            "saves.going" => Moving::Going,
            "saves.there" => Moving::There,
            "saves.nowhere" => Moving::NoSwitch,
            _ => Moving::List,
        };
        return Page::Saves;
    }
    if state.starts_with("mods") {
        let made = |(name, mb, part): (&str, f64, bool)| {
            let mut m = engine::mods::by_names(&["P3R/Content/A.uasset"], "A").expect("one thing is a mod").remove(0);
            (m.folder, m.name, m.bytes, m.part) = (name.into(), name.into(), (mb * 1e6) as u64, part);
            (m, true)
        };
        m.mods = [("A mod", 5.4, false), ("Another one with a rather long name of its own", 121.0, state == "mods.part"), ("The third", 0.3, false)].map(made).into();
        match state {
            "mods.none" => m.mods.clear(),
            "mods.wrong" => m.wrong = Some(engine::mods::Wrong::OnlyPc),
            "mods.some" => m.mods[1].1 = false,
            "mods.pack" => m.mods = (1..=40).map(|i| (made((&format!("Some clothes {i}, Mitsuru"), i as f64 * 1.3, false)).0, i == 1)).collect(),
            "mods.many" => m.mods = (1..=16).map(|i| made((&format!("Mod number {i}"), i as f64 * 3.3, false))).collect(),
            _ => {}
        }
        m.moving = match state {
            "mods.looking" => Moving::Looking,
            "mods.going" => Moving::Going,
            "mods.there" => Moving::There,
            "mods.nowhere" => Moving::NoSwitch,
            _ => Moving::List,
        };
        m.moved = if state == "mods.going" { progress } else { 0.0 };
        return Page::Mods;
    }
    match state {
        "how" => Page::How,
        _ => Page::Main,
    }
}
