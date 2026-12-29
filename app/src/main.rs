//! One window that turns your own Switch 2 dump of Persona 3 Reload into an installable title for the first Switch.
#![windows_subsystem = "windows"]

mod gfx;
mod fog;
mod job;
mod scene;
mod switch;
mod text;

use std::cell::RefCell;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use gfx::{Kit, Surface};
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
        let app = App { hwnd, kit: Kit::new()?, surface: None, scene, scale, start: Instant::now(), job: None, taskbar, tracking: false, title: String::new(), pace: (1, Instant::now()) };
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
            Id::Back => self.scene.page = Page::Main,
            // the player's own browser opens it: the program itself never goes online
            Id::Name => unsafe {
                ShellExecuteW(None, w!("open"), &HSTRING::from(HOME), None, None, SW_SHOWNORMAL);
            },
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
            Id::Send => {
                m.moving = Moving::Going;
                self.job = Some(job::send(self.hwnd, m, None));
            }
            Id::PickFile | Id::PickFolder | Id::Keys | Id::Out | Id::Elsewhere | Id::Show | Id::Icon | Id::SaveFolder => return Some(id),
        }
        self.redraw();
        None
    }

    /// The dump the player gave: the first of what was dropped. Of saves all of it is taken.
    fn open(&mut self, all: Vec<PathBuf>) {
        let Some(path) = all.first().cloned() else { return };
        let m = &mut self.scene.model;
        if !matches!(m.state, State::Empty | State::Ready | State::Failed | State::Done) {
            return;
        }
        // some are on their way: "Done" would be said of what has just come
        if self.scene.page == Page::Saves && m.moving == Moving::Going {
            return;
        }
        // saves: some files of them, or the folder they lie in
        let saves = engine::saves::given(&all);
        if !saves.is_empty() {
            m.saves = saves.into_iter().map(|s| (s, true)).collect();
            (m.moving, self.scene.page) = (Moving::List, Page::Saves);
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
            if let Some(p) = pick(hwnd, Some((w!("nup"), w!("*.nup"))), false) {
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
                with(|a| {
                    a.scene.model.moving = Moving::Going;
                    a.job = Some(job::send(a.hwnd, &a.scene.model, Some(p.clone())));
                });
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
                        VK_ESCAPE if a.scene.page != Page::Main => a.press(Id::Back),
                        _ => None,
                    }
                });
                if let Some(Some(id)) = ask {
                    dialog(hwnd, id);
                }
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
                with(|a| a.job = None);
                job::settle();
                PostQuitMessage(0);
                return LRESULT(0);
            }
            _ => {}
        }
        DefWindowProcW(hwnd, msg, wp, lp)
    }
}
