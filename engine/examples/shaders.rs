//! shaders <dump> <port folder> <translate.exe> <uam.exe> <out.pack> [pack to compare with] ...: the whole shader step, timed and compared entry by entry.
use std::collections::HashMap;
use std::time::Instant;
fn entries(b: &[u8]) -> HashMap<u64, &[u8]> {
    let n = u32::from_le_bytes(b[8..12].try_into().unwrap()) as usize;
    (0..n).map(|i| { let e = &b[16 + 16 * i..]; let v = |a: usize| u32::from_le_bytes(e[a..a + 4].try_into().unwrap()) as usize; (u64::from_le_bytes(e[..8].try_into().unwrap()), &b[v(8)..v(8) + v(12)]) }).collect()
}
fn main() {
    let a: Vec<String> = std::env::args().skip(1).collect();
    let t = Instant::now();
    let r = (|| -> engine::Res<()> {
        let d = engine::dump::Dump::open(a[0].as_ref())?;
        let main = engine::nso::read(&d.whole("exefs/main")?)?;
        let p = engine::paks::Paks::open(&d, &main)?;
        let index = engine::shaders::Index::read(&std::fs::read_to_string(format!("{}/shaders.idx", a[1]))?)?;
        let s = engine::shaders::collect(&d.random(engine::config::ARCHIVE).unwrap(), &p, &index, |_| true)?;
        println!("{:.1} s: {} shaders out of the dump", t.elapsed().as_secs_f64(), s.len());
        let mut own = Vec::new();
        for f in std::fs::read_dir(format!("{}/recipes", a[1]))?.flatten() { own.extend(engine::shaders::recipes(&std::fs::read_to_string(f.path())?)?); }
        println!("{:.1} s: {} recipes", t.elapsed().as_secs_f64(), own.len());
        let tools = engine::shaders::Tools { translate: (&a[2]).into(), uam: (&a[3]).into() };
        let n = std::env::var("WORKERS").ok().and_then(|v| v.parse().ok()).unwrap_or(engine::shaders::workers());
        let k = engine::shaders::build(&tools, &s, &own, n, &|n, _| { if n % 6000 == 0 { println!("{:.1} s: {n}", t.elapsed().as_secs_f64()); } true })?;
        println!("{:.1} s: {} shaders, {} left out {:x?}, {} bytes", t.elapsed().as_secs_f64(), k.shaders, k.left_out.len(), &k.left_out[..k.left_out.len().min(6)], k.bytes.len());
        std::fs::write(&a[4], &k.bytes)?;
        let files: Vec<Vec<u8>> = a[5..].iter().map(|f| std::fs::read(f).unwrap()).collect();
        let mut want = HashMap::new();
        for f in &files { want.extend(entries(f)); }
        let got = entries(&k.bytes);
        let same = got.iter().filter(|(k, v)| want.get(k) == Some(v)).count();
        let differ: Vec<_> = got.iter().filter(|(k, v)| want.get(*k).is_some_and(|w| w != *v)).map(|x| format!("{:016x}", x.0)).collect();
        println!("against the packs given: {same} the same, {} differ {:?}, {} only here, {} missing here {:?}", differ.len(), &differ[..differ.len().min(24)], got.keys().filter(|k| !want.contains_key(k)).count(), want.keys().filter(|k| !got.contains_key(k)).count(), want.keys().filter(|k| !got.contains_key(k)).take(6).map(|k| format!("{k:016x}")).collect::<Vec<_>>());
        Ok(())
    })();
    if let Err(e) = r { println!("{:.1} s: {e}", t.elapsed().as_secs_f64()); }
}
