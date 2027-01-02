//! The ways to the Switch's card: in this computer, through the cable (DBI's MTP responder), or by hand.

use std::fs::File;
use std::io::{Read, Write};
use std::path::{Path, PathBuf};

use windows::Win32::Devices::PortableDevices::*;
use windows::Win32::Storage::FileSystem::{GetDriveTypeW, GetLogicalDrives};
use windows::Win32::System::Com::StructuredStorage::PROPVARIANT;
use windows::Win32::System::Com::*;
use windows::Win32::System::Variant::VT_LPWSTR;
use windows::Win32::UI::Shell::SHStrDupW;
use windows::core::{HSTRING, PWSTR, Result};

use engine::mods::Body;

/// Files, each with its place under the folder they go into.
type Files = [(String, Body)];
/// Hears of every piece that is on the card: how many bytes.
type Tell<'a> = &'a dyn Fn(u64);

pub enum Way {
    /// A card in this computer, or a folder of the player's.
    Folder(PathBuf),
    /// A device on the cable, and the card in it.
    Cable(HSTRING, HSTRING),
}

/// Every card that looks like that of a Switch with Atmosphère. A disk may well be one in a reader, or hold a copy of a card: it comes last.
pub fn ways() -> Vec<Way> {
    // (the test pictures' own card)
    #[cfg(feature = "pictures")]
    if let Some(p) = std::env::var_os("P3R_CARD") {
        return vec![Way::Folder(p.into())];
    }
    let mask = unsafe { GetLogicalDrives() };
    let cards = |kind: u32| -> Vec<Way> {
        (0..26u8)
            .filter(|i| mask >> i & 1 == 1)
            .map(|i| PathBuf::from(format!("{}:\\", (b'A' + i) as char)))
            .filter(|d| unsafe { GetDriveTypeW(&HSTRING::from(d.as_path())) } == kind)
            .filter(|d| d.join("atmosphere").is_dir() && d.join("switch").is_dir())
            .map(Way::Folder)
            .collect()
    };
    // 2: a drive that can be taken out, 3: a disk
    let mut all = cards(2);
    all.extend(on_the_cable());
    all.extend(cards(3));
    all
}

impl Way {
    /// Puts files under `place`, counted from the card's top, in the stead of older ones of the same names.
    pub fn put(&self, place: &str, files: &Files, tell: Tell) -> bool {
        match self {
            Way::Folder(to) => folder(&to.join(place), files, tell),
            Way::Cable(id, card) => unsafe {
                let _ = CoInitializeEx(None, COINIT_MULTITHREADED);
                let there = through(id, card, place, files, tell).is_ok();
                CoUninitialize();
                there
            },
        }
    }
}

/// What is plugged in, without asking any of it: the drives, and the devices on the cable.
pub fn plugged() -> (u32, Vec<HSTRING>) {
    unsafe {
        let _ = CoInitializeEx(None, COINIT_MULTITHREADED);
        let all = devices().unwrap_or_default();
        CoUninitialize();
        (GetLogicalDrives(), all)
    }
}

impl Way {
    /// The folders in one, by their names.
    pub fn folders(&self, place: &str) -> Vec<String> {
        match self {
            Way::Folder(to) => std::fs::read_dir(to.join(place)).into_iter().flatten().flatten().filter(|e| e.path().is_dir()).map(|e| e.file_name().to_string_lossy().into_owned()).collect(),
            Way::Cable(id, card) => cabled(|| unsafe {
                let c = open(id)?.Content()?;
                let Some(at) = find(&c, card, place)? else { return Ok(Vec::new()) };
                let p = c.Properties()?;
                let folder = |id: &HSTRING| p.GetValues(id, None).and_then(|v| v.GetGuidValue(&WPD_OBJECT_CONTENT_TYPE)).is_ok_and(|g| g == WPD_CONTENT_TYPE_FOLDER);
                Ok(inside(&c, &at)?.into_iter().filter(|o| folder(&o.0)).map(|o| o.1).collect())
            })
            .unwrap_or_default(),
        }
    }

    /// A folder with all that is in it.
    pub fn remove(&self, place: &str, name: &str) -> bool {
        // (nothing but one folder's name: never what lies above it)
        if name.is_empty() || name.starts_with('.') || name.contains(['/', '\\', ':']) {
            return false;
        }
        match self {
            Way::Folder(to) => std::fs::remove_dir_all(to.join(place).join(name)).is_ok(),
            Way::Cable(id, card) => cabled(|| unsafe {
                let c = open(id)?.Content()?;
                let Some(at) = find(&c, card, place)? else { return Ok(()) };
                match inside(&c, &at)?.into_iter().find(|o| o.1.eq_ignore_ascii_case(name)) {
                    Some(o) => drop_it(&c, &o.0, true),
                    None => Ok(()),
                }
            })
            .is_ok(),
        }
    }

    /// A small file, whole.
    pub fn read(&self, place: &str, name: &str) -> Option<Vec<u8>> {
        match self {
            Way::Folder(to) => std::fs::read(to.join(place).join(name)).ok(),
            Way::Cable(id, card) => cabled(|| unsafe {
                let c = open(id)?.Content()?;
                let Some(at) = find(&c, card, place)? else { return Ok(None) };
                let Some(o) = inside(&c, &at)?.into_iter().find(|o| o.1.eq_ignore_ascii_case(name)) else { return Ok(None) };
                let (mut best, mut s) = (0, None);
                c.Transfer()?.GetStream(&o.0, &WPD_RESOURCE_DEFAULT, STGM_READ.0, &mut best, &mut s)?;
                let s: IStream = s.ok_or_else(windows::core::Error::empty)?;
                let (mut out, mut b) = (Vec::new(), vec![0u8; best.clamp(4096, 1 << 18) as usize]);
                loop {
                    let mut n = 0;
                    s.Read(b.as_mut_ptr().cast(), b.len() as u32, Some(&mut n)).ok()?;
                    if n == 0 || out.len() > 1 << 20 {
                        return Ok(Some(out));
                    }
                    out.extend_from_slice(&b[..n as usize]);
                }
            })
            .ok()
            .flatten(),
        }
    }
}

/// With the system's own way to devices held open meanwhile.
fn cabled<T>(f: impl FnOnce() -> Result<T>) -> Result<T> {
    let _ = unsafe { CoInitializeEx(None, COINIT_MULTITHREADED) };
    let r = f();
    unsafe { CoUninitialize() };
    r
}

/// The folder at the end of a path, if it is there.
unsafe fn find(c: &IPortableDeviceContent, from: &HSTRING, path: &str) -> Result<Option<HSTRING>> {
    let mut at = from.clone();
    for part in path.split('/').filter(|p| !p.is_empty()) {
        match unsafe { inside(c, &at)? }.into_iter().find(|o| o.1.eq_ignore_ascii_case(part)) {
            Some(o) => at = o.0,
            None => return Ok(None),
        }
    }
    Ok(Some(at))
}

/// An archive that an older version of a mod has left where the new one's come.
fn left_over(name: &str, folder: &str, files: &Files) -> bool {
    let low = name.to_lowercase();
    folder.ends_with("/paks") && [".pak", ".utoc", ".ucas"].iter().any(|e| low.ends_with(e)) && !files.iter().any(|f| f.0.rsplit_once('/').is_some_and(|(d, n)| d == folder && n.eq_ignore_ascii_case(name)))
}

/// All bytes of a file on its way, piece by piece.
fn pieces(b: &Body, size: usize, take: &mut dyn FnMut(&[u8]) -> std::io::Result<()>) -> std::io::Result<()> {
    match b {
        Body::Bytes(b) => b.chunks(size).try_for_each(take),
        Body::File(p, n) => {
            let (mut f, mut part, mut left) = (File::open(p)?, vec![0u8; size], *n);
            while left > 0 {
                let k = left.min(size as u64) as usize;
                f.read_exact(&mut part[..k])?;
                take(&part[..k])?;
                left -= k as u64;
            }
            Ok(())
        }
    }
}

fn folder(d: &Path, files: &Files, tell: Tell) -> bool {
    // on the card itself, not on the way there: it may be pulled out as soon as this is done; and no half of a file stays behind
    let put = |p: &Path, b: &Body| File::create(p).and_then(|mut f| pieces(b, 1 << 22, &mut |c| f.write_all(c).inspect(|_| tell(c.len() as u64))).and_then(|_| f.sync_all()).inspect_err(|_| drop(std::fs::remove_file(p))));
    files.iter().all(|(n, b)| {
        let p = d.join(n);
        let Some(up) = p.parent() else { return false };
        if std::fs::create_dir_all(up).is_err() {
            return false;
        }
        if let Some((inner, _)) = n.rsplit_once('/') {
            for e in std::fs::read_dir(up).into_iter().flatten().flatten().filter(|e| left_over(&e.file_name().to_string_lossy(), inner, files)) {
                let _ = std::fs::remove_file(e.path());
            }
        }
        put(&p, b).is_ok()
    })
}

fn on_the_cable() -> Vec<Way> {
    unsafe {
        let _ = CoInitializeEx(None, COINIT_MULTITHREADED);
        let all = devices().unwrap_or_default().into_iter().filter_map(|id| card(&id).ok().flatten().map(|c| Way::Cable(id, c))).collect();
        CoUninitialize();
        all
    }
}

/// A string the system has made: ours to keep, the system's to throw away.
unsafe fn own(p: PWSTR) -> HSTRING {
    unsafe {
        let s = if p.is_null() { HSTRING::new() } else { HSTRING::from_wide(p.as_wide()) };
        CoTaskMemFree(Some(p.0.cast()));
        s
    }
}

unsafe fn devices() -> Result<Vec<HSTRING>> {
    unsafe {
        let m: IPortableDeviceManager = CoCreateInstance(&PortableDeviceManager, None, CLSCTX_INPROC_SERVER)?;
        let mut n = 0;
        m.GetDevices(std::ptr::null_mut(), &mut n)?;
        let mut ids = vec![PWSTR::null(); n as usize];
        if n > 0 {
            m.GetDevices(ids.as_mut_ptr(), &mut n)?;
        }
        Ok(ids.into_iter().map(|p| own(p)).filter(|s| !s.is_empty()).collect())
    }
}

/// The things inside a thing of the device: their ids and names.
unsafe fn inside(c: &IPortableDeviceContent, id: &HSTRING) -> Result<Vec<(HSTRING, String)>> {
    unsafe {
        let (e, p) = (c.EnumObjects(0, id, None)?, c.Properties()?);
        let mut out = Vec::new();
        loop {
            let (mut got, mut n) = ([PWSTR::null(); 16], 0);
            let r = e.Next(&mut got, &mut n);
            if r.is_err() || n == 0 {
                return Ok(out);
            }
            for g in &got[..n as usize] {
                let id = own(*g);
                let v = p.GetValues(&id, None)?;
                let name = v.GetStringValue(&WPD_OBJECT_ORIGINAL_FILE_NAME).or_else(|_| v.GetStringValue(&WPD_OBJECT_NAME)).map(|n| own(n).to_string_lossy()).unwrap_or_default();
                out.push((id, name));
            }
        }
    }
}

unsafe fn values(pairs: &[(&windows::Win32::Foundation::PROPERTYKEY, &HSTRING)]) -> Result<IPortableDeviceValues> {
    unsafe {
        let v: IPortableDeviceValues = CoCreateInstance(&PortableDeviceValues, None, CLSCTX_INPROC_SERVER)?;
        for (k, s) in pairs {
            v.SetStringValue(*k, *s)?;
        }
        Ok(v)
    }
}

unsafe fn open(id: &HSTRING) -> Result<IPortableDevice> {
    unsafe {
        let d: IPortableDevice = CoCreateInstance(&PortableDeviceFTM, None, CLSCTX_INPROC_SERVER)?;
        d.Open(id, &values(&[(&WPD_CLIENT_NAME, &HSTRING::from("0x1A"))])?)?;
        Ok(d)
    }
}

/// The card behind one device. None: no Switch, or not its card.
unsafe fn card(id: &HSTRING) -> Result<Option<HSTRING>> {
    unsafe {
        let c = open(id)?.Content()?;
        // DBI calls it "1: SD Card"; "5: SD Card install" is the place that installs
        for (store, name) in inside(&c, &HSTRING::from("DEVICE"))? {
            let name = name.to_lowercase();
            if name.contains("sd card") && !name.contains("install") && inside(&c, &store)?.iter().any(|o| o.1.eq_ignore_ascii_case("atmosphere")) {
                return Ok(Some(store));
            }
        }
        Ok(None)
    }
}

/// The folder at the end of a path, made if it is not there.
unsafe fn walk(c: &IPortableDeviceContent, from: &HSTRING, path: &str) -> Result<HSTRING> {
    unsafe {
        let mut at = from.clone();
        for part in path.split('/').filter(|p| !p.is_empty()) {
            at = match inside(c, &at)?.into_iter().find(|o| o.1.eq_ignore_ascii_case(part)) {
                Some(o) => o.0,
                None => {
                    let name = HSTRING::from(part);
                    let v = values(&[(&WPD_OBJECT_PARENT_ID, &at), (&WPD_OBJECT_NAME, &name), (&WPD_OBJECT_ORIGINAL_FILE_NAME, &name)])?;
                    v.SetGuidValue(&WPD_OBJECT_CONTENT_TYPE, &WPD_CONTENT_TYPE_FOLDER)?;
                    let mut new = PWSTR::null();
                    c.CreateObjectWithPropertiesOnly(&v, &mut new)?;
                    own(new)
                }
            };
        }
        Ok(at)
    }
}

unsafe fn through(id: &HSTRING, card: &HSTRING, place: &str, files: &Files, tell: Tell) -> Result<()> {
    unsafe {
        let d = open(id)?;
        let c = d.Content()?;
        let top = walk(&c, card, place)?;
        // the folders under it that were looked into, and what was in them
        let mut known: Vec<(&str, HSTRING, Vec<(HSTRING, String)>)> = Vec::new();
        for (n, b) in files {
            let (folder, name) = n.rsplit_once('/').unwrap_or(("", n));
            let k = match known.iter().position(|k| k.0 == folder) {
                Some(k) => k,
                None => {
                    let at = walk(&c, &top, folder)?;
                    let mut old = inside(&c, &at)?;
                    for o in old.extract_if(.., |o| left_over(&o.1, folder, files)) {
                        drop_one(&c, &o.0)?;
                    }
                    known.push((folder, at, old));
                    known.len() - 1
                }
            };
            let (_, at, old) = &known[k];
            if let Some(o) = old.iter().find(|o| o.1.eq_ignore_ascii_case(name)) {
                drop_one(&c, &o.0)?;
            }
            put(&c, at, name, b, tell)?;
        }
        Ok(())
    }
}

/// An older file of the same name, left from another time.
unsafe fn drop_one(c: &IPortableDeviceContent, id: &HSTRING) -> Result<()> {
    unsafe { drop_it(c, id, false) }
}

/// A file, or a folder with all that is in it.
unsafe fn drop_it(c: &IPortableDeviceContent, id: &HSTRING, whole: bool) -> Result<()> {
    unsafe {
        let all: IPortableDevicePropVariantCollection = CoCreateInstance(&PortableDevicePropVariantCollection, None, CLSCTX_INPROC_SERVER)?;
        // (the system wants a plain wide string in there, and frees it with the variant)
        let mut v = PROPVARIANT::default();
        let inner = &mut *v.Anonymous.Anonymous;
        inner.vt = VT_LPWSTR;
        inner.Anonymous.pwszVal = SHStrDupW(id)?;
        all.Add(&v)?;
        c.Delete(if whole { PORTABLE_DEVICE_DELETE_WITH_RECURSION } else { PORTABLE_DEVICE_DELETE_NO_RECURSION }.0 as u32, &all, &mut None)
    }
}

unsafe fn put(c: &IPortableDeviceContent, folder: &HSTRING, name: &str, b: &Body, tell: Tell) -> Result<()> {
    unsafe {
        let name = HSTRING::from(name);
        let v = values(&[(&WPD_OBJECT_PARENT_ID, folder), (&WPD_OBJECT_NAME, &name), (&WPD_OBJECT_ORIGINAL_FILE_NAME, &name)])?;
        v.SetUnsignedLargeIntegerValue(&WPD_OBJECT_SIZE, b.size())?;
        v.SetGuidValue(&WPD_OBJECT_CONTENT_TYPE, &WPD_CONTENT_TYPE_GENERIC_FILE)?;
        let (mut s, mut best, mut cookie) = (None, 0u32, PWSTR::null());
        c.CreateObjectWithPropertiesAndData(&v, &mut s, &mut best, &mut cookie)?;
        CoTaskMemFree(Some(cookie.0.cast()));
        let s: IStream = s.ok_or_else(windows::core::Error::empty)?;
        pieces(b, best.clamp(4096, 1 << 20) as usize, &mut |part| {
            let mut n = 0;
            s.Write(part.as_ptr().cast(), part.len() as u32, Some(&mut n)).ok().map_err(std::io::Error::other)?;
            if n as usize != part.len() {
                return Err(std::io::ErrorKind::WriteZero.into());
            }
            tell(n as u64);
            Ok(())
        })
        .map_err(|_| windows::core::Error::empty())?;
        s.Commit(STGC_DEFAULT)
    }
}
