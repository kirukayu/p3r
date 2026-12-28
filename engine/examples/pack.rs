//! pack <prod.keys> <exefs folder> <port folder> <icon.jpg> <game folder or -> <out.nsp> [name] [version]: a title out of plain folders, for comparing with
//! other packers, and for trying out one part of a title on the console.
use engine::nsp::{About, Source, Title};
fn tree(p: &std::path::Path, at: &str, out: &mut Vec<(String, std::path::PathBuf)>) {
    let mut l: Vec<_> = std::fs::read_dir(p).unwrap().flatten().collect();
    l.sort_by_key(|e| e.file_name());
    for e in l {
        let n = format!("{at}{}", e.file_name().to_str().unwrap());
        if e.path().is_dir() { tree(&e.path(), &(n + "/"), out) } else { out.push((n, e.path())) }
    }
}
fn main() {
    let a: Vec<String> = std::env::args().skip(1).collect();
    let locks = engine::nsp::Locks::new("", Some(engine::keys::read(a[0].as_ref()).unwrap()));
    let read = |p: &str| { let mut v = Vec::new(); tree(p.as_ref(), "", &mut v); v };
    let small = |p: &str| read(p).into_iter().map(|(n, p)| (n, std::fs::read(p).unwrap())).collect::<Vec<_>>();
    let game = (a[4] != "-").then(|| read(&a[4]).into_iter().map(|(n, p)| (n, Source::Stream(p.metadata().unwrap().len(), Box::new(move || Ok(Box::new(std::fs::File::open(&p)?) as _))))).collect());
    let mut t = Title { id: 0x0100_E70C_E2BE_0000, version: 0, about: About { name: a.get(6).cloned().unwrap_or("Persona 3 Reload".into()), maker: "ATLUS".into(), version: a.get(7).cloned().unwrap_or("1.0.3".into()), icon: std::fs::read(&a[3]).unwrap() }, program: small(&a[1]), port: small(&a[2]), game };
    let all = engine::nsp::work(&t);
    let t0 = std::time::Instant::now();
    let r = engine::nsp::write(a[5].as_ref(), &locks, &mut t, &mut |_| true);
    match r { Ok(m) => println!("{} bytes in {:.2} s ({} to move): {:?}", m.size, t0.elapsed().as_secs_f64(), all, m.contents.iter().map(|c| (c.0, format!("{:02x}{:02x}", c.1[0], c.1[1]))).collect::<Vec<_>>()), Err(e) => println!("{e}") }
}
