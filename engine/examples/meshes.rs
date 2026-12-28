//! meshes <dump> <port's own lists or -> <out> [file to compare with]
fn table(b: &[u8]) -> std::collections::BTreeMap<(u64, u32), (Vec<u8>, &[u8])> {
    let v = |a: usize| u32::from_le_bytes(b[a..a + 4].try_into().unwrap()) as usize;
    let n = v(8);
    (0..n).map(|k| { let e = 16 + 48 * k; let at = 16 + 48 * n + v(e + 20); let mut h = b[e + 8..e + 48].to_vec(); h[12..16].fill(0); ((u64::from_le_bytes(b[e..e + 8].try_into().unwrap()), v(e + 12) as u32), (h, &b[at..at + 2 * v(e + 16)])) }).collect()
}
fn main() {
    let a: Vec<String> = std::env::args().skip(1).collect();
    let t = std::time::Instant::now();
    let d = engine::dump::Dump::open(a[0].as_ref()).unwrap();
    let main = engine::nso::read(&d.whole("exefs/main").unwrap()).unwrap();
    let p = engine::paks::Paks::open(&d, &main).unwrap();
    let more = if a[1] == "-" { Vec::new() } else { std::fs::read(&a[1]).unwrap() };
    let b = engine::meshes::build(&p, &more, 11, &|_, _| true).unwrap();
    std::fs::write(&a[2], &b).unwrap();
    println!("{:.1} s: {} bytes, {} lists", t.elapsed().as_secs_f64(), b.len(), table(&b).len());
    if let Some(w) = a.get(3) {
        let w = std::fs::read(w).unwrap();
        let (x, y) = (table(&b), table(&w));
        let same = x.iter().filter(|(k, v)| y.get(k) == Some(v)).count();
        println!("same file: {}; {} lists the same, {} differ, {} only here, {} missing", b == w, same, x.iter().filter(|(k, v)| y.get(k).is_some_and(|u| u != *v)).count(), x.keys().filter(|k| !y.contains_key(k)).count(), y.keys().filter(|k| !x.contains_key(k)).count());
    }
}
