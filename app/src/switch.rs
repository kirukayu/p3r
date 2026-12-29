//! The ways to the Switch's card: in this computer, through the cable (DBI's MTP responder), or by hand.

use std::fs::File;
use std::io::Write;
use std::path::{Path, PathBuf};

use engine::saves::PLACE;
use windows::Win32::Devices::PortableDevices::*;
use windows::Win32::Storage::FileSystem::{GetDriveTypeW, GetLogicalDrives};
use windows::Win32::System::Com::StructuredStorage::PROPVARIANT;
use windows::Win32::System::Com::*;
use windows::Win32::System::Variant::VT_LPWSTR;
use windows::Win32::UI::Shell::SHStrDupW;
use windows::core::{HSTRING, PWSTR, Result};

type Files = [(String, Vec<u8>)];

/// Beside what the player chose, as it has to lie on the card.
pub fn folder(to: &Path, files: &Files) -> bool {
    let d = to.join(PLACE);
    // on the card itself, not on the way there: it may be pulled out as soon as this is done; and no half of a save stays behind
    let put = |p: &Path, b: &[u8]| File::create(p).and_then(|mut f| f.write_all(b).and_then(|_| f.sync_all()).inspect_err(|_| drop(std::fs::remove_file(p))));
    std::fs::create_dir_all(&d).is_ok() && files.iter().all(|(n, b)| put(&d.join(n), b).is_ok())
}

pub const CARD: u32 = 2;
pub const DISK: u32 = 3;

/// A drive of this kind that looks like the card of a Switch with Atmosphère. A disk may well be one in a reader, or hold a copy of a card: it comes last.
pub fn card(files: &Files, kind: u32) -> bool {
    let mask = unsafe { GetLogicalDrives() };
    (0..26u8)
        .filter(|i| mask >> i & 1 == 1)
        .map(|i| PathBuf::from(format!("{}:\\", (b'A' + i) as char)))
        .filter(|d| unsafe { GetDriveTypeW(&HSTRING::from(d.as_path())) } == kind)
        .find(|d| d.join("atmosphere").is_dir() && d.join("switch").is_dir())
        .is_some_and(|d| folder(&d, files))
}

pub fn cable(files: &Files) -> bool {
    unsafe {
        let _ = CoInitializeEx(None, COINIT_MULTITHREADED);
        let there = devices().unwrap_or_default().into_iter().any(|id| through(&id, files).unwrap_or(false));
        CoUninitialize();
        there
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

/// Into the card behind one device. False: no Switch, or not its card.
unsafe fn through(id: &HSTRING, files: &Files) -> Result<bool> {
    unsafe {
        let d: IPortableDevice = CoCreateInstance(&PortableDeviceFTM, None, CLSCTX_INPROC_SERVER)?;
        d.Open(id, &values(&[(&WPD_CLIENT_NAME, &HSTRING::from("0x1A"))])?)?;
        let c = d.Content()?;
        // DBI calls it "1: SD Card"; "5: SD Card install" is the place that installs
        for (store, name) in inside(&c, &HSTRING::from("DEVICE"))? {
            let name = name.to_lowercase();
            if !name.contains("sd card") || name.contains("install") {
                continue;
            }
            let mut at = store;
            if !inside(&c, &at)?.iter().any(|o| o.1.eq_ignore_ascii_case("atmosphere")) {
                continue;
            }
            for part in PLACE.split('/') {
                at = match inside(&c, &at)?.into_iter().find(|o| o.1.eq_ignore_ascii_case(part)) {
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
            let old = inside(&c, &at)?;
            for (n, b) in files {
                if let Some(o) = old.iter().find(|o| o.1.eq_ignore_ascii_case(n)) {
                    drop_one(&c, &o.0)?;
                }
                put(&c, &at, n, b)?;
            }
            return Ok(true);
        }
        Ok(false)
    }
}

/// An older file of the same name, left from another time.
unsafe fn drop_one(c: &IPortableDeviceContent, id: &HSTRING) -> Result<()> {
    unsafe {
        let all: IPortableDevicePropVariantCollection = CoCreateInstance(&PortableDevicePropVariantCollection, None, CLSCTX_INPROC_SERVER)?;
        // (the system wants a plain wide string in there, and frees it with the variant)
        let mut v = PROPVARIANT::default();
        let inner = &mut *v.Anonymous.Anonymous;
        inner.vt = VT_LPWSTR;
        inner.Anonymous.pwszVal = SHStrDupW(id)?;
        all.Add(&v)?;
        c.Delete(PORTABLE_DEVICE_DELETE_NO_RECURSION.0 as u32, &all, &mut None)
    }
}

unsafe fn put(c: &IPortableDeviceContent, folder: &HSTRING, name: &str, b: &[u8]) -> Result<()> {
    unsafe {
        let name = HSTRING::from(name);
        let v = values(&[(&WPD_OBJECT_PARENT_ID, folder), (&WPD_OBJECT_NAME, &name), (&WPD_OBJECT_ORIGINAL_FILE_NAME, &name)])?;
        v.SetUnsignedLargeIntegerValue(&WPD_OBJECT_SIZE, b.len() as u64)?;
        v.SetGuidValue(&WPD_OBJECT_CONTENT_TYPE, &WPD_CONTENT_TYPE_GENERIC_FILE)?;
        let (mut s, mut best, mut cookie) = (None, 0u32, PWSTR::null());
        c.CreateObjectWithPropertiesAndData(&v, &mut s, &mut best, &mut cookie)?;
        CoTaskMemFree(Some(cookie.0.cast()));
        let s: IStream = s.ok_or_else(windows::core::Error::empty)?;
        for part in b.chunks(best.clamp(4096, 1 << 20) as usize) {
            let mut n = 0;
            s.Write(part.as_ptr().cast(), part.len() as u32, Some(&mut n)).ok()?;
            if n as usize != part.len() {
                return Err(windows::core::Error::empty());
            }
        }
        s.Commit(STGC_DEFAULT)
    }
}
