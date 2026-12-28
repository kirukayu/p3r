// What Windows shows about a program: its icon, its version, and that it asks for no rights. Written as a .res file the linker takes, by the
// forty lines below: nothing else is needed to build, and the bytes are the same every time.

use std::path::PathBuf;

fn wide(s: &str) -> Vec<u8> {
    s.encode_utf16().chain([0]).flat_map(u16::to_le_bytes).collect()
}

fn pad(b: &mut Vec<u8>) {
    while b.len() % 4 != 0 {
        b.push(0);
    }
}

fn resource(out: &mut Vec<u8>, kind: u16, name: u16, language: u16, data: &[u8]) {
    out.extend((data.len() as u32).to_le_bytes());
    out.extend(32u32.to_le_bytes());
    for v in [0xFFFF, kind, 0xFFFF, name, 0, 0, 0x1030, language, 0, 0, 0, 0u16] {
        out.extend(v.to_le_bytes());
    }
    out.extend(data);
    pad(out);
}

/// A block of the version's tree: length, length of the value, kind (1: text), key, value, children.
fn block(key: &str, value: &[u8], count: usize, text: bool, children: &[Vec<u8>]) -> Vec<u8> {
    let mut b = vec![0, 0];
    b.extend((count as u16).to_le_bytes());
    b.extend((text as u16).to_le_bytes());
    b.extend(wide(key));
    pad(&mut b);
    b.extend(value);
    for c in children {
        pad(&mut b);
        b.extend(c);
    }
    let n = b.len() as u16;
    b[..2].copy_from_slice(&n.to_le_bytes());
    b
}

fn version(file: &str, about: &str) -> Vec<u8> {
    let v: Vec<u16> = std::env::var("CARGO_PKG_VERSION").unwrap().split('.').map(|p| p.parse().unwrap()).chain([0]).collect();
    let mut fixed = Vec::new();
    let (hi, lo) = ((v[0] as u32) << 16 | v[1] as u32, (v[2] as u32) << 16 | v[3] as u32);
    for x in [0xFEEF_04BD, 0x1_0000, hi, lo, hi, lo, 0x3F, 0, 0x4_0004, 1, 0, 0, 0u32] {
        fixed.extend(x.to_le_bytes());
    }
    let number = format!("{}.{}.{}", v[0], v[1], v[2]);
    let say = |k: &str, t: &str| block(k, &wide(t), t.encode_utf16().count() + 1, true, &[]);
    let table = block("040904B0", &[], 0, true, &[
        say("CompanyName", "0x1A"),
        say("FileDescription", about),
        say("FileVersion", &number),
        say("InternalName", file),
        say("LegalCopyright", "Free software under the GNU GPL, version 2. Not affiliated with ATLUS or SEGA."),
        say("OriginalFilename", file),
        say("ProductName", "0x1A P3R"),
        say("ProductVersion", &number),
    ]);
    let strings = block("StringFileInfo", &[], 0, true, &[table]);
    let words = block("VarFileInfo", &[], 0, true, &[block("Translation", &[9, 4, 0xB0, 4], 4, false, &[])]);
    block("VS_VERSION_INFO", &fixed, fixed.len(), false, &[strings, words])
}

const MANIFEST: &str = r#"<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <trustInfo xmlns="urn:schemas-microsoft-com:asm.v3"><security><requestedPrivileges><requestedExecutionLevel level="asInvoker" uiAccess="false"/></requestedPrivileges></security></trustInfo>
  <compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1"><application><supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/></application></compatibility>
  <application xmlns="urn:schemas-microsoft-com:asm.v3"><windowsSettings>
    <dpiAwareness xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">PerMonitorV2</dpiAwareness>
    <longPathAware xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">true</longPathAware>
    <activeCodePage xmlns="http://schemas.microsoft.com/SMI/2019/WindowsSettings">UTF-8</activeCodePage>
  </windowsSettings></application>
</assembly>
"#;

pub fn put(file: &str, about: &str, icon: &str) {
    println!("cargo:rerun-if-changed={icon}");
    if std::env::var("CARGO_CFG_TARGET_ENV").as_deref() != Ok("msvc") {
        return;
    }
    let ico = std::fs::read(icon).unwrap();
    let count = u16::from_le_bytes([ico[4], ico[5]]) as usize;
    let mut out = Vec::new();
    // an empty one stands first in every .res file
    out.extend([0, 0, 0, 0, 32, 0, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0]);
    out.extend([0; 16]);
    let mut group = ico[..6].to_vec();
    for i in 0..count {
        let e = &ico[6 + 16 * i..22 + 16 * i];
        let v = |a: usize| u32::from_le_bytes(e[a..a + 4].try_into().unwrap()) as usize;
        resource(&mut out, 3, i as u16 + 1, 0, &ico[v(12)..v(12) + v(8)]);
        group.extend(&e[..12]);
        group.extend((i as u16 + 1).to_le_bytes());
    }
    resource(&mut out, 14, 1, 0, &group);
    resource(&mut out, 16, 1, 0x409, &version(file, about));
    resource(&mut out, 24, 1, 0x409, MANIFEST.as_bytes());
    let to = PathBuf::from(std::env::var("OUT_DIR").unwrap()).join("about.res");
    std::fs::write(&to, out).unwrap();
    println!("cargo:rustc-link-arg-bins={}", to.display());
}
