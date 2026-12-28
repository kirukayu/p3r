//! unzstd <folder>: every *.zst in it unpacked in two ways (at once, as a stream read in odd pieces) and compared with the file of the same name without .zst.
use std::io::Read;
fn main() {
    let dir = std::env::args().nth(1).unwrap();
    let (mut n, mut wrong, mut bytes) = (0, Vec::new(), 0usize);
    let t = std::time::Instant::now();
    for e in std::fs::read_dir(&dir).unwrap().flatten() {
        let p = e.path();
        if p.extension().is_none_or(|x| x != "zst") { continue; }
        let (z, want) = (std::fs::read(&p).unwrap(), std::fs::read(p.with_extension("")).unwrap());
        let once = engine::zstd::unpack(&z, want.len() + 1);
        let stream = engine::zstd::Reader::new(&z[..]).and_then(|mut r| { let mut o = Vec::new(); let mut b = vec![0; 77_777]; loop { let k = r.read(&mut b)?; if k == 0 { break Ok(o); } o.extend_from_slice(&b[..k]); } });
        n += 1; bytes += want.len();
        if !once.as_ref().is_ok_and(|o| *o == want) || !stream.as_ref().is_ok_and(|o| *o == want) { wrong.push(format!("{:?}: {:?} {:?}", p.file_name().unwrap(), once.map(|o| o.len()).map_err(|e| e.to_string()), stream.map(|o| o.len()).map_err(|e| e.to_string()))); }
        // damaged input must end in an error or other bytes, never in a crash
        for k in 0..24 { let mut d = z.clone(); let at = (k * 7919 + 13) % d.len(); d[at] ^= 1 << (k % 8); let _ = engine::zstd::unpack(&d, want.len() + 1); d.truncate(at); let _ = engine::zstd::unpack(&d, want.len() + 1); }
    }
    println!("{n} frames, {} MB, {} wrong, {:.1} s", bytes / 1_000_000, wrong.len(), t.elapsed().as_secs_f64());
    for w in wrong.iter().take(10) { println!("  {w}"); }
}
