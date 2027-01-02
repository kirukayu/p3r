//! look <dump>: what the window does with a dump before it says anything, and how long that takes.
use std::time::Instant;
fn main() {
    let path = std::env::args().nth(1).expect("look <dump>");
    let t = Instant::now();
    let d = engine::dump::Dump::open(path.as_ref()).unwrap_or_else(|e| panic!("{e}"));
    println!("{:.2} s  version {}, {} files, add-ons {:?}, keys needed: {}", t.elapsed().as_secs_f64(), d.version, d.files.len(), d.addons, engine::build::needs_keys(&d.addons, false));
    println!("        archives that lie packed {:.2} GB; room for the port {:.2} GB, for all {:.2} GB", d.packed() as f64 / 1e9, engine::build::room_for(&d, false, Default::default()) as f64 / 1e9, engine::build::room_for(&d, true, Default::default()) as f64 / 1e9);
    let main = engine::nso::read(&d.whole("exefs/main").unwrap()).unwrap();
    let p = engine::paks::Paks::open(&d, &main).unwrap_or_else(|e| panic!("{e}"));
    println!("{:.2} s  the archives are open, {} names", t.elapsed().as_secs_f64(), p.names.len());
    let i = engine::icon::inside(&p).unwrap_or_else(|e| panic!("{e}"));
    println!("{:.2} s  the hero {}x{}, the name {}x{}", t.elapsed().as_secs_f64(), i[0].w, i[0].h, i[1].w, i[1].h);
}
