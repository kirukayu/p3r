//! huge <dump> <port/lod.shaders> <port/lod.lists> <out>: the lists of the largest models alone.
//! huge <dump> --every <name> <out>: every list of every way for one of them, to choose from: part, way, step (i32), how far off (f32), count, indices.
use std::io::Write;
use std::sync::Mutex;

fn main() {
    let a: Vec<String> = std::env::args().skip(1).collect();
    let d = engine::dump::Dump::open(a[0].as_ref()).unwrap();
    let main = engine::nso::read(&d.whole("exefs/main").unwrap()).unwrap();
    let p = engine::paks::Paks::open(&d, &main).unwrap();
    let t = std::time::Instant::now();
    if a[1] == "--every" {
        let out = Mutex::new((std::io::BufWriter::with_capacity(1 << 22, std::fs::File::create(&a[3]).unwrap()), 0usize));
        let n = engine::huge::every(&p, &a[2], 6, &|part, way, step, x, off| {
            let mut b: Vec<u8> = [part as i32, way as i32, step].iter().flat_map(|v| v.to_le_bytes()).collect();
            b.extend(off.to_le_bytes());
            b.extend((x.len() as u32).to_le_bytes());
            b.extend(x.iter().flat_map(|v| v.to_le_bytes()));
            let mut o = out.lock().unwrap();
            o.0.write_all(&b).unwrap();
            o.1 += 1;
        });
        println!("{:.1} s: {} parts, {} lists", t.elapsed().as_secs_f64(), n.unwrap(), out.lock().unwrap().1);
        return;
    }
    let b = engine::huge::build(&p, &std::fs::read(&a[1]).unwrap(), &std::fs::read_to_string(&a[2]).unwrap(), 6, &|| true).unwrap();
    std::fs::write(&a[3], &b).unwrap();
    println!("{:.1} s: {} bytes", t.elapsed().as_secs_f64(), b.len());
}
