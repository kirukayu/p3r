//! sound_table <dump> <out/sounds.tab> [threads] [check]: how long each piece of the game's sounds gets when it is packed anew (engine/src/sounds.rs). With `check` the table is there already, and every
//! piece is packed by it, unpacked again and held against the dump.
use std::io::{self, Read};
use std::sync::Arc;

use engine::archive::{Archive, FOOT, Place};
use engine::sounds::{self, OLD, Packer, Table, Work};

struct Count<'a>(Box<dyn Read + Send + 'a>, u64);
impl Read for Count<'_> {
    fn read(&mut self, b: &mut [u8]) -> io::Result<usize> {
        let n = self.0.read(b)?;
        self.1 += n as u64;
        Ok(n)
    }
}

fn main() {
    let a: Vec<String> = std::env::args().collect();
    let d = engine::dump::Dump::open(a[1].as_ref()).unwrap();
    let main = engine::nso::read(&d.whole("exefs/main").unwrap()).unwrap();
    let (key, lock) = (sounds::key(&main).unwrap(), engine::paks::Lock::new(&engine::paks::key(&main).unwrap()));
    let threads = a.get(3).and_then(|t| t.parse().ok()).unwrap_or(engine::shaders::workers());
    let check = a.get(4).map(|_| Table::read(&std::fs::read(&a[2]).unwrap()).unwrap());
    let (t0, mut out) = (std::time::Instant::now(), Table::default());
    let (mut was, mut now, mut plain, mut stays, mut left) = (0u64, 0u64, 0u64, 0u64, 0u64);
    for n in ["romfs/xrd777/Content/Paks/pakchunk0-Sage.pak", "romfs/xrd777/Content/Paks/pakchunk1-Sage.pak"] {
        let f = d.random(n).unwrap();
        let foot = f.read_at(f.size - FOOT as u64, FOOT).unwrap();
        let (first, locked) = Archive::foot(&foot).unwrap();
        let get = |p: Place| {
            let mut b = f.read_at(p.at, p.size as usize).unwrap();
            if locked {
                lock.open(&mut b);
            }
            b
        };
        let list = get(first);
        let [hashes, long] = Archive::more(&list).unwrap();
        let archive = Archive::read(&foot, &list, &get(hashes), &get(long)).unwrap();
        let mut old = Count(d.stream(n).unwrap(), 0);
        let mut all: Vec<_> = archive.entries.iter().filter(|e| e.path.to_lowercase().ends_with(".awb")).collect();
        all.sort_by_key(|e| e.at);
        for (i, e) in all.iter().enumerate() {
            if !Work::fits(e) {
                println!("left as it is: {} ({} bytes, way {}, pieces of {})", e.path, e.full, e.way, e.step);
                left += e.size;
                continue;
            }
            let known = check.as_ref().map(|t| t.of(&e.path));
            if known == Some(None) {
                println!("left as it is: {} ({} bytes)", e.path, e.full);
                left += e.size;
                continue;
            }
            let known = known.flatten();
            let skip = e.at - old.1;
            io::copy(&mut (&mut old).take(skip), &mut io::sink()).unwrap();
            let (mut w, mut sizes, mut p) = (Work::new((*e).clone(), known, key, threads), Vec::new(), Packer::default());
            while let Some((bytes, said)) = w.next(&mut old).unwrap() {
                if check.is_some() {
                    // unpacked the way the console does; what the packer compared already is compared with the dump once more
                    let mut at = 0;
                    for s in &said {
                        let n = (s & !OLD) as usize;
                        let size = (e.full as usize - sizes.len() * sounds::PIECE).min(sounds::PIECE);
                        let got = if s & OLD != 0 { engine::z::unpack(&bytes[at..at + n], size) } else { p.unpack(&bytes[at..at + n], size) };
                        assert_eq!(got.map(|g| g.len()), Some(size));
                        at += n;
                        sizes.push(*s);
                    }
                } else {
                    sizes.extend(said);
                }
            }
            was += e.size;
            plain += e.full;
            stays += sizes.iter().filter(|s| *s & OLD != 0).count() as u64;
            let n: u64 = sizes.iter().map(|s| (s & !OLD) as u64).sum();
            // a file that hardly gets smaller stays as it is
            if check.is_none() && n + 16 * sizes.len() as u64 + 64 >= e.size {
                left += e.size;
                now += e.size;
                continue;
            }
            now += n;
            out.0.insert(sounds::name(&e.path), Arc::new(sizes));
            if i % 200 == 0 {
                println!("{n}: {i} of {} files, {:.2} GB -> {:.2} GB, {:.0} s", all.len(), was as f64 / 1e9, now as f64 / 1e9, t0.elapsed().as_secs_f64());
            }
        }
    }
    println!("{} files, {plain} bytes of sounds: {was} there, {now} now ({:.2} % less); {stays} pieces as they lay, {left} bytes of files left; {:.0} s", out.0.len(), 100.0 * (1.0 - now as f64 / was as f64), t0.elapsed().as_secs_f64());
    if check.is_none() {
        let b = out.write();
        assert!(Table::read(&b).unwrap().0 == out.0);
        std::fs::write(&a[2], &b).unwrap();
        println!("table: {} bytes", b.len());
    }
}
