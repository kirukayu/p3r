//! films <folder of .264 runs> <threads> <quality in tenths, with commas> [keep | c]: each run anew: its size and how close it stays. c: also without the processor's own ways, and whether that is the same
use std::sync::atomic::{AtomicUsize, Ordering};
fn main() {
    let a: Vec<String> = std::env::args().collect();
    let with: Vec<i32> = a[3].split(',').map(|q| q.parse().unwrap()).collect();
    let more = a.get(4).map_or("", |m| m.as_str());
    let mut l: Vec<_> = std::fs::read_dir(&a[1]).unwrap().flatten().map(|f| f.path()).filter(|p| p.extension().is_some_and(|e| e == "264") && !p.file_name().unwrap().to_string_lossy().contains('~')).collect();
    l.sort();
    let n = AtomicUsize::new(0);
    std::thread::scope(|s| {
        for _ in 0..a[2].parse().unwrap() {
            s.spawn(|| {
                while let Some(p) = l.get(n.fetch_add(1, Ordering::Relaxed)) {
                    let (b, name) = (std::fs::read(p).unwrap(), p.file_stem().unwrap().to_string_lossy().into_owned());
                    let all = engine::films::apart(&b);
                    let mut line = format!("{name}\t{}\t{}\t", all.len(), b.len());
                    line += &format!("hard {:.2}\t", engine::films::hardness(&all).map_or(-1.0, |h| h as f64 / 100.0));
                    for q in &with {
                        let t = std::time::Instant::now();
                        let Some((new, db)) = engine::films::trial(&all, *q, true) else { line += "cannot "; continue };
                        line += &format!("{q}:{}:{db:.2}:{:.1} ", new.iter().map(Vec::len).sum::<usize>(), all.len() as f64 / t.elapsed().as_secs_f64());
                        if more == "c" {
                            line += if engine::films::trial(&all, *q, false).is_some_and(|c| c.0 == new) { "same " } else { "OTHER " };
                        }
                        if more == "keep" {
                            std::fs::write(p.with_file_name(format!("{name}~{q}.264")), new.concat()).unwrap();
                        }
                    }
                    println!("{line}");
                }
            });
        }
    });
}
