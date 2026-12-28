//! The icon and the words Windows shows about the program, and the shaders: compiled here from shaders/*.hlsl by the compiler every Windows has.

#[path = "res.rs"]
mod res;

use std::path::PathBuf;
use windows::Win32::Graphics::Direct3D::Fxc::*;
use windows::Win32::Graphics::Direct3D::ID3DBlob;
use windows::core::{PCSTR, s};

fn bytes(b: &ID3DBlob) -> &[u8] {
    unsafe { std::slice::from_raw_parts(b.GetBufferPointer() as *const u8, b.GetBufferSize()) }
}

fn shader(name: &str, target: PCSTR) {
    let read = |n: &str| std::fs::read_to_string(format!("shaders/{n}.hlsl")).unwrap().replace("\r\n", "\n");
    let text = format!("{}\n{}", read("frame"), read(name));
    let (mut code, mut said) = (None, None);
    let flags = D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_ENABLE_STRICTNESS;
    let ok = unsafe { D3DCompile(text.as_ptr().cast(), text.len(), s!("shader"), None, None, s!("main"), target, flags, 0, &mut code, Some(&mut said)) };
    if ok.is_err() {
        panic!("{name}: {}", said.map(|b| String::from_utf8_lossy(bytes(&b)).into_owned()).unwrap_or_default());
    }
    // nothing but the program itself: no names, no version of the compiler
    let code: ID3DBlob = code.unwrap();
    let bare = unsafe { D3DStripShader(code.GetBufferPointer(), code.GetBufferSize(), 7) }.unwrap();
    std::fs::write(PathBuf::from(std::env::var("OUT_DIR").unwrap()).join(format!("{name}.cso")), bytes(&bare)).unwrap();
}

fn main() {
    println!("cargo:rerun-if-changed=res.rs");
    println!("cargo:rerun-if-changed=shaders");
    shader("corner", s!("vs_4_0"));
    for n in ["fog", "window"] {
        shader(n, s!("ps_4_0"));
    }
    res::put("0x1A-P3R.exe", "0x1A P3R: an installable title from your own game dump", "icon.ico");
}
