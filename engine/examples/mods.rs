//! mods <folder, .zip or .7z> <out folder> [names.txt] [+part of a name] [-part of a name]: what is dropped on the window's page of mods, laid down as it would lie on the card. +/-: parts to take or to leave out besides what goes along unasked.
use std::time::Instant;

fn main() {
    let a: Vec<String> = std::env::args().skip(1).collect();
    let t = Instant::now();
    let all = match engine::mods::look(std::path::Path::new(&a[0])) {
        Ok(m) => m,
        Err(e) => return println!("{e:?}"),
    };
    println!("looked over in {:.1} s", t.elapsed().as_secs_f32());
    let want: Vec<&engine::mods::Mod> = all
        .iter()
        .filter(|m| {
            let says = |c: char| a[2..].iter().any(|w| w.strip_prefix(c).is_some_and(|w| m.name.contains(w)));
            !says('-') && (m.on || says('+'))
        })
        .collect();
    for m in &all {
        let c = m.choice.as_ref().map(|c| format!("{} / {}{}", c.group, c.name, if c.within { " (within)" } else { "" })).unwrap_or_default();
        println!("{} {}: {} things, {} MB, clothes {:?}, {c}, a part is missing: {}", if want.contains(&m) { "+" } else { " " }, m.name, m.things, m.bytes >> 20, m.clothes, m.part);
    }
    let out = std::path::Path::new(&a[1]);
    let last = std::sync::atomic::AtomicU64::new(0);
    let made = engine::mods::make_all(&want, &out.join("room"), &|n, of| {
        let k = n * 10 / of;
        if last.fetch_max(k, std::sync::atomic::Ordering::Relaxed) < k {
            println!("{} % in {:.1} s", k * 10, t.elapsed().as_secs_f32());
        }
    });
    match made {
        Ok(all) => {
            for m in all {
                println!("{}{}", m.folder, if m.part { " (some of it stays behind)" } else { "" });
                for (n, b) in m.files {
                    let p = out.join(&m.folder).join(&n);
                    std::fs::create_dir_all(p.parent().unwrap()).unwrap();
                    println!("   {n} {}", b.size());
                    match b {
                        engine::mods::Body::Bytes(b) => std::fs::write(p, b).unwrap(),
                        engine::mods::Body::File(f, _) => std::fs::rename(f, p).unwrap(),
                    }
                }
            }
        }
        Err(e) => println!("{e:?}"),
    }
    let _ = std::fs::remove_dir_all(out.join("room"));
    println!("{:.1} s", t.elapsed().as_secs_f32());
}
