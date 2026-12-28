//! code <dump> <folder with the port's own rewritten modules> [patch list] [words the settings change]: the four modules rewritten, compared byte by byte.
use std::time::Instant;
fn main() {
    let a: Vec<String> = std::env::args().skip(1).collect();
    let d = engine::dump::Dump::open(a[0].as_ref()).unwrap();
    for n in ["rtld", "subsdk0", "sdk", "main"] {
        let t = Instant::now();
        let m = engine::nso::read(&d.whole(&format!("exefs/{n}")).unwrap()).unwrap();
        let mut f = engine::a57::fix(&m).unwrap();
        let same = |f: &engine::a57::Fixed, file: &str| match std::fs::read(format!("{}/{file}", a[1])).map(|b| engine::nso::read(&b)) {
            Ok(Ok(w)) => {
                let image = f.image.len() == w.image.len() && f.image == w.image;
                let first = f.image.iter().zip(&w.image).position(|(x, y)| x != y);
                format!("{} {:?} segments {} build {} bss {}", if image { "SAME" } else { "DIFFERENT" }, first.map(|v| format!("{v:#x}")), f.segments == w.segments, f.build == w.build, f.bss == w.bss)
            }
            e => format!("{:?}", e.map(|_| ()).map_err(|e| e.to_string())),
        };
        println!("{n}: {} in {:.2} s", same(&f, n), t.elapsed().as_secs_f64());
        println!("  note {}", f.note(n) == std::fs::read_to_string(format!("{}/{n}.a57fix.ini", a[1])).unwrap_or_default());
        if n == "main" && a.len() > 3 {
            f.patch(&engine::a57::patches(&std::fs::read_to_string(&a[2]).unwrap()).unwrap()).unwrap();
            println!("  patched: {}", same(&f, "main.preset720e_taa16_ring_nopp3"));
            let t = Instant::now();
            let w: Vec<u32> = std::fs::read_to_string(&a[3]).unwrap().split_whitespace().map(|x| u32::from_str_radix(x, 16).unwrap()).collect();
            let k = f.slim(&m, &w).unwrap();
            println!("  slim: {k} shorter; {} in {:.2} s", same(&f, "main.preset720e_taa16_ring_nopp3_slim"), t.elapsed().as_secs_f64());
            let b = f.file();
            println!("  file: {} bytes, reads back {}", b.len(), engine::nso::read(&b).unwrap().image == f.image);
        }
    }
}
