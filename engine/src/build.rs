//! All of it in order: the dump in, the title out.

use crate::small::{self, Choice, Voices};
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};

use sha2::{Digest, Sha256};

use crate::dump::Dump;
use crate::nsp::{About, Source, Title};
use crate::paks::Paks;
use crate::shaders::{Index, Tools};
use crate::{Fail, Kind, Res, a57, config, huge, icon, keys, meshes, nso, nsp, scripts, shaders, stubs, zfile};

/// The title's number on the console. The saves hang on it: it never changes.
pub const TITLE: u64 = 0x0100_DAF7_1019_4000;
/// What the finished file is longer than the game's own files: the port, checksums, lists.
const AIR: u64 = 900_000_000;
/// The add-ons as they are sold: a pack of seven, the one for ordering early, the pass, the books. With each choice of these the title comes out
/// as it is known, and nobody needs keys.
const SOLD: [&[u32]; 4] = [&[1, 2, 3, 4, 5, 6, 8], &[7], &[10, 11, 12, 13], &[100, 110]];
/// Free space a build needs, before a dump says it exactly.
pub const SPACE: u64 = 24_500_000_000;

pub const STEPS: usize = 6;

/// How far the work is: step, done, of how many (0: nothing to count).
#[derive(Clone, Copy, Debug)]
pub struct Progress {
    pub step: usize,
    pub done: u64,
    pub of: u64,
    /// The part of the step's work that is, 0 to 1: pieces are not alike.
    pub part: f64,
}

pub struct Order {
    pub dump: PathBuf,
    /// Only for what is the player's own: see `needs_keys`.
    pub keys: Option<PathBuf>,
    /// Where the file goes.
    pub out: PathBuf,
    /// The port's own files (settings, lists, recipes, the runtime) and the two tools.
    pub port: PathBuf,
    pub tools: PathBuf,
    /// The player's own icon, as the console wants it.
    pub icon: Option<Vec<u8>>,
    /// The whole game, or only the port for a console that has the game from before: 23 GB or half of one.
    pub whole: bool,
    /// What of the whole game may be smaller.
    pub small: Choice,
    /// Another number than the port's own: a title for trying things out, beside the real one, with saves and settings of its own.
    pub title: Option<u64>,
    /// The port's finished files are laid out here too, for whoever wants to look at them or compare.
    pub parts: Option<PathBuf>,
    /// For whoever releases the port: the locked headers of every choice of add-ons go into this file.
    pub seals: Option<PathBuf>,
}

/// The room a build takes on the disk.
pub fn room_for(d: &Dump, whole: bool, small: Choice) -> u64 {
    let game: u64 = if whole { d.files.iter().filter(|f| f.0.starts_with("romfs/")).map(|f| f.1.size).sum() } else { 0 };
    if whole { game.saturating_sub(small::less(small)) + small::aside(small) + AIR } else { AIR }
}

/// Whether the title comes out otherwise than it does everywhere, so that its headers have to be locked here, with the player's keys.
pub fn needs_keys(addons: &[(u32, String)], own_icon: bool) -> bool {
    let has = |n: &u32| addons.iter().any(|a| a.0 == *n);
    own_icon || SOLD.iter().any(|s| s.iter().any(has) != s.iter().all(has)) || !addons.iter().all(|a| SOLD.concat().contains(&a.0))
}

/// Whether the locked headers know the game's own content, the 23 GB: without them it takes keys, too.
pub fn knows_game(seals: &str) -> bool {
    seals.lines().any(|l| l.starts_with(&format!("{:016x} ", TITLE + nsp::DATA)))
}

pub struct Made {
    pub file: PathBuf,
    pub size: u64,
    /// Parts whose checksum is known beforehand, and those among them that came out otherwise.
    pub known: usize,
    pub other: Vec<String>,
}

/// The parts that take minutes. After a stop or a full disk they are still here, and the next try with the same dump begins behind them.
#[derive(Default)]
pub struct Kept {
    dump: PathBuf,
    parts: Vec<(String, Vec<u8>)>,
}

fn long(n: &str) -> bool {
    n == "shaders.pack" || lists(n) || n.starts_with("upscaler/")
}

/// The lists of the models: each file is made by itself.
fn lists(n: &str) -> bool {
    n == "shaders.slist" || n == "shaders.lod"
}

impl Kept {
    /// The long parts of an earlier build with the same dump and the same port, from where `Order::parts` laid them.
    pub fn from(dump: &Path, dir: &Path) -> Self {
        let mut parts = Vec::new();
        let _ = files_of(dir, "", &mut parts);
        parts.retain(|p: &(String, Vec<u8>)| long(&p.0));
        Self { dump: dump.into(), parts }
    }

    /// Long parts that came out as they should. One that did not (a tool that fell over, a damaged dump) would spoil every try after it.
    fn keep(&mut self, port: Vec<(String, Vec<u8>)>, reference: &str) {
        let known = sums(reference);
        let right = |p: &(String, Vec<u8>)| known.iter().any(|k| k.0 == p.0 && k.1 == sha(&p.1));
        // the shaders and the upscaler's modules are made in one go: all of them or none
        let (lists, shaders): (Vec<_>, Vec<_>) = port.into_iter().filter(|p| long(&p.0)).partition(|p| lists(&p.0));
        self.parts.extend(lists.into_iter().filter(right));
        if shaders.iter().all(right) {
            self.parts.extend(shaders);
        }
    }

    fn has(&self, n: &str) -> bool {
        self.parts.iter().any(|p| p.0 == n)
    }

    fn take(&mut self, n: &str) -> Option<Vec<u8>> {
        let i = self.parts.iter().position(|p| p.0 == n)?;
        Some(self.parts.swap_remove(i).1)
    }
}

fn sha(b: &[u8]) -> String {
    Sha256::digest(b).iter().map(|v| format!("{v:02x}")).collect()
}

/// `<checksum>  <name>` to a line.
pub fn sums(text: &str) -> Vec<(String, String)> {
    text.lines().filter_map(|l| l.split_once("  ")).map(|(s, n)| (n.trim().to_string(), s.trim().to_string())).collect()
}

/// Passes a file of the dump on and sums it up: at its end the sum has to be the known one.
struct Checked<R> {
    from: R,
    sum: Sha256,
    want: Option<String>,
    name: String,
}

impl<R: std::io::Read> std::io::Read for Checked<R> {
    fn read(&mut self, b: &mut [u8]) -> std::io::Result<usize> {
        let n = self.from.read(b)?;
        if n > 0 {
            self.sum.update(&b[..n]);
        } else if let Some(w) = self.want.take()
            && self.sum.finalize_reset().iter().map(|v| format!("{v:02x}")).collect::<String>() != w
        {
            return Err(std::io::Error::new(std::io::ErrorKind::InvalidData, self.name.clone()));
        }
        Ok(n)
    }
}

/// For whoever releases the port: the locked headers of the game's own content in each of its smaller forms, with the keys. They do not change with the port.
/// table: port/tight.tab, and the folder where the archives it tells of lie already, if they do. loose: the forms whose newer archives and sounds stay as they are, too. anew: only those with the films packed anew. Tells how large each is.
pub fn seal_smaller(d: &Dump, known: &[(String, String)], locks: &nsp::Locks, room: &Path, table: (crate::tight::Table, Option<PathBuf>, crate::sounds::Table), stubs: Arc<stubs::Table>, (loose, anew): (bool, bool), tell: &(dyn Fn(u64, u64) -> bool + Sync)) -> Res<Vec<u64>> {
    let main = nso::read(&d.whole("exefs/main")?)?;
    let lock = crate::paks::Lock::new(&crate::paks::key(&main)?);
    let sounds = || Ok::<_, Fail>(Some(Arc::new(small::Sounds { key: crate::sounds::key(&main)?, table: table.2.clone() })));
    let films = small::prepare(d, &lock, Choice { films: true, ..Choice::default() }, None, room, shaders::workers(), tell)?;
    let tight = |s: small::Small| -> Res<small::Small> {
        let t = crate::tight::Tight::new(&|n| d.whole(n), crate::paks::key(&main)?, table.0.clone(), stubs.clone(), shaders::workers())?;
        Ok(s.tighter(match &table.1 {
            Some(made) => t.made(made.clone()),
            None => t,
        }))
    };
    // each with its archives as they are, and packed anew
    let mut sizes = Vec::new();
    let mut seal = |s: small::Small| -> Res<()> {
        let all = game_files(d, known, Some(&s))?;
        sizes.push(all.iter().map(|f| f.1.size()).sum());
        nsp::seal(locks, TITLE, &all, &|_| tell(0, 0))
    };
    for voices in [Voices::Both, Voices::English, Voices::Japanese] {
        if loose && !anew && voices != Voices::Both {
            seal(small::prepare(d, &lock, Choice { voices, films: false, ..Choice::default() }, None, room, 1, tell)?)?;
        }
        if !anew {
            seal(tight(small::prepare(d, &lock, Choice { voices, films: false, ..Choice::default() }, sounds()?, room, 1, tell)?)?)?;
        }
        if loose {
            seal(small::with_voices(d, &lock, voices, &films, None)?)?;
        }
        seal(tight(small::with_voices(d, &lock, voices, &films, sounds()?)?)?)?;
    }
    Ok(sizes)
}

/// The game's own content: the files of version 1.0.3 and no others, whatever else a dump may hold, and what of them is to be smaller.
fn game_files<'a>(d: &'a Dump, known: &'a [(String, String)], small: Option<&'a small::Small>) -> Res<nsp::Tree<'a>> {
    let mut game: nsp::Tree = Vec::new();
    for (n, want) in known.iter().filter(|k| k.0.starts_with("romfs/")) {
        let size = d.files.get(n).ok_or_else(|| Fail::new(Kind::Missing(n.clone()), "not in the dump"))?.size;
        let read = move || -> Res<Box<dyn std::io::Read + Send>> {
            let old = Box::new(Checked { from: d.stream(n)?, sum: Sha256::new(), want: Some(want.clone()), name: n.clone() });
            Ok(match small.filter(|s| s.size(n).is_some()) {
                Some(s) => s.anew(n, old).unwrap(),
                None => old,
            })
        };
        game.push((n["romfs/".len()..].to_string(), Source::Stream(small.and_then(|s| s.size(n)).unwrap_or(size), Box::new(read))));
    }
    for (n, from) in small.map(|s| s.more(&|n| d.files.contains_key(n))).unwrap_or_default() {
        let want = known.iter().find(|k| k.0 == from).map(|k| k.1.clone());
        let size = small.and_then(|s| s.size(&n)).or_else(|| d.files.get(&from).map(|f| f.size)).ok_or_else(|| Fail::new(Kind::Missing(from.clone()), "not in the dump"))?;
        let name = n["romfs/".len()..].to_string();
        let read = move || -> Res<Box<dyn std::io::Read + Send>> {
            let old: Box<dyn std::io::Read + Send> = Box::new(Checked { from: d.stream(&from)?, sum: Sha256::new(), want: want.clone(), name: from.clone() });
            Ok(match small.filter(|s| s.size(&n).is_some()) {
                Some(s) => s.anew(&n, old).unwrap(),
                None => old,
            })
        };
        game.push((name, Source::Stream(size, Box::new(read))));
    }
    if let Some(m) = small.and_then(|s| s.mark()) {
        game.push((m.to_string(), Source::Bytes(Vec::new())));
    }
    game.sort_by(|a, b| a.0.cmp(&b.0));
    Ok(game)
}

/// The file's room on the disk, taken at once: a build that cannot end does not begin.
fn room(part: &Path, size: u64) -> Res<()> {
    use std::io::ErrorKind::*;
    let f = std::fs::File::create(part).map_err(|e| if matches!(e.kind(), PermissionDenied | ReadOnlyFilesystem) { Fail::new(Kind::ReadOnly, e.to_string()) } else { e.into() })?;
    let Err(e) = f.set_len(size).and_then(|_| take(&f, size)) else { return Ok(()) };
    let small = small_files(e.kind(), |n| f.set_len(n).is_ok());
    drop(f);
    let _ = std::fs::remove_file(part);
    Err(if small { Fail::new(Kind::SmallFiles, e.to_string()) } else { e.into() })
}

/// Windows takes the room of a file with its length. Linux only notes the length, and a full disk would show at the very end.
#[cfg(target_os = "linux")]
fn take(f: &std::fs::File, size: u64) -> std::io::Result<()> {
    unsafe extern "C" {
        fn fallocate64(file: i32, mode: i32, from: i64, size: i64) -> i32;
    }
    // SAFETY: numbers alone, and the file is open.
    if unsafe { fallocate64(std::os::fd::AsRawFd::as_raw_fd(f), 0, 0, size as i64) } == 0 {
        return Ok(());
    }
    // a file system that cannot do it says so: there it shows later
    Some(std::io::Error::last_os_error()).filter(|e| e.kind() == std::io::ErrorKind::StorageFull).map_or(Ok(()), Err)
}

#[cfg(not(target_os = "linux"))]
fn take(_: &std::fs::File, _: u64) -> std::io::Result<()> {
    Ok(())
}

/// Whether it is the size a file system refuses, not the space. Windows says "full" for both: on FAT32 a file of one byte less than 4 GB goes, one of
/// 4 GB does not, though the two take the same room.
fn small_files(why: std::io::ErrorKind, fits: impl Fn(u64) -> bool) -> bool {
    if why == std::io::ErrorKind::StorageFull { fits(u32::MAX as u64) && !fits(1 << 32) } else { fits(1 << 20) }
}

pub fn run(o: &Order, kept: &mut Kept, stop: &AtomicBool, tell: &(dyn Fn(Progress) + Sync)) -> Res<Made> {
    if kept.dump != o.dump {
        *kept = Kept { dump: o.dump.clone(), parts: Vec::new() };
    }
    let mut port = Vec::new();
    let made = steps(o, kept, &mut port, stop, tell);
    if made.is_err() {
        let _ = std::fs::remove_file(o.out.join(PART));
        kept.keep(port, &std::fs::read_to_string(o.port.join("reference.sha256")).unwrap_or_default());
    }
    made
}

const PART: &str = "Persona 3 Reload.nsp.part";

fn steps(o: &Order, kept: &mut Kept, port: &mut Vec<(String, Vec<u8>)>, stop: &AtomicBool, tell: &(dyn Fn(Progress) + Sync)) -> Res<Made> {
    let going = || !stop.load(Ordering::Relaxed);
    let halt = || if going() { Ok(()) } else { Err(Fail::new(Kind::Stopped, "between two steps")) };
    let text = |n: &str| std::fs::read_to_string(o.port.join(n)).map_err(|e| Fail::new(Kind::Incomplete(format!("port/{n}")), e.to_string()));
    let raw = |n: &str| std::fs::read(o.port.join(n)).map_err(|e| Fail::new(Kind::Incomplete(format!("port/{n}")), e.to_string()));
    let table = || crate::tight::Table::read(&raw("tight.tab")?).ok_or_else(|| Fail::new(Kind::Incomplete("port/tight.tab".into()), "not understood"));
    let sounds = || crate::sounds::Table::read(&raw(crate::sounds::TABLE)?).ok_or_else(|| Fail::new(Kind::Incomplete("port/sounds.tab".into()), "not understood"));
    let step = |step: usize| tell(Progress { step, done: 0, of: 0, part: 0.0 });
    let tools = Tools { translate: tool(&o.tools, "translate"), uam: tool(&o.tools, "uam") };
    for p in [&tools.translate, &tools.uam] {
        if !p.is_file() {
            return Err(Fail::new(Kind::Incomplete(format!("bin/{}", p.file_name().unwrap_or_default().to_string_lossy())), "not there"));
        }
    }

    // 1. the dump
    step(0);
    let d = Dump::open(&o.dump)?;
    let seals = if o.seals.is_some() { String::new() } else { text("seals.txt")? };
    let mut keys = o.keys.clone();
    if keys.is_none() && (needs_keys(&d.addons, o.icon.is_some() || o.title.is_some()) || o.whole && !knows_game(&seals)) {
        keys = Some(keys::find(Some(&o.dump)).ok_or_else(|| Fail::new(Kind::Keys("prod.keys".into()), "an icon, a number or a choice of add-ons of one's own takes keys"))?);
    }
    let mut locks = nsp::Locks::new(&seals, keys.as_deref().map(keys::read).transpose()?);
    if !locks.fit() {
        return Err(Fail::new(Kind::Keys("header_key, key_area_key_application_00".into()), "the keys in the file are others than the console's"));
    }
    let part = o.out.join(PART);
    let known_files = sums(&text("dump.sha256")?);
    room(&part, room_for(&d, o.whole, o.small))?;
    let main = nso::read(&d.whole("exefs/main")?)?;
    if main.build[..16] != crate::dump::BUILD {
        return Err(Fail::new(Kind::Damaged("exefs/main".into()), "another build of the program"));
    }
    let mut paks = Paks::open(&d, &main)?;
    let icon = match &o.icon {
        Some(own) => own.clone(),
        None => icon::icon(&paks)?.jpeg()?,
    };
    let (changes, index) = (text("scripts.patch")?, Index::read(&text("shaders.idx")?)?);
    let mut wanted = Default::default();
    scripts::want(&changes, &paks, &mut wanted);
    if !kept.has("shaders.pack") {
        index.want(&paks, &mut wanted);
    }
    let more = text("stubs.idx")?;
    let bare = o.whole && (!o.small.loose || o.seals.is_some());
    if bare || !kept.has(stubs::FILE) {
        stubs::want(&paks, &index, &more, &mut wanted);
    }
    if !kept.has("shaders.slist") {
        meshes::want(&paks, &mut wanted);
    }
    if !kept.has("shaders.lod") {
        huge::want(&paks, &mut wanted);
    }
    let (mut old, lines) = (d.random(config::ARCHIVE)?, config::wanted());
    let (first, all) = (old.walk(&lines), old.walk(&lines) + paks.walk(&wanted));
    let mut tell_walk = |done: u64| {
        tell(Progress { step: 0, done, of: all, part: done as f64 / all.max(1) as f64 });
        going()
    };
    old.gather(&lines, &mut tell_walk)?;
    paks.gather(&wanted, &mut |n| tell_walk(first + n))?;
    halt()?;

    // 2. the program
    step(1);
    let settings = text("game.ini")?;
    let walls: Vec<u32> = text("main.walls")?.lines().filter(|l| !l.starts_with('#')).filter_map(|l| u32::from_str_radix(l.trim(), 16).ok()).collect();
    for n in ["main", "sdk", "subsdk0", "rtld"] {
        let m = if n == "main" { None } else { Some(nso::read(&d.whole(&format!("exefs/{n}"))?)?) };
        let m = m.as_ref().unwrap_or(&main);
        let mut f = a57::fix(m)?;
        if n == "main" {
            f.patch(&a57::patches(&text("main.patch")?)?)?;
            f.slim(m, &walls)?;
            f.fits(&settings)?;
        }
        port.push((format!("exefs/{n}.a57fix.ini"), f.note(n).into_bytes()));
        port.push((format!("exefs/{n}"), f.file()));
        halt()?;
    }
    port.push(("exefs/main.npdm".into(), d.whole("exefs/main.npdm")?));
    port.extend(scripts::build(&changes, &d, &paks, &main)?);
    port.push(("romfs/xrd777/Content/Paks/pakchunk0-Sage_P.pak".into(), config::build(&text("config.txt")?, &old, &paks)?));
    halt()?;

    // 3. the shaders
    step(2);
    let shaders = match kept.take("shaders.pack") {
        Some(b) => {
            port.extend(kept.parts.extract_if(.., |p| p.0.starts_with("upscaler/")));
            b
        }
        None => {
            let mut own = Vec::new();
            let dir = o.port.join("recipes");
            let mut names: Vec<PathBuf> = std::fs::read_dir(&dir).map_err(|e| Fail::new(Kind::Incomplete("port/recipes".into()), e.to_string()))?.flatten().map(|e| e.path()).filter(|p| !hidden(p)).collect();
            names.sort();
            for f in names {
                own.extend(shaders::recipes(&std::fs::read_to_string(f)?)?);
            }
            let list = shaders::collect(&old, &paks, &index, |_| going())?;
            let of = (list.len() + own.len()) as u64;
            let made = shaders::build(&tools, &list, &own, shaders::workers(), &|n, part| {
                if n % 16 == 0 {
                    tell(Progress { step: 2, done: n as u64, of, part });
                }
                going()
            })?;
            port.extend(made.files);
            made.bytes
        }
    };
    port.push(("shaders.pack".into(), shaders));
    halt()?;

    // 4. the models
    step(3);
    let models = match kept.take("shaders.slist") {
        Some(b) => b,
        None => {
            let most = AtomicU64::new(0);
            meshes::build(&paks, &raw("crowd.lists")?, shaders::workers(), &|n, of| {
                if most.fetch_max(n as u64, Ordering::Relaxed) < n as u64 {
                    tell(Progress { step: 3, done: n as u64, of: of as u64, part: n as f64 / of as f64 });
                }
                going()
            })?
        }
    };
    port.push(("shaders.slist".into(), models));
    let huge = match kept.take("shaders.lod") {
        Some(b) => b,
        None => huge::build(&paks, &raw("lod.shaders")?, &text("lod.lists")?, shaders::workers(), &going)?,
    };
    port.push(("shaders.lod".into(), huge));
    // the same changes for a game that is packed anew
    let tocs: Vec<_> = (0..6).map(|k| format!("{}pakchunk{k}-Sage.utoc", crate::tight::DIR)).map(|n| crate::tight::Toc::read(d.whole(&n)?).ok_or_else(|| Fail::new(Kind::Damaged(n), "its list is not understood"))).collect::<Res<_>>()?;
    port.push((scripts::PLAIN.into(), scripts::plain(&changes, &|a, k| crate::tight::place(tocs.get(a)?, a, k))?));
    let mut stubs = Arc::new(stubs::Table::default());
    let kept_stubs = kept.take(stubs::FILE).filter(|_| !bare);
    let file = match kept_stubs {
        Some(b) => b,
        None => {
            stubs = Arc::new(stubs::gather(&old, &paks, &index, &more, shaders::workers(), &going)?);
            stubs.file()
        }
    };
    port.push((stubs::FILE.into(), file));
    drop(paks);
    halt()?;
    let small = (o.whole && !o.small.same())
        .then(|| {
            let lock = crate::paks::Lock::new(&crate::paks::key(&main)?);
            // the films are most of the work that is left
            let own = if o.small.loose { None } else { Some(Arc::new(small::Sounds { key: crate::sounds::key(&main)?, table: sounds()? })) };
            let small = small::prepare(&d, &lock, o.small, own, &o.out, shaders::workers(), &|done, of| {
                tell(Progress { step: 4, done, of, part: 0.8 * done as f64 / of.max(1) as f64 });
                going()
            })?;
            Ok::<_, Fail>(if !o.small.loose { small.tighter(crate::tight::Tight::new(&|n| d.whole(n), crate::paks::key(&main)?, table()?, stubs.clone(), shaders::workers())?) } else { small })
        })
        .transpose()?;

    // the port's own files as they are, and its settings with the add-on contents of this very dump
    let mut more = Vec::new();
    files_of(&o.port.join("files"), "", &mut more)?;
    port.extend(more);
    let id = o.title.unwrap_or(TITLE);
    let version = text("version.txt")?.trim().to_string();
    // the log of the console names the port by this
    let ini = settings.replace("name = Persona 3 Reload\n", &format!("name = Persona 3 Reload, port {version}\n")).replace("title_id = 0x0100daf710194000", &format!("title_id = {id:#018x}"));
    if o.title.is_some() && !ini.contains(&format!("{id:#018x}")) {
        return Err(Fail::new(Kind::Incomplete("port/game.ini".into()), "the title's number is not where it was"));
    }
    let lines = |has: &dyn Fn(u32) -> bool| d.addons.iter().filter(|a| has(a.0)).map(|(n, f)| format!("addon = {n} {f}\n")).collect::<String>();
    port.push(("game.ini".into(), (ini.clone() + &lines(&|_| true)).into_bytes()));
    if o.title.is_some() {
        // a try: the log tells all of it
        for (_, b) in port.iter_mut().filter(|p| p.0 == "settings.ini") {
            *b = String::from_utf8_lossy(b).replace("log_level = error", "log_level = info").into_bytes();
        }
    }
    port.sort_by(|a, b| a.0.cmp(&b.0));
    if let Some(dir) = &o.parts {
        for (n, b) in port.iter() {
            let p = dir.join(n);
            std::fs::create_dir_all(p.parent().unwrap_or(dir))?;
            std::fs::write(p, b)?;
        }
    }
    let reference = sums(&text("reference.sha256").unwrap_or_default());
    let mut other = Vec::new();
    for (n, want) in &reference {
        if port.iter().find(|p| p.0 == *n).is_none_or(|p| sha(&p.1) != *want) {
            other.push(n.clone());
        }
    }

    // 5. the title
    step(4);
    let about = About { name: if o.title.is_some() { "Persona 3 Reload (test)" } else { "Persona 3 Reload" }.into(), maker: "ATLUS".into(), version: format!("1.0.3-{version}"), icon };
    let program = vec![("main".to_string(), raw("runtime.nso")?), ("main.npdm".to_string(), raw("runtime.npdm")?)];
    let game = game_files(&d, &known_files, small.as_ref())?;
    let name = format!("{}{}", about.name, if o.whole { String::new() } else { format!(", port {version}") });
    let mut title = Title { id, version: 0, about, program, port: zfile::into_title(std::mem::take(port), shaders::workers()), game: o.whole.then_some(game) };
    let half = nsp::work(&title) / 2;
    let mut tell = |n| {
        let (step, done) = if n <= half { (4, n) } else { (5, n - half) };
        let part = done as f64 / half.max(1) as f64;
        tell(Progress { step, done, of: half, part: if step == 4 && o.small.films { 0.8 + 0.2 * part } else { part } });
        going()
    };
    let mut made = nsp::write(&part, &locks, &mut title, &mut tell);
    // a title nobody knows after all: with keys it can be made all the same
    if made.as_ref().is_err_and(|e| e.kind == Kind::Unlike) && let Some(k) = keys::find(Some(&o.dump)).and_then(|k| keys::read(&k).ok()) {
        locks.keys = Some(k);
        if locks.fit() {
            made = nsp::write(&part, &locks, &mut title, &mut tell);
        }
    }
    // it is the same with every icon and every choice of add-ons: one that had to be locked anew is not what was written
    if made.is_ok() && o.whole && o.small.same() && o.title.is_none() && knows_game(&seals) && locks.anew(TITLE + nsp::DATA) {
        made = Err(Fail::new(Kind::Unlike, "the game's own content"));
    }
    let made = match made {
        Ok(m) => m,
        Err(e) => {
            *port = zfile::out_of_title(title.port);
            // the reader names the file whose checksum was wrong
            return Err(match e.kind {
                Kind::Damaged(n) if n.is_empty() && e.more.starts_with("romfs/") => Fail::new(Kind::Damaged(e.more.clone()), "not the checksum of version 1.0.3"),
                Kind::Unlike => Fail::new(Kind::Unlike, format!("{}; parts that came out otherwise: {}", e.more, if other.is_empty() { "none".into() } else { other.join(", ") })),
                kind => Fail { kind, more: e.more },
            });
        }
    };
    if let Some(p) = &o.seals {
        for choice in 0..1u32 << SOLD.len() {
            let has = |n: u32| SOLD.iter().enumerate().any(|(i, s)| choice >> i & 1 == 1 && s.contains(&n));
            for (_, b) in title.port.iter_mut().filter(|p| p.0 == "game.ini") {
                *b = (ini.clone() + &lines(&has)).into_bytes();
            }
            nsp::port(&locks, &mut title)?;
        }
        // and the game's own content in each of its smaller forms
        if o.whole {
            seal_smaller(&d, &known_files, &locks, &o.out, (table()?, None, sounds()?), stubs.clone(), (true, false), &|_, _| going())?;
        }
        // pack.ps1 looks here whether the runtime beside it is the one they were made for
        let runtime = ["runtime.nso", "runtime.npdm"].map(|n| Ok(format!("# {n} {}\n", sha(&raw(n)?)))).into_iter().collect::<Res<String>>()?;
        std::fs::write(p, runtime + &locks.text(&std::fs::read_to_string(p).unwrap_or_default()))?;
    }
    let file = name_it(&part, &o.out, &name).inspect_err(|_| *port = zfile::out_of_title(std::mem::take(&mut title.port)))?;
    Ok(Made { file, size: made.size, known: reference.len(), other })
}

/// The finished file gets its name. An older one that something holds open (it is being copied to the console) stays, and this one is called (2);
/// whatever looks into a new file for a moment, as an antivirus does, is waited for.
fn name_it(part: &Path, dir: &Path, name: &str) -> Res<PathBuf> {
    let mut trouble = None;
    for turn in 0..20 {
        for k in 1..10 {
            let file = dir.join(if k == 1 { format!("{name}.nsp") } else { format!("{name} ({k}).nsp") });
            match std::fs::rename(part, &file) {
                Ok(()) => return Ok(file),
                Err(e) => trouble = trouble.or(Some(e)),
            }
        }
        if turn < 19 && part.exists() {
            std::thread::sleep(std::time::Duration::from_millis(500));
        }
    }
    Err(trouble.unwrap().into())
}

fn tool(dir: &Path, n: &str) -> PathBuf {
    dir.join(if cfg!(windows) { format!("{n}.exe") } else { n.into() })
}

/// macOS leaves files of its own (.DS_Store, ._name) in every folder somebody looks into.
fn hidden(p: &Path) -> bool {
    p.file_name().is_some_and(|n| n.to_string_lossy().starts_with('.'))
}

fn files_of(dir: &Path, at: &str, out: &mut Vec<(String, Vec<u8>)>) -> Res<()> {
    for e in std::fs::read_dir(dir)?.flatten() {
        let n = format!("{at}{}", e.file_name().to_string_lossy());
        if hidden(&e.path()) {
            continue;
        }
        if e.file_type()?.is_dir() {
            files_of(&e.path(), &format!("{n}/"), out)?;
        } else {
            out.push((n, std::fs::read(e.path())?));
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_right_parts_are_kept() {
        let part = |n: &str, b: &[u8]| (n.to_string(), b.to_vec());
        let reference = format!("# words\n{}  shaders.pack\n{}  upscaler/a\n{}  shaders.slist\n{}  exefs/main\n", sha(b"right"), sha(b"up"), sha(b"lists"), sha(b"program"));
        let kept = |pack: &[u8], up: &[u8], lists: &[u8]| {
            let mut k = Kept::default();
            k.keep(vec![part("shaders.pack", pack), part("shaders.slist", lists), part("upscaler/a", up), part("exefs/main", b"program")], &reference);
            k.parts.into_iter().map(|p| p.0).collect::<Vec<_>>()
        };
        assert_eq!(kept(b"right", b"up", b"lists"), ["shaders.slist", "shaders.pack", "upscaler/a"]);
        assert_eq!(kept(b"wrong", b"up", b"lists"), ["shaders.slist"]);
        assert_eq!(kept(b"right", b"wrong", b"lists"), ["shaders.slist"]);
        assert_eq!(kept(b"right", b"up", b"wrong"), ["shaders.pack", "upscaler/a"]);
    }

    #[test]
    fn a_drive_for_small_files() {
        use std::io::ErrorKind::{InvalidInput, StorageFull};
        let drive = |most: u64, free: u64| move |n: u64| n <= most && n.next_multiple_of(4096) <= free;
        assert!(small_files(StorageFull, drive(u32::MAX as u64, 100 << 30)));
        assert!(!small_files(StorageFull, drive(u32::MAX as u64, 3 << 30)) && !small_files(StorageFull, drive(u64::MAX, 3 << 30)));
        assert!(!small_files(StorageFull, drive(u64::MAX, 4 << 30)) && !small_files(StorageFull, drive(u64::MAX, 10 << 30)));
        assert!(small_files(InvalidInput, drive(u32::MAX as u64, 100 << 30)) && !small_files(InvalidInput, |_| false));
    }

    #[test]
    fn an_older_file_that_does_not_give_way() {
        let dir = std::env::temp_dir().join(format!("p3r-name-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let part = dir.join(PART);
        for (old, want) in [(None, "a.nsp"), (Some("a.nsp"), "a.nsp"), (Some("a.nsp/held"), "a (2).nsp")] {
            if let Some(o) = old {
                let _ = std::fs::remove_file(dir.join("a.nsp"));
                std::fs::create_dir_all(dir.join(o).parent().unwrap()).unwrap();
                std::fs::write(dir.join(o), b"old").unwrap();
            }
            std::fs::write(&part, b"new").unwrap();
            let file = name_it(&part, &dir, "a").unwrap();
            assert_eq!((file.file_name().unwrap().to_str().unwrap(), std::fs::read(&file).unwrap()), (want, b"new".to_vec()));
            assert!(!part.exists());
        }
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn who_needs_keys() {
        let have = |n: &[u32]| n.iter().map(|&n| (n, String::new())).collect::<Vec<_>>();
        for known in [&[][..], &[7], &[10, 11, 12, 13], &[7, 100, 110], &SOLD.concat()] {
            assert!(!needs_keys(&have(known), false), "{known:?}");
            assert!(needs_keys(&have(known), true), "an icon of one's own");
        }
        for odd in [&[1][..], &[10, 11, 12], &[9], &[7, 100]] {
            assert!(needs_keys(&have(odd), false), "{odd:?}");
        }
        assert!(knows_game("# runtime.nso 00\n0100daf710194000 aa bb\n0100daf710195001 aa bb\n") && !knows_game("0100daf710194000 aa bb\n"));
    }
}
