#[path = "../app/res.rs"]
mod res;

fn main() {
    println!("cargo:rerun-if-changed=../app/res.rs");
    res::put("p3r-cli.exe", "0x1A P3R for the command line", "../app/icon.ico");
}
