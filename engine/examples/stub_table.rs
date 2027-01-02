//! For whoever makes the port: `stub_table <dump> <port folder> <out: shaders.stub>`: the table of all shaders without their code out of every package of the game; which packages it takes beside those the builder reads for the shaders
//! anyway (port/shaders.idx), for port/stubs.idx; and whether the builder's way, out of those alone, gives the same.
use std::collections::{HashMap, HashSet};
use std::sync::Mutex;
use std::sync::atomic::{AtomicUsize, Ordering::Relaxed};

use engine::stubs::{Table, lists};

fn main() {
    let a: Vec<String> = std::env::args().collect();
    let d = engine::dump::Dump::open(a[1].as_ref()).unwrap();
    let main = engine::nso::read(&d.whole("exefs/main").unwrap()).unwrap();
    let paks = engine::paks::Paks::open(&d, &main).unwrap();
    let all: Vec<String> = engine::stubs::everywhere(&paks, 6).into_iter().map(|x| x.2).collect();
    let (next, got) = (AtomicUsize::new(0), Mutex::new((Table::default(), HashMap::<String, HashSet<u64>>::new(), 0usize)));
    std::thread::scope(|s| {
        for _ in 0..4 {
            s.spawn(|| {
                loop {
                    let Some(p) = all.get(next.fetch_add(1, Relaxed)) else { break };
                    let b = paks.asset(p).unwrap().0;
                    let (mut t, l) = (Table::default(), lists(&b));
                    t.add(&b).unwrap();
                    let mut g = got.lock().unwrap();
                    g.0.merge(t);
                    g.2 += l.iter().map(|l| l.len()).sum::<usize>();
                    g.1.insert(p.clone(), l.iter().flatten().map(|e| u64::from_le_bytes(e.hash[..8].try_into().unwrap())).collect());
                }
            });
        }
    });
    let (mut table, has, n) = got.into_inner().unwrap();
    // the engine's own, out of the older archive
    let global = engine::shaders::global(&d.random(engine::config::ARCHIVE).unwrap()).unwrap();
    let before = table.len();
    table.add(&global).unwrap();
    println!("{n} records in {} packages; {before} different ones without constants, {} with the engine's own ({} there)", all.len(), table.len(), lists(&global).iter().map(|l| l.len()).sum::<usize>());
    let f = table.file();
    std::fs::write(&a[3], &f).unwrap();
    println!("{}: {} bytes", a[3], f.len());
    let idx: Vec<String> = std::fs::read_to_string(std::path::Path::new(&a[2]).join("shaders.idx")).unwrap().lines().filter_map(|l| l.strip_prefix("@ ").and_then(|l| l.split_once(' ')).map(|x| x.1.to_string())).collect();
    let mut left: HashSet<u64> = has.values().flatten().copied().collect();
    for p in &idx {
        if let Some(h) = has.get(p) {
            h.iter().for_each(|x| { left.remove(x); });
        }
    }
    println!("{} packages for the shaders; {} hashes are in none of them", idx.len(), left.len());
    let mut more = Vec::new();
    while !left.is_empty() {
        let (p, h) = has.iter().max_by_key(|(p, h)| (h.iter().filter(|x| left.contains(*x)).count(), std::cmp::Reverse((*p).clone()))).unwrap();
        h.iter().for_each(|x| { left.remove(x); });
        more.push(p.clone());
    }
    more.sort();
    println!("{} packages more", more.len());
    std::fs::write(std::path::Path::new(&a[3]).with_file_name("stubs.idx"), more.iter().map(|p| p.clone() + "\n").collect::<String>()).unwrap();
    let mut t = Table::default();
    for p in idx.iter().filter(|p| !p.ends_with(".bin")).chain(&more) {
        t.add(&paks.asset(p).unwrap().0).unwrap();
    }
    t.add(&global).unwrap();
    println!("out of those alone: {}", if t.file() == f { "the same" } else { "OTHERWISE" });
}
