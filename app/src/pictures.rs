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
    match state {
        "how" => Page::How,
        _ => Page::Main,
    }
}
