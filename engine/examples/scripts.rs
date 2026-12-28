//! scripts <dump> <port folder> <folder with the packs in use>: makes the changed scripts and compares what they hold.
use std::collections::BTreeMap;

fn holds(b: &[u8], lock: &engine::paks::Lock) -> BTreeMap<(String, u64), (u64, u64, usize, Vec<u8>)> {
    let q = |a: usize| u64::from_le_bytes(b[a..a + 8].try_into().unwrap());
    let (n, es) = (u32::from_le_bytes(b[8..12].try_into().unwrap()) as usize, u32::from_le_bytes(b[12..16].try_into().unwrap()) as usize);
    (0..n)
        .map(|i| {
            let e = 16 + es * i;
            let path = String::from_utf8_lossy(&b[e..e + 0x100]).trim_end_matches('\0').to_string();
            let (size, off, len, at, sum) = (q(e + 0x100), q(e + 0x108), q(e + 0x110) as usize, q(e + 0x118) as usize, q(e + 0x120));
            let mut d = b[at..at + len].to_vec();
            lock.open(&mut d);
            ((path, off), (size, sum, len, engine::z::unpack(&d, 65536).unwrap()))
        })
        .collect()
}

fn main() {
    let a: Vec<String> = std::env::args().skip(1).collect();
    let t = std::time::Instant::now();
    let d = engine::dump::Dump::open(a[0].as_ref()).unwrap();
    let main = engine::nso::read(&d.whole("exefs/main").unwrap()).unwrap();
    let p = engine::paks::Paks::open(&d, &main).unwrap();
    let list = std::fs::read_to_string(format!("{}/scripts.patch", a[1])).unwrap();
    let made = engine::scripts::build(&list, &d, &p, &main).unwrap();
    let ini = engine::config::build(&std::fs::read_to_string(format!("{}/config.txt", a[1])).unwrap(), &d.random(engine::config::ARCHIVE).unwrap(), &p).unwrap();
    println!("the game's settings: {} bytes; the same file: {}", ini.len(), std::fs::read(format!("{}/config.pak", a[2])).is_ok_and(|w| w == ini));
    println!("{:.1} s: {} files", t.elapsed().as_secs_f64(), made.len());
    for (n, b) in &made {
        let Ok(w) = std::fs::read(format!("{}/{n}", a[2])) else { println!("{n}: nothing to compare with"); continue };
        let (x, y) = (holds(b, &p.lock), holds(&w, &p.lock));
        println!("{n}: {} blocks, {} bytes; the same contents: {}", x.len(), b.len(), x == y);
    }
}
