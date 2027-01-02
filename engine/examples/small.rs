//! small <dump> <folder> <both | en | ja> <films: 0 | 1> [threads] [sounds.tab]: the two archives of the smaller game, as the builder would put them into the title
use engine::small::{Choice, Voices, prepare};
use std::io::{Read, Write};
fn main() {
    let a: Vec<String> = std::env::args().collect();
    let d = engine::dump::Dump::open(a[1].as_ref()).unwrap();
    let main = engine::nso::read(&d.whole("exefs/main").unwrap()).unwrap();
    let lock = engine::paks::Lock::new(&engine::paks::key(&main).unwrap());
    let choice = Choice { voices: match a[3].as_str() { "en" => Voices::English, "ja" => Voices::Japanese, _ => Voices::Both }, films: a[4] == "1", loose: true };
    let sounds = a.get(6).map(|p| std::sync::Arc::new(engine::small::Sounds { key: engine::sounds::key(&main).unwrap(), table: engine::sounds::Table::read(&std::fs::read(p).unwrap()).unwrap() }));
    let threads = a.get(5).map_or(engine::shaders::workers(), |t| t.parse().unwrap());
    let (t, said) = (std::time::Instant::now(), std::sync::atomic::AtomicU64::new(0));
    let s = prepare(&d, &lock, choice, sounds, a[2].as_ref(), threads, &|done, of| {
        let p = done * 20 / of.max(1);
        if said.swap(p, std::sync::atomic::Ordering::Relaxed) != p {
            println!("  films {} %, {:.0} s", p * 5, t.elapsed().as_secs_f64());
        }
        true
    })
    .unwrap();
    for n in ["romfs/xrd777/Content/Paks/pakchunk0-Sage.pak", "romfs/xrd777/Content/Paks/pakchunk1-Sage.pak"] {
        let (old, size) = (d.files[n].size, s.size(n).unwrap());
        println!("{n}: {old} -> {size}");
        if a[2] == "-" { continue }
        let mut r = s.anew(n, d.stream(n).unwrap()).unwrap();
        let mut o = std::io::BufWriter::with_capacity(1 << 20, std::fs::File::create(std::path::Path::new(&a[2]).join(n.rsplit('/').next().unwrap())).unwrap());
        let (mut b, mut k) = (vec![0; 1 << 20], 0u64);
        loop { let n = r.read(&mut b).unwrap(); if n == 0 { break } o.write_all(&b[..n]).unwrap(); k += n as u64; }
        o.flush().unwrap();
        assert_eq!(k, size);
    }
    println!("{:?}, {:.0} s", s.mark(), t.elapsed().as_secs_f64());
}
