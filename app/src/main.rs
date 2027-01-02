//! One window that turns your own Switch 2 dump of Persona 3 Reload into an installable title for the first Switch.
#![windows_subsystem = "windows"]

mod gfx;
mod fog;
mod job;
mod json;
mod net;
mod scene;
mod shop;
mod switch;
mod text;

use std::cell::RefCell;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use gfx::{Kit, Surface};
use engine::small::Voices;
use scene::{H, HOME, Id, Moving, NAME, Page, Scene, State, W};
use text::Lang;
use windows::Win32::Foundation::*;
use windows::Win32::Globalization::GetUserDefaultUILanguage;
use windows::Win32::Graphics::Dwm::*;
use windows::Win32::Graphics::Gdi::*;
use windows::Win32::System::Com::*;
use windows::Win32::System::DataExchange::*;
use windows::Win32::System::LibraryLoader::GetModuleHandleW;
use windows::Win32::System::Memory::*;
use windows::Win32::System::Ole::*;
use windows::Win32::System::SystemServices::MODIFIERKEYS_FLAGS;
use windows::Win32::System::Threading::{GetCurrentThread, SetThreadPriority, THREAD_PRIORITY_HIGHEST, THREAD_PRIORITY_NORMAL};
use windows::Win32::UI::Controls::{MARGINS, WM_MOUSELEAVE};
use windows::Win32::UI::HiDpi::*;
use windows::Win32::UI::Input::KeyboardAndMouse::*;
use windows::Win32::UI::Shell::*;
use windows::Win32::UI::WindowsAndMessaging::*;
use windows::core::{HSTRING, PCWSTR, Ref, Result, implement, w};

/// The work has something new to show.
pub const WM_NEWS: u32 = WM_APP + 1;
/// Files or a folder were dropped: their paths wait in DROPPED.
const WM_DROPPED: u32 = WM_APP + 2;
const WM_DRAG: u32 = WM_APP + 3;
const STYLE: WINDOW_STYLE = WINDOW_STYLE(WS_OVERLAPPED.0 | WS_CAPTION.0 | WS_SYSMENU.0 | WS_MINIMIZEBOX.0);

thread_local! {
    static APP: RefCell<Option<App>> = const { RefCell::new(None) };
    static DROPPED: RefCell<Option<Vec<PathBuf>>> = const { RefCell::new(None) };
}

struct App {
    hwnd: HWND,
    kit: Kit,
    surface: Option<Surface>,
    scene: Scene,
    scale: f32,
    start: Instant,
    job: Option<job::Job>,
    /// The mods there are: from the first look at their page on.
    shop: Option<shop::Shop>,
    taskbar: Option<ITaskbarList3>,
    tracking: bool,
    title: String,
    /// Screen refreshes for one picture, and when that was looked up.
    pace: (u32, Instant),
}

fn main() -> Result<()> {
    let args: Vec<String> = std::env::args().skip(1).collect();
    unsafe {
        let _ = SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        OleInitialize(None)?;
    }
    #[cfg(feature = "pictures")]
    match args.first().map(String::as_str) {
        Some("--picture") => return job::pictures::picture(&args[1..]),
        Some("--film") => return job::pictures::film(&args[1..]),
        Some("--shelf") => return job::pictures::shelf(&args[1..]),
        Some("--carry") => return job::pictures::carry(&args[1..]),
        _ => {}
    }
    let lang = if unsafe { GetUserDefaultUILanguage() } & 0x3FF == 0x19 { Lang::Ru } else { Lang::En };
    // a dump dropped on the program's icon comes as its first word
    let dump = args.first().map(PathBuf::from);
    window(Scene::new(job::fresh(lang)), dump)
}

fn window(scene: Scene, dump: Option<PathBuf>) -> Result<()> {
    unsafe {
        let module: HINSTANCE = GetModuleHandleW(None)?.into();
        let class = WNDCLASSW {
            lpfnWndProc: Some(proc),
            hInstance: module,
            lpszClassName: w!("0x1A"),
            hCursor: LoadCursorW(None, IDC_ARROW)?,
            hIcon: LoadIconW(Some(module), PCWSTR(1 as _)).unwrap_or_default(),
            ..Default::default()
        };
        RegisterClassW(&class);
        let hwnd = CreateWindowExW(WINDOW_EX_STYLE(0), w!("0x1A"), w!("0x1A"), STYLE, CW_USEDEFAULT, CW_USEDEFAULT, 400, 400, None, None, Some(module), None)?;
        let dark = windows::core::BOOL(1);
        let _ = DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, (&raw const dark).cast(), 4);
        // the window has no frame of its own (WM_NCCALCSIZE): Windows still gives it a shadow and round corners
        let _ = DwmExtendFrameIntoClientArea(hwnd, &MARGINS { cxLeftWidth: 0, cxRightWidth: 0, cyTopHeight: 1, cyBottomHeight: 0 });
        let round = DWMWCP_ROUND;
        let _ = DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, (&raw const round).cast(), 4);
        // no line round the window
        let none = DWMWA_COLOR_NONE;
        let _ = DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, (&raw const none).cast(), 4);
        // in the middle of the screen the window opens on
        let work = work_area(hwnd);
        let scale = fit(GetDpiForWindow(hwnd) as f32 / 96.0, work);
        let (ww, wh) = outer(scale);
        let (x, y) = (work.left + (work.right - work.left - ww) / 2, work.top + (work.bottom - work.top - wh) / 2);
        SetWindowPos(hwnd, None, x, y, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED)?;
        let target: IDropTarget = Drop { hwnd: hwnd.0 as isize }.into();
        let _ = RegisterDragDrop(hwnd, &target);
        let taskbar: Option<ITaskbarList3> = CoCreateInstance(&TaskbarList, None, CLSCTX_INPROC_SERVER).ok();
        let app = App { hwnd, kit: Kit::new()?, surface: None, scene, scale, start: Instant::now(), job: None, shop: None, taskbar, tracking: false, title: String::new(), pace: (1, Instant::now()) };
        let app = App { pace: (app.refreshes(), Instant::now()), ..app };
        APP.with_borrow_mut(|a| *a = Some(app));
        if let Some(d) = dump {
            with(|a| a.open(vec![d]));
        }
        let _ = ShowWindow(hwnd, SW_SHOWNORMAL);
        let mut msg = MSG::default();
        while GetMessageW(&mut msg, None, 0, 0).as_bool() {
            let _ = TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        APP.with_borrow_mut(|a| a.take());
        OleUninitialize();
    }
    Ok(())
}

fn work_area(hwnd: HWND) -> RECT {
    let mut mi = MONITORINFO { cbSize: size_of::<MONITORINFO>() as u32, ..Default::default() };
    let _ = unsafe { GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mut mi) };
    mi.rcWork
}

/// As large as the player's screen is set to, but never larger than there is room.
fn fit(scale: f32, work: RECT) -> f32 {
    scale.min((work.right - work.left) as f32 / W).min((work.bottom - work.top) as f32 / H).max(0.5)
}

fn outer(scale: f32) -> (i32, i32) {
    ((W * scale).round() as i32, (H * scale).round() as i32)
}

/// While a build runs, the program stands back behind everything else on the computer; its window must not, or it looks frozen as soon as something
/// else is busy, too. The thread of the window goes up by as much as the program has gone down.
fn keen(on: bool) {
    let _ = unsafe { SetThreadPriority(GetCurrentThread(), if on { THREAD_PRIORITY_HIGHEST } else { THREAD_PRIORITY_NORMAL }) };
}

fn with<T>(f: impl FnOnce(&mut App) -> T) -> Option<T> {
    APP.with(|a| a.try_borrow_mut().ok().and_then(|mut a| a.as_mut().map(f)))
}

impl App {
    fn paint(&mut self) {
        let now = self.start.elapsed().as_secs_f64();
        if self.surface.is_none() {
            self.surface = Surface::window(&self.kit, self.hwnd, (W, H), self.scale).ok();
            self.scene.lost_surface();
        }
        let Some(s) = &mut self.surface else { return };
        let moving = self.scene.draw(&self.kit, s, now);
        if (self.scene.shelved() || self.scene.visited()) && let Some(shop) = &self.shop {
            shop.show(&mut self.scene.model.shelf, &self.scene.wanted);
        }
        self.name();
        if self.pace.1.elapsed().as_secs() >= 2 {
            self.pace = (self.refreshes(), Instant::now());
        }
        let Some(s) = &self.surface else { return };
        let ok = moving.is_ok() && s.fog.present(self.pace.0).is_ok();
        if !ok {
            self.surface = None;
        }
        // behind another window what moves by itself needs few pictures
        if ok && unsafe { GetForegroundWindow() } != self.hwnd {
            std::thread::sleep(Duration::from_millis(40));
        }
        if !ok || matches!(moving, Ok(true)) && !unsafe { IsIconic(self.hwnd) }.as_bool() {
            let _ = unsafe { InvalidateRect(Some(self.hwnd), None, false) };
        }
    }

    /// How many refreshes of this screen one picture stands, for about sixty of them a second.
    fn refreshes(&self) -> u32 {
        unsafe {
            let mut mi = MONITORINFOEXW::default();
            mi.monitorInfo.cbSize = size_of::<MONITORINFOEXW>() as u32;
            let mut dm = DEVMODEW { dmSize: size_of::<DEVMODEW>() as u16, ..Default::default() };
            let m = MonitorFromWindow(self.hwnd, MONITOR_DEFAULTTONEAREST);
            let ok = GetMonitorInfoW(m, (&raw mut mi).cast()).as_bool() && EnumDisplaySettingsW(PCWSTR(mi.szDevice.as_ptr()), ENUM_CURRENT_SETTINGS, &mut dm).as_bool();
            if ok { (dm.dmDisplayFrequency / 60).clamp(1, 4) } else { 1 }
        }
    }

    /// How far it is, where the taskbar shows it.
    fn name(&mut self) {
        let m = &self.scene.model;
        let t = text::words(m.lang);
        let s = match m.state {
            State::Building => format!("{} %  {NAME}", (m.progress * 100.0).floor() as u32),
            State::Done => format!("{}  {NAME}", t.done),
            State::Failed => format!("{}  {NAME}", text::trouble(m.lang, m.trouble.as_ref(), 0).0),
            _ => NAME.into(),
        };
        if s != self.title {
            let _ = unsafe { SetWindowTextW(self.hwnd, &HSTRING::from(s.as_str())) };
            self.title = s;
        }
    }

    fn redraw(&mut self) {
        self.scene.stale = true;
        let _ = unsafe { InvalidateRect(Some(self.hwnd), None, false) };
    }

    fn at(&self, l: LPARAM) -> (f32, f32) {
        ((l.0 & 0xFFFF) as i16 as f32 / self.scale, (l.0 >> 16 & 0xFFFF) as i16 as f32 / self.scale)
    }

    /// Something was pressed. What needs a dialog is given back, to be shown while nothing holds the program's state.
    fn press(&mut self, id: Id) -> Option<Id> {
        let m = &mut self.scene.model;
        let now = self.start.elapsed().as_secs_f64();
        match id {
            Id::Language => m.lang = if m.lang == Lang::Ru { Lang::En } else { Lang::Ru },
            Id::How => self.scene.page = Page::How,
            // from a mod's own page, or from what the player has given, back to the list
            Id::Back if self.scene.page == Page::Mods && !m.given() && m.shelf.one.take().is_some() => self.scene.stale = true,
            Id::Back if self.scene.page == Page::Mods && m.given() => {
                m.mods.clear();
                (m.moving, m.wrong) = (Moving::List, None);
            }
            Id::Back => self.scene.page = Page::Main,
            // the player's own browser opens it
            Id::Name => browse(HOME),
            Id::Site(i) => browse(&format!("https://gamebanana.com/mods/{i}")),
            Id::IconBack => m.own = None,
            Id::Minimize => {
                let _ = unsafe { ShowWindow(self.hwnd, SW_MINIMIZE) };
            }
            Id::Build => {
                m.begin();
                self.job = Some(job::build(self.hwnd, m));
                keen(true);
            }
            Id::Stop => {
                self.job = None;
                keen(false);
                m.state = State::Ready;
                self.bar(None);
            }
            Id::Report => {
                copy(self.hwnd, &job::report(m));
                self.scene.note = Some((id, now + 1.6));
            }
            Id::Stay => m.leaving = false,
            Id::What => {
                m.whole = !m.whole;
                m.look_for_keys();
            }
            Id::Voices => {
                m.small.voices = match m.small.voices {
                    Voices::Both => Voices::English,
                    Voices::English => Voices::Japanese,
                    Voices::Japanese => Voices::Both,
                }
            }
            Id::Films => m.small.films ^= true,
            Id::Leave | Id::Close => {
                let _ = unsafe { PostMessageW(Some(self.hwnd), WM_CLOSE, WPARAM(0), LPARAM(0)) };
            }
            Id::Again => m.state = State::Empty,
            Id::Retry => m.state = if !m.opened { State::Empty } else { State::Ready },
            Id::Saves => {
                m.saves = engine::saves::find().into_iter().map(|s| (s, true)).collect();
                (m.moving, self.scene.page) = (Moving::List, Page::Saves);
            }
            Id::Save(i) => m.saves[i as usize].1 ^= true,
            Id::Mods => {
                if m.moving == Moving::There {
                    m.mods.clear();
                }
                (m.moving, m.wrong, self.scene.page) = (Moving::List, None, Page::Mods);
                self.stock();
            }
            Id::Relist => {
                self.shop = None;
                self.stock();
            }
            Id::Tab(i) => {
                self.scene.tab = i as usize;
                self.scene.rewind();
            }
            Id::Search => {
                self.scene.query.clear();
                self.scene.rewind();
            }
            Id::Face(i) => self.visit(i),
            Id::Go(i) => {
                let (open, newer) = (m.shelf.one.as_ref().is_some_and(|o| o.id == i), m.shelf.newer(i));
                let changed = open && (newer || m.shelf.changed());
                // (a newer one is taken on its page, where its parts are seen)
                if newer && !open && m.shelf.of(i).is_some_and(|v| matches!(v.at, shop::At::There | shop::At::Partly)) {
                    self.visit(i);
                    return None;
                }
                if let Some(shop) = &self.shop
                    && let Some(at) = m.shelf.item(i).map(|v| v.at)
                {
                    match at {
                        shop::At::Shop | shop::At::Failed => shop.take(&mut m.shelf, i),
                        shop::At::Waits | shop::At::Loads(..) => shop.stand(&mut m.shelf, i),
                        shop::At::Stands(_) => shop.go_on(&mut m.shelf, i),
                        shop::At::There | shop::At::Partly if changed => shop.take(&mut m.shelf, i),
                        shop::At::There | shop::At::Partly => shop.away_one(&mut m.shelf, i),
                        _ => {}
                    }
                }
            }
            Id::Off(i) => {
                if let Some(shop) = &self.shop
                    && let Some(at) = m.shelf.item(i).map(|v| v.at)
                {
                    if matches!(at, shop::At::There | shop::At::Partly) { shop.away_one(&mut m.shelf, i) } else { shop.call_off(&mut m.shelf, i) }
                }
            }
            Id::Ask => {
                if let Some(i) = m.shelf.one.as_ref().map(|o| o.id) {
                    self.visit(i);
                }
            }
            Id::Side(i) => self.scene.open(i as usize),
            Id::Shot(i) => {
                if let Some(o) = &mut m.shelf.one {
                    o.shot = i as usize;
                }
            }
            Id::Shots(on) => {
                if let Some(o) = &mut m.shelf.one
                    && let n @ 1.. = o.pictures()
                {
                    o.shot = (o.shot + if on { 1 } else { n - 1 }) % n;
                }
            }
            Id::Pack(i) => m.shelf.choose(i as usize),
            Id::Part(i) => {
                if let Some(o) = &mut m.shelf.one {
                    o.turn(i as usize);
                }
            }
            Id::Row(i) => {
                if let Some(id) = m.shelf.rows().get(i as usize).and_then(|r| r.id).filter(|&id| m.shelf.of(id).is_some()) {
                    self.visit(id);
                }
            }
            Id::On(i) | Id::Up(i) | Id::Down(i) | Id::Away(i) => {
                if let Some(shop) = &self.shop {
                    match id {
                        Id::On(_) => shop.switch(&mut m.shelf, i as usize),
                        Id::Away(_) => {
                            let Some(r) = m.shelf.rows().into_iter().nth(i as usize) else { return None };
                            // one of the list can be fetched again; what the player has put there himself goes when it is pressed twice
                            if r.id.is_some_and(|n| m.shelf.of(n).is_some()) || self.scene.sure.take().is_some_and(|s| s.0 == i && now < s.1) {
                                let all = r.folders.iter().map(|&f| m.shelf.there[f].0.clone()).collect();
                                shop.away(&mut m.shelf, all);
                            } else {
                                self.scene.sure = Some((i, now + 3.0));
                            }
                        }
                        _ => shop.shift(&mut m.shelf, i as usize, matches!(id, Id::Up(_))),
                    }
                }
            }
            Id::Own => return Some(Id::PickFile),
            Id::Mod(i) => m.mods[i as usize].1 ^= true,
            Id::Before | Id::Behind => self.scene.turn(id == Id::Behind),
            Id::Send => self.send(None),
            Id::PickFile | Id::PickFolder | Id::Keys | Id::Out | Id::Elsewhere | Id::Show | Id::Icon | Id::SaveFolder => return Some(id),
        }
        self.redraw();
        None
    }

    /// A mod's own page.
    fn visit(&mut self, id: u32) {
        if let Some(shop) = &self.shop {
            shop.visit(&mut self.scene.model.shelf, id);
            self.scene.open(0);
            self.redraw();
        }
    }

    /// The list of all mods, asked for once.
    fn stock(&mut self) {
        if self.shop.is_none() {
            self.scene.model.shelf = Default::default();
            self.scene.rewind();
            self.shop = Some(shop::Shop::open(self.hwnd, self.scale));
        }
    }

    /// What was chosen on the page of saves or of mods, to the Switch or into a folder.
    fn send(&mut self, to: Option<PathBuf>) {
        let m = &mut self.scene.model;
        (m.moving, m.moved) = (Moving::Going, 0.0);
        self.job = Some(if self.scene.page == Page::Mods { job::send_mods(self.hwnd, m, to) } else { job::send(self.hwnd, m, to) });
    }

    /// The dump the player gave: the first of what was dropped. Of saves and mods all of it is taken.
    fn open(&mut self, all: Vec<PathBuf>) {
        let Some(path) = all.first().cloned() else { return };
        let m = &mut self.scene.model;
        if !matches!(m.state, State::Empty | State::Ready | State::Failed | State::Done) {
            return;
        }
        // some are on their way: "Done" would be said of what has just come
        if matches!(self.scene.page, Page::Saves | Page::Mods) && matches!(m.moving, Moving::Going | Moving::Looking) {
            return;
        }
        // saves: some files of them, or the folder they lie in
        let mut saves = engine::saves::given(&all);
        if saves.is_empty() {
            let packed = all.iter().enumerate().filter(|(_, p)| p.extension().is_some_and(|e| e.eq_ignore_ascii_case("zip") || e.eq_ignore_ascii_case("7z")));
            saves = packed.flat_map(|(i, p)| engine::saves::inside(p, &shop::room().join(format!("own saves/{i}")))).collect();
        }
        if !saves.is_empty() {
            m.saves = saves.into_iter().map(|s| (s, true)).collect();
            (m.moving, self.scene.page) = (Moving::List, Page::Saves);
            self.redraw();
            return;
        }
        // on their own page everything is a mod; elsewhere what can be nothing else
        if self.scene.page == Page::Mods || all.iter().all(|p| engine::mods::may_be(p)) {
            if m.moving == Moving::There {
                m.mods.clear();
            }
            (m.moving, m.wrong, self.scene.page) = (Moving::Looking, None, Page::Mods);
            self.job = Some(job::look_mods(self.hwnd, all));
            self.redraw();
            return;
        }
        // a picture dropped on the window is meant as the icon
        if m.state == State::Ready && let Some(o) = path.is_file().then(|| job::own(&path)).flatten() {
            m.take_icon(o);
            self.redraw();
            return;
        }
        self.scene.page = Page::Main;
        m.path = path.clone();
        m.state = State::Looking;
        self.job = Some(job::look(self.hwnd, path));
        self.redraw();
    }

    fn news(&mut self) {
        if let Some(s) = &mut self.shop {
            s.apply(&mut self.scene.model.shelf);
            let m = &mut self.scene.model;
            let saves = std::mem::take(&mut m.shelf.saves);
            if !saves.is_empty() && self.scene.page == Page::Mods && !matches!(m.moving, Moving::Going | Moving::Looking) {
                m.saves = saves.into_iter().map(|s| (s, true)).collect();
                (m.moving, self.scene.page) = (Moving::List, Page::Saves);
            }
            if self.job.is_none() {
                self.bar(self.scene.model.shelf.progress());
            }
            self.redraw();
        }
        let Some(j) = &mut self.job else { return };
        let over = j.apply(&mut self.scene.model);
        let m = &self.scene.model;
        let bar = if m.state == State::Building { Some(m.progress) } else { None };
        self.bar(bar);
        self.name();
        if over {
            self.job = None;
            keen(false);
            if unsafe { GetForegroundWindow() } != self.hwnd {
                let f = FLASHWINFO { cbSize: size_of::<FLASHWINFO>() as u32, hwnd: self.hwnd, dwFlags: FLASHW_TRAY | FLASHW_TIMERNOFG, uCount: 3, dwTimeout: 0 };
                let _ = unsafe { FlashWindowEx(&f) };
            }
        }
        self.redraw();
    }

    fn bar(&self, p: Option<f32>) {
        if let Some(t) = &self.taskbar {
            unsafe {
                match p {
                    Some(p) => {
                        let _ = t.SetProgressState(self.hwnd, TBPF_NORMAL);
                        let _ = t.SetProgressValue(self.hwnd, (p * 1000.0) as u64, 1000);
                    }
                    None => {
                        let _ = t.SetProgressState(self.hwnd, TBPF_NOPROGRESS);
                    }
                }
            }
        }
    }
}

/// The dialogs run their own message loop: the program's state is free meanwhile.
fn dialog(hwnd: HWND, id: Id) {
    match id {
        Id::PickFile => {
            let mods = with(|a| a.scene.page == Page::Mods).unwrap_or(false);
            if let Some(p) = pick(hwnd, Some(if mods { (w!("7z, zip, rar, pak"), w!("*.7z;*.zip;*.rar;*.pak")) } else { (w!("nup"), w!("*.nup")) }), false) {
                with(|a| a.open(vec![p]));
            }
        }
        Id::PickFolder => {
            if let Some(p) = pick(hwnd, None, true) {
                with(|a| a.open(vec![p]));
            }
        }
        Id::Keys => {
            if let Some(p) = pick(hwnd, Some((w!("prod.keys"), w!("*.keys"))), false) {
                with(|a| a.scene.model.take_keys(p));
            }
        }
        Id::Out | Id::Elsewhere => {
            if let Some(p) = pick(hwnd, None, true) {
                with(|a| {
                    let m = &mut a.scene.model;
                    m.free = job::free_space(&p);
                    (m.out, m.out_chosen) = (p, true);
                    if id == Id::Elsewhere {
                        m.state = State::Ready;
                    }
                });
            }
        }
        Id::Show => {
            if let Some(p) = with(|a| a.scene.model.out.join(&a.scene.model.result)) {
                reveal(&p);
            }
        }
        Id::SaveFolder => {
            if let Some(p) = pick(hwnd, None, true) {
                with(|a| a.send(Some(p)));
            }
        }
        Id::Icon => {
            if let Some(o) = pick(hwnd, Some((w!("png, jpg, webp, bmp"), w!("*.png;*.jpg;*.jpeg;*.webp;*.bmp"))), false).and_then(|p| job::own(&p)) {
                with(|a| a.scene.model.take_icon(o));
            }
        }
        _ => {}
    }
    with(|a| a.redraw());
}

fn pick(hwnd: HWND, kind: Option<(PCWSTR, PCWSTR)>, folder: bool) -> Option<PathBuf> {
    unsafe {
        let d: IFileOpenDialog = CoCreateInstance(&FileOpenDialog, None, CLSCTX_INPROC_SERVER).ok()?;
        let mut o = d.GetOptions().ok()? | FOS_FORCEFILESYSTEM;
        if folder {
            o |= FOS_PICKFOLDERS;
        }
        d.SetOptions(o).ok()?;
        if let Some((name, spec)) = kind {
            d.SetFileTypes(&[Common::COMDLG_FILTERSPEC { pszName: name, pszSpec: spec }]).ok()?;
        }
        d.Show(Some(hwnd)).ok()?;
        path_of(&d.GetResult().ok()?)
    }
}

unsafe fn path_of(i: &IShellItem) -> Option<PathBuf> {
    unsafe {
        let p = i.GetDisplayName(SIGDN_FILESYSPATH).ok()?;
        let s = p.to_string().ok();
        CoTaskMemFree(Some(p.0.cast()));
        s.map(PathBuf::from)
    }
}

/// An address, in the player's own browser.
fn browse(url: &str) {
    unsafe { ShellExecuteW(None, w!("open"), &HSTRING::from(url), None, None, SW_SHOWNORMAL) };
}

/// The folder with the file marked in it.
fn reveal(p: &Path) {
    unsafe {
        let id = ILCreateFromPathW(&HSTRING::from(p));
        if !id.is_null() {
            let _ = SHOpenFolderAndSelectItems(id, None, 0);
            ILFree(Some(id));
        }
    }
}

fn copy(hwnd: HWND, s: &str) {
    let wide: Vec<u16> = s.encode_utf16().chain([0]).collect();
    unsafe {
        if OpenClipboard(Some(hwnd)).is_err() {
            return;
        }
        let _ = EmptyClipboard();
        if let Ok(h) = GlobalAlloc(GMEM_MOVEABLE, wide.len() * 2) {
            let p = GlobalLock(h) as *mut u16;
            if !p.is_null() {
                p.copy_from_nonoverlapping(wide.as_ptr(), wide.len());
                let _ = GlobalUnlock(h);
                let _ = SetClipboardData(CF_UNICODETEXT.0 as u32, Some(HANDLE(h.0)));
            }
        }
        let _ = CloseClipboard();
    }
}

#[implement(IDropTarget)]
struct Drop {
    hwnd: isize,
}

impl Drop {
    fn tell(&self, msg: u32, w: usize) -> Result<()> {
        unsafe { PostMessageW(Some(HWND(self.hwnd as _)), msg, WPARAM(w), LPARAM(0)) }
    }
}

impl IDropTarget_Impl for Drop_Impl {
    fn DragEnter(&self, data: Ref<IDataObject>, _: MODIFIERKEYS_FLAGS, _: &POINTL, effect: *mut DROPEFFECT) -> Result<()> {
        let ok = data.as_ref().and_then(dropped).is_some();
        unsafe {
            *effect = if ok { DROPEFFECT_COPY } else { DROPEFFECT_NONE };
        }
        self.tell(WM_DRAG, ok as usize)
    }

    fn DragOver(&self, _: MODIFIERKEYS_FLAGS, _: &POINTL, effect: *mut DROPEFFECT) -> Result<()> {
        unsafe { *effect = DROPEFFECT_COPY };
        Ok(())
    }

    fn DragLeave(&self) -> Result<()> {
        self.tell(WM_DRAG, 0)
    }

    fn Drop(&self, data: Ref<IDataObject>, _: MODIFIERKEYS_FLAGS, _: &POINTL, effect: *mut DROPEFFECT) -> Result<()> {
        unsafe { *effect = DROPEFFECT_COPY };
        if let Some(p) = data.as_ref().and_then(dropped) {
            DROPPED.with_borrow_mut(|d| *d = Some(p));
            self.tell(WM_DROPPED, 0)?;
        }
        Ok(())
    }
}

/// The files and folders that are being dragged.
fn dropped(data: &IDataObject) -> Option<Vec<PathBuf>> {
    unsafe {
        let f = FORMATETC { cfFormat: CF_HDROP.0, ptd: std::ptr::null_mut(), dwAspect: DVASPECT_CONTENT.0, lindex: -1, tymed: TYMED_HGLOBAL.0 as u32 };
        let mut m = data.GetData(&f).ok()?;
        let drop = HDROP(m.u.hGlobal.0);
        let mut buf = [0u16; 32768];
        let mut all = Vec::new();
        for i in 0..DragQueryFileW(drop, u32::MAX, None) {
            let n = DragQueryFileW(drop, i, Some(&mut buf)) as usize;
            if n > 0 {
                all.push(PathBuf::from(String::from_utf16_lossy(&buf[..n])));
            }
        }
        ReleaseStgMedium(&mut m);
        (!all.is_empty()).then_some(all)
    }
}

extern "system" fn proc(hwnd: HWND, msg: u32, wp: WPARAM, lp: LPARAM) -> LRESULT {
    unsafe {
        match msg {
            WM_PAINT => {
                let mut ps = PAINTSTRUCT::default();
                BeginPaint(hwnd, &mut ps);
                let _ = EndPaint(hwnd, &ps);
                with(|a| a.paint());
                return LRESULT(0);
            }
            // all of the window is its own; what is not a button moves it
            WM_NCCALCSIZE if wp.0 != 0 => return LRESULT(0),
            WM_NCACTIVATE => return DefWindowProcW(hwnd, msg, wp, LPARAM(-1)),
            WM_NCHITTEST => {
                let mut p = POINT { x: (lp.0 & 0xFFFF) as i16 as i32, y: (lp.0 >> 16 & 0xFFFF) as i16 as i32 };
                let _ = ScreenToClient(hwnd, &mut p);
                let on = with(|a| a.scene.hit(p.x as f32 / a.scale, p.y as f32 / a.scale).is_some()).unwrap_or(true);
                return LRESULT(if on { HTCLIENT } else { HTCAPTION } as isize);
            }
            WM_ERASEBKGND => return LRESULT(1),
            WM_DPICHANGED => {
                let r = &*(lp.0 as *const RECT);
                let scale = fit((wp.0 & 0xFFFF) as f32 / 96.0, work_area(hwnd));
                with(|a| a.scale = scale);
                let (w, h) = outer(scale);
                let _ = SetWindowPos(hwnd, None, r.left, r.top, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
                return LRESULT(0);
            }
            WM_SIZE => {
                with(|a| {
                    let scale = a.scale;
                    if wp.0 as u32 != SIZE_MINIMIZED && a.surface.as_mut().is_some_and(|s| s.resize((W, H), scale).is_err()) {
                        a.surface = None;
                    }
                    a.redraw();
                });
            }
            WM_MOUSEMOVE => {
                with(|a| {
                    let (x, y) = a.at(lp);
                    let h = a.scene.hit(x, y);
                    if h != a.scene.hover {
                        a.scene.hover = h;
                        a.redraw();
                    }
                    if !a.tracking {
                        let mut t = TRACKMOUSEEVENT { cbSize: size_of::<TRACKMOUSEEVENT>() as u32, dwFlags: TME_LEAVE, hwndTrack: hwnd, dwHoverTime: 0 };
                        a.tracking = TrackMouseEvent(&mut t).is_ok();
                    }
                });
            }
            WM_MOUSELEAVE => {
                with(|a| {
                    a.tracking = false;
                    a.scene.hover = None;
                    a.redraw();
                });
            }
            WM_MOUSEWHEEL => {
                with(|a| {
                    let by = (wp.0 >> 16) as i16;
                    if a.scene.shelved() || a.scene.visited() {
                        a.scene.roll(-by as f32 / 120.0);
                    } else {
                        a.scene.turn(by < 0);
                    }
                    a.redraw();
                });
            }
            WM_SETCURSOR if (lp.0 & 0xFFFF) as u32 == HTCLIENT => {
                let hand = with(|a| a.scene.hover.is_some()).unwrap_or(false);
                if let Ok(c) = LoadCursorW(None, if hand { IDC_HAND } else { IDC_ARROW }) {
                    SetCursor(Some(c));
                }
                return LRESULT(1);
            }
            WM_LBUTTONDOWN => {
                with(|a| {
                    let (x, y) = a.at(lp);
                    a.scene.focus = None;
                    a.scene.down = a.scene.hit(x, y);
                    a.redraw();
                });
                SetCapture(hwnd);
            }
            WM_LBUTTONUP => {
                let _ = ReleaseCapture();
                let ask = with(|a| {
                    let (x, y) = a.at(lp);
                    let id = a.scene.down.take();
                    a.redraw();
                    if id.is_some() && a.scene.hit(x, y) == id { a.press(id.unwrap()) } else { None }
                });
                if let Some(Some(id)) = ask {
                    dialog(hwnd, id);
                }
            }
            WM_KEYDOWN => {
                let key = VIRTUAL_KEY(wp.0 as u16);
                let ask = with(|a| {
                    a.redraw();
                    match key {
                        VK_TAB => {
                            a.scene.next_focus(GetKeyState(VK_SHIFT.0 as i32) < 0);
                            None
                        }
                        VK_RETURN | VK_SPACE => a.scene.focus.and_then(|id| a.press(id)),
                        VK_ESCAPE if a.scene.typing() && !a.scene.query.is_empty() => a.press(Id::Search),
                        VK_ESCAPE if a.scene.page != Page::Main => a.press(Id::Back),
                        VK_LEFT | VK_RIGHT if a.scene.visited() => a.press(Id::Shots(key == VK_RIGHT)),
                        VK_DOWN | VK_NEXT | VK_UP | VK_PRIOR if a.scene.shelved() || a.scene.visited() => {
                            a.scene.roll(if key == VK_DOWN { 1.0 } else if key == VK_UP { -1.0 } else if key == VK_NEXT { 2.6 } else { -2.6 });
                            None
                        }
                        _ => None,
                    }
                });
                if let Some(Some(id)) = ask {
                    dialog(hwnd, id);
                }
            }
            // whatever is typed on the page of mods searches them
            WM_CHAR => {
                with(|a| {
                    if !a.scene.typing() {
                        return;
                    }
                    match char::from_u32(wp.0 as u32) {
                        Some('\u{8}') => drop(a.scene.query.pop()),
                        Some(c) if c.is_control() || c == ' ' && (a.scene.focus.is_some() || a.scene.query.is_empty()) || a.scene.query.chars().count() > 60 => return,
                        Some(c) => a.scene.query.push(c),
                        None => return,
                    }
                    a.scene.rewind();
                    a.redraw();
                });
            }
            WM_DRAG => {
                with(|a| {
                    a.scene.drag = wp.0 != 0;
                    a.redraw();
                });
            }
            WM_DROPPED => {
                if let Some(p) = DROPPED.with_borrow_mut(|d| d.take()) {
                    with(|a| {
                        a.scene.drag = false;
                        a.open(p);
                    });
                }
            }
            WM_NEWS => {
                with(|a| a.news());
            }
            WM_CLOSE => {
                // minutes of work are not thrown away by one click: the first one asks
                let ask = with(|a| {
                    let m = &mut a.scene.model;
                    let ask = m.state == State::Building && !m.leaving;
                    if ask {
                        (m.leaving, a.scene.page) = (true, Page::Main);
                        a.redraw();
                    }
                    ask
                });
                if ask == Some(true) {
                    return LRESULT(0);
                }
            }
            WM_DESTROY => {
                let _ = RevokeDragDrop(hwnd);
                with(|a| (a.job, a.shop) = (None, None));
                job::settle();
                PostQuitMessage(0);
                return LRESULT(0);
            }
            _ => {}
        }
        DefWindowProcW(hwnd, msg, wp, lp)
    }
}
