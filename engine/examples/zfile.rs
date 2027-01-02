//! zfile <folder with the port's files> <out folder>: the port's files as the title has them: the large ones packed (src/zfile.rs). For whoever tries the runtime with them.
fn main() {
    let a: Vec<std::path::PathBuf> = std::env::args().skip(1).map(Into::into).collect();
    let port = std::fs::read_dir(&a[0]).unwrap().map(|e| e.unwrap()).filter(|e| e.file_type().unwrap().is_file()).map(|e| (e.file_name().to_string_lossy().into_owned(), std::fs::read(e.path()).unwrap())).collect::<Vec<_>>();
    let was: usize = port.iter().map(|p| p.1.len()).sum();
    std::fs::create_dir_all(&a[1]).unwrap();
    let t = std::time::Instant::now();
    let title = engine::zfile::into_title(port.clone(), engine::shaders::workers());
    println!("{} files, {was} -> {} bytes, {:.0} s", title.len(), title.iter().map(|p| p.1.len()).sum::<usize>(), t.elapsed().as_secs_f64());
    for (n, b) in &title {
        std::fs::write(a[1].join(n), b).unwrap();
    }
    let (mut back, mut port) = (engine::zfile::out_of_title(title), port);
    back.sort();
    port.sort();
    println!("{}", if back == port { "and back: the same" } else { "and back: OTHERWISE" });
}
