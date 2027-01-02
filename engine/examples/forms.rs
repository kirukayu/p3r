//! forms <dump> <prod.keys> <folder with room for the films> <port/seals.txt> [<folder with the newer archives packed anew (tight_table)>]: the locked headers of the game's own content in each of its smaller forms, added to those that are there. For whoever releases the port: the title is then built without
//! keys in every form. They hang on the game alone, not on the port. With LOOSE set the forms whose newer archives and sounds stay as they are, too; with ANEW only those with the films packed anew.
use std::path::Path;

fn main() {
    let a: Vec<String> = std::env::args().collect();
    let d = engine::dump::Dump::open(a[1].as_ref()).unwrap();
    let keys = engine::keys::read(Path::new(&a[2])).unwrap();
    let old = std::fs::read_to_string(&a[4]).unwrap();
    let known = engine::build::sums(&std::fs::read_to_string(Path::new(&a[4]).with_file_name("dump.sha256")).unwrap());
    let locks = engine::nsp::Locks::new("", Some(keys));
    let (t, said) = (std::time::Instant::now(), std::sync::atomic::AtomicU64::new(0));
    let port = |n: &str| std::fs::read(Path::new(&a[4]).with_file_name(n)).unwrap();
    let text = |n: &str| String::from_utf8(port(n)).unwrap();
    let table = engine::tight::Table::read(&port("tight.tab")).unwrap();
    let paks = engine::paks::Paks::open(&d, &engine::nso::read(&d.whole("exefs/main").unwrap()).unwrap()).unwrap();
    let index = engine::shaders::Index::read(&text("shaders.idx")).unwrap();
    let stubs = std::sync::Arc::new(engine::stubs::gather(&d.random(engine::config::ARCHIVE).unwrap(), &paks, &index, &text("stubs.idx"), 6, &|| true).unwrap());
    drop(paks);
    let sizes = engine::build::seal_smaller(&d, &known, &locks, a[3].as_ref(), (table, a.get(5).map(Into::into), engine::sounds::Table::read(&port("sounds.tab")).unwrap()), stubs, (std::env::var_os("LOOSE").is_some(), std::env::var_os("ANEW").is_some()), &|done, of| {
        let p = done * 10 / of.max(1);
        if of > 0 && said.swap(p, std::sync::atomic::Ordering::Relaxed) != p {
            println!("films {} %, {:.0} s", p * 10, t.elapsed().as_secs_f64());
        }
        true
    })
    .unwrap();
    std::fs::write(&a[4], locks.text(&old)).unwrap();
    println!("{} lines now, {:.0} s, bytes of each form: {sizes:?}", locks.text(&old).lines().count(), t.elapsed().as_secs_f64());
}
