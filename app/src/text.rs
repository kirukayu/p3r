//! Every word the window says, in both languages.

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Lang {
    Ru,
    En,
}

pub struct Words {
    pub drop: &'static str,
    pub release: &'static str,
    pub pick_file: &'static str,
    pub pick_folder: &'static str,
    pub looking: &'static str,
    pub build: &'static str,
    pub keys: &'static str,
    pub keys_need: &'static str,
    pub out: &'static str,
    pub tight: &'static str,
    pub icon: &'static str,
    pub icon_usual: &'static str,
    pub what: &'static str,
    pub what_whole: &'static str,
    pub what_port: &'static str,
    pub voices: &'static str,
    pub voices_of: [&'static str; 3],
    pub films: &'static str,
    pub films_of: [&'static str; 2],
    pub stop: &'static str,
    pub done: &'static str,
    pub show: &'static str,
    pub how: &'static str,
    pub back: &'static str,
    pub how_steps: [&'static str; 3],
    pub unmatched: &'static str,
    pub other: &'static str,
    pub retry: &'static str,
    pub elsewhere: &'static str,
    pub report: &'static str,
    pub copied: &'static str,
    pub leaving: &'static str,
    pub leave: &'static str,
    pub stay: &'static str,
    pub saves: &'static str,
    pub no_saves: &'static str,
    pub no_saves_way: &'static str,
    pub other_port: &'static str,
    pub to_switch: &'static str,
    pub moving: &'static str,
    pub moved: &'static str,
    pub no_switch: &'static str,
    pub no_switch_way: &'static str,
    pub to_folder: &'static str,
    pub level: &'static str,
    pub mods: &'static str,
    pub drop_mod: &'static str,
    pub mod_kinds: &'static str,
    pub mod_part: &'static str,
    pub mods_there: &'static str,
    /// The list of all mods.
    pub listing: &'static str,
    pub nowhere: &'static str,
    pub own_mod: &'static str,
    pub tabs: [&'static str; 7],
    pub search: &'static str,
    pub nothing: &'static str,
    pub plug: &'static str,
    pub waits: &'static str,
    pub held: &'static str,
    pub failed: &'static str,
    pub there: &'static str,
    pub partly: &'static str,
    pub remove: &'static str,
    /// A mod's own page.
    pub about: &'static str,
    pub options: &'static str,
    pub pause: &'static str,
    pub go_on: &'static str,
    pub call_off: &'static str,
    pub stands: &'static str,
    pub apply: &'static str,
    pub newer: &'static str,
    pub update: &'static str,
    /// The mods on the Switch.
    pub off: &'static str,
    pub turn_on: &'static str,
    pub turn_off: &'static str,
    pub wins: &'static str,
    pub sure: &'static str,
    /// The language one press away.
    pub other_language: &'static str,
}

pub static RU: Words = Words {
    drop: "Перетащите дамп",
    release: "Отпускайте",
    pick_file: "Файл",
    pick_folder: "Папка",
    looking: "Читаю",
    build: "Собрать",
    keys: "Ключи",
    keys_need: "Выбрать prod.keys",
    out: "Куда",
    tight: "мало места",
    icon: "Иконка",
    icon_usual: "Обычная",
    what: "Что",
    what_whole: "Игра целиком",
    what_port: "Только порт",
    voices: "Озвучка",
    voices_of: ["Английская и японская", "Только английская", "Только японская"],
    films: "Ролики",
    films_of: ["Оригинал", "Сжатые"],
    stop: "Остановить",
    done: "Готово",
    show: "Показать файл",
    how: "Как поставить",
    back: "Назад",
    how_steps: [
        "Подключите Switch кабелем, в DBI откройте Run MTP responder.",
        "Перетащите файл в «5: SD Card install».",
        "Запустите игру. Нужны Atmosphère и sigpatches.",
    ],
    unmatched: "Не все части совпали с эталоном",
    other: "Другой дамп",
    retry: "Ещё раз",
    elsewhere: "Другая папка",
    report: "Скопировать отчёт",
    copied: "Скопировано",
    leaving: "Сборка ещё идёт",
    leave: "Закрыть",
    stay: "Продолжить",
    saves: "Сейвы",
    no_saves: "Сейвов не нашлось",
    no_saves_way: "Перетащите их в окно.",
    other_port: "Сейвы другого порта на самом Switch подхватятся сами",
    to_switch: "На Switch",
    moving: "Переношу",
    moved: "Запустите игру: они уже в списке",
    no_switch: "Switch не виден",
    no_switch_way: "Подключите его кабелем и откройте в DBI Run MTP responder. Или вставьте его карту в компьютер.",
    to_folder: "В папку",
    level: "ур.",
    mods: "Моды",
    drop_mod: "Перетащите мод",
    mod_kinds: "Папка, .7z или .zip",
    mod_part: "Часть мода работает только на ПК",
    mods_there: "Выключить можно в игре: + и −, страница Mods",
    listing: "Смотрю, какие есть",
    nowhere: "GameBanana не отвечает",
    own_mod: "Свой мод",
    tabs: ["Все", "Новые", "Персонажи", "Интерфейс", "Ролики", "Другое", "На Switch"],
    search: "Поиск",
    nothing: "Ничего нет",
    plug: "Подключите Switch кабелем и откройте в DBI Run MTP responder",
    waits: "в очереди",
    held: "ждёт Switch",
    failed: "не вышло",
    there: "на Switch",
    partly: "на Switch, не целиком",
    remove: "Убрать",
    about: "Описание",
    options: "Настройки",
    pause: "Пауза",
    go_on: "Дальше",
    call_off: "Отменить",
    stands: "на паузе",
    apply: "Применить",
    newer: "вышла новая версия",
    update: "Обновить",
    off: "выключен",
    turn_on: "Включить",
    turn_off: "Выключить",
    wins: "верхний главнее",
    sure: "нажмите ещё раз, и он удалится",
    other_language: "EN",
};

pub static EN: Words = Words {
    drop: "Drop your dump",
    release: "Let go",
    pick_file: "File",
    pick_folder: "Folder",
    looking: "Reading",
    build: "Build",
    keys: "Keys",
    keys_need: "Choose prod.keys",
    out: "Save to",
    tight: "not enough space",
    icon: "Icon",
    icon_usual: "Standard",
    what: "What",
    what_whole: "The whole game",
    what_port: "Only the port",
    voices: "Voices",
    voices_of: ["English and Japanese", "English only", "Japanese only"],
    films: "Videos",
    films_of: ["Original", "Compressed"],
    stop: "Stop",
    done: "Done",
    show: "Show the file",
    how: "How to install",
    back: "Back",
    how_steps: [
        "Connect the Switch with a cable, open Run MTP responder in DBI.",
        "Drop the file into “5: SD Card install”.",
        "Start the game. It needs Atmosphère and sigpatches.",
    ],
    unmatched: "Not every part matches the reference",
    other: "Another dump",
    retry: "Try again",
    elsewhere: "Another folder",
    report: "Copy the report",
    copied: "Copied",
    leaving: "Still building",
    leave: "Close",
    stay: "Keep building",
    saves: "Saves",
    no_saves: "No saves found",
    no_saves_way: "Drop them into the window.",
    other_port: "Those of another port on the Switch itself are taken over without this",
    to_switch: "To the Switch",
    moving: "Moving",
    moved: "Start the game: they are in the list",
    no_switch: "No Switch in sight",
    no_switch_way: "Connect it with a cable and open Run MTP responder in DBI. Or put its card into the computer.",
    to_folder: "To a folder",
    level: "lv.",
    mods: "Mods",
    drop_mod: "Drop a mod",
    mod_kinds: "A folder, a .7z or a .zip",
    mod_part: "Some of it runs only on a PC",
    mods_there: "To turn one off: + and − in the game, page Mods",
    listing: "Looking what there is",
    nowhere: "GameBanana does not answer",
    own_mod: "Your own",
    tabs: ["All", "New", "Characters", "Interface", "Films", "Other", "On the Switch"],
    search: "Search",
    nothing: "Nothing here",
    plug: "Connect the Switch with a cable and open Run MTP responder in DBI",
    waits: "in the queue",
    held: "waiting for the Switch",
    failed: "did not work",
    there: "on the Switch",
    partly: "on the Switch, not all of it",
    remove: "Remove",
    about: "About",
    options: "Options",
    pause: "Pause",
    go_on: "Resume",
    call_off: "Cancel",
    stands: "paused",
    apply: "Apply",
    newer: "a newer version is out",
    update: "Update",
    off: "off",
    turn_on: "Turn on",
    turn_off: "Turn off",
    wins: "the upper one wins",
    sure: "press once more to delete it",
    other_language: "RU",
};

pub fn words(l: Lang) -> &'static Words {
    match l {
        Lang::Ru => &RU,
        Lang::En => &EN,
    }
}

/// The first button when something went wrong: what can be done about it.
pub fn way_out(t: &'static Words, f: Option<&engine::Fail>) -> (crate::scene::Id, &'static str) {
    use engine::Kind::*;
    match f.map(|f| &f.kind) {
        Some(NoSpace | SmallFiles | ReadOnly) => (crate::scene::Id::Elsewhere, t.elsewhere),
        Some(Keys(_) | Unlike | Incomplete(_) | Stopped | System) => (crate::scene::Id::Retry, t.retry),
        _ => (crate::scene::Id::Again, t.other),
    }
}

pub fn gigabytes(l: Lang, bytes: u64) -> String {
    let v = format!("{:.1}", bytes as f64 / 1e9);
    match l {
        Lang::Ru => format!("{} ГБ", v.replace('.', ",")),
        Lang::En => format!("{v} GB"),
    }
}

pub fn left(l: Lang, secs: f64) -> String {
    let m = (secs / 60.0).round() as u64;
    let minutes = match (m % 10, m % 100) {
        (1, h) if h != 11 => "минута",
        (2..=4, h) if !(12..=14).contains(&h) => "минуты",
        _ => "минут",
    };
    match (l, m) {
        (Lang::Ru, 0) => "Меньше минуты".into(),
        (Lang::Ru, 1) => "Осталась минута".into(),
        (Lang::Ru, m) => format!("{} {m} {minutes}", if minutes == "минута" { "Осталась" } else { "Осталось" }),
        (Lang::En, 0) => "Less than a minute".into(),
        (Lang::En, 1) => "1 minute left".into(),
        (Lang::En, m) => format!("{m} minutes left"),
    }
}

/// How many saves are to go.
pub fn saves(l: Lang, n: usize) -> String {
    let word = match (n % 10, n % 100) {
        (1, h) if h != 11 => "сейв",
        (2..=4, h) if !(12..=14).contains(&h) => "сейва",
        _ => "сейвов",
    };
    match l {
        Lang::Ru => format!("{n} {word}"),
        Lang::En => format!("{n} save{}", if n == 1 { "" } else { "s" }),
    }
}

/// How many mods are to go.
pub fn mods(l: Lang, n: usize) -> String {
    let word = match (n % 10, n % 100) {
        (1, h) if h != 11 => "мод",
        (2..=4, h) if !(12..=14).contains(&h) => "мода",
        _ => "модов",
    };
    match l {
        Lang::Ru => format!("{n} {word}"),
        Lang::En => format!("{n} mod{}", if n == 1 { "" } else { "s" }),
    }
}

/// The day of a moment in seconds since 1970 (Howard Hinnant's days to a date).
pub fn date(secs: u64) -> String {
    let z = secs / 86400 + 719468;
    let e = z % 146097;
    let y = (e - e / 1460 + e / 36524 - e / 146096) / 365;
    let d = e - (365 * y + y / 4 - y / 100);
    let m = (5 * d + 2) / 153;
    let month = if m < 10 { m + 3 } else { m - 9 };
    format!("{:02}.{:02}.{}", d - (153 * m + 2) / 5 + 1, month, z / 146097 * 400 + y + (month <= 2) as u64)
}

pub fn megabytes(l: Lang, bytes: u64) -> String {
    let v = bytes as f64 / 1e6;
    let v = if v < 9.95 { format!("{:.1}", v.max(0.1)) } else { format!("{v:.0}") };
    match l {
        Lang::Ru => format!("{} МБ", v.replace('.', ",")),
        Lang::En => format!("{v} MB"),
    }
}

/// Why something is no mod for the console.
pub fn unfit(l: Lang, w: engine::mods::Wrong) -> (&'static str, &'static str) {
    use engine::mods::Wrong::*;
    match (w, l) {
        (Nothing, Lang::Ru) => ("Это не мод", "Нужна папка мода, .7z или .zip"),
        (Nothing, Lang::En) => ("This is not a mod", "It takes a mod's folder, a .7z or a .zip"),
        (OnlyPc, Lang::Ru) => ("Этот мод только для ПК", "Внутри программа для Windows"),
        (OnlyPc, Lang::En) => ("This mod is for the PC only", "It is a program for Windows"),
        (Archive, Lang::Ru) => ("Этот архив не открыть", "Распакуйте его и перетащите папку"),
        (Archive, Lang::En) => ("This archive cannot be opened", "Unpack it and drop the folder"),
        (OtherEngine, Lang::Ru) => ("Этот мод не подойдёт", "Он сделан для другой версии движка"),
        (OtherEngine, Lang::En) => ("This mod does not fit", "It was made for another version of the engine"),
        (Locked, Lang::Ru) => ("Мод зашифрован", "Открыть его нельзя"),
        (Locked, Lang::En) => ("This mod is locked", "There is no way to open it"),
        (Damaged, Lang::Ru) => ("Файл повреждён", "Скачайте мод ещё раз"),
        (Damaged, Lang::En) => ("The file is damaged", "Download the mod again"),
        (TooLarge, Lang::Ru) => ("Мод слишком большой", "Помещаются моды до 3 ГБ"),
        (TooLarge, Lang::En) => ("The mod is too large", "The most is 3 GB"),
        (Full, Lang::Ru) => ("На диске нет места", "Освободите несколько гигабайт"),
        (Full, Lang::En) => ("The disk is full", "Make room for a few gigabytes"),
    }
}

/// What of the fourteen the dump holds.
pub fn addons(l: Lang, n: u32) -> String {
    match (l, n) {
        (Lang::Ru, 0) => "Без DLC".into(),
        (Lang::Ru, 14) => "Все 14 DLC".into(),
        (Lang::Ru, n) => format!("{n} DLC из 14"),
        (Lang::En, 0) => "No DLC".into(),
        (Lang::En, 14) => "All 14 DLC".into(),
        (Lang::En, n) => format!("{n} of 14 DLC"),
    }
}

/// What went wrong, and what to do about it.
/// "The whole game, 23.5 GB".
pub fn large(l: Lang, what: &str, bytes: u64) -> String {
    let n = format!("{:.1}", bytes as f64 / 1e9);
    match l {
        Lang::Ru => format!("{what}, {} ГБ", n.replace('.', ",")),
        Lang::En => format!("{what}, {n} GB"),
    }
}

pub fn trouble(l: Lang, f: Option<&engine::Fail>, need: u64) -> (&'static str, String) {
    use engine::Kind::*;
    let Some(f) = f else { return Default::default() };
    let room = need.div_ceil(1_000_000_000);
    match (&f.kind, l) {
        (NotADump, Lang::Ru) => ("Это не дамп", "Нужен файл .nup или папка с exefs и romfs.".into()),
        (NotADump, Lang::En) => ("This is not a dump", "It takes a .nup file or a folder with exefs and romfs.".into()),
        (Unfinished, Lang::Ru) => ("Файл не докачан", "Дождитесь конца загрузки. В торренте помогает «Проверить принудительно».".into()),
        (Unfinished, Lang::En) => ("The file is not complete", "Let the download finish. In a torrent program, “Force recheck” helps.".into()),
        (Archive, Lang::Ru) => ("Это архив", "Распакуйте его: дамп внутри.".into()),
        (Archive, Lang::En) => ("This is an archive", "Unpack it: the dump is inside.".into()),
        (Locked, Lang::Ru) => ("Это NSP или XCI", "Нужен .nup или папка с exefs и romfs.".into()),
        (Locked, Lang::En) => ("This is an NSP or XCI", "It takes a .nup or a folder with exefs and romfs.".into()),
        (OnlyAddons, Lang::Ru) => ("Здесь только DLC", "Положите рядом .nup с самой игрой.".into()),
        (OnlyAddons, Lang::En) => ("Only DLC in here", "Put the .nup of the game itself beside it.".into()),
        (OtherGame(_), Lang::Ru) => ("Это другая игра", "Нужна Persona 3 Reload для Switch 2.".into()),
        (OtherGame(_), Lang::En) => ("This is another game", "It takes Persona 3 Reload for Switch 2.".into()),
        (OtherVersion(0), Lang::Ru) => ("Нужна версия 1.0.3", "Добавьте в дамп обновление 262144.".into()),
        (OtherVersion(0), Lang::En) => ("Version 1.0.3 is needed", "Add the update 262144 to the dump.".into()),
        (OtherVersion(v), Lang::Ru) => ("Нужна версия 1.0.3", format!("В дампе обновление {v}, нужно 262144.")),
        (OtherVersion(v), Lang::En) => ("Version 1.0.3 is needed", format!("The dump holds the update {v}, it takes 262144.")),
        (Missing(n), Lang::Ru) => ("В дампе не хватает файла", format!("Нет {n}. Снимите дамп ещё раз.")),
        (Missing(n), Lang::En) => ("A file is missing", format!("No {n} in the dump. Dump the game again.")),
        (Damaged(n), Lang::Ru) if n.is_empty() => ("Дамп повреждён", "Снимите его ещё раз.".into()),
        (Damaged(n), Lang::En) if n.is_empty() => ("The dump is damaged", "Dump the game again.".into()),
        (Damaged(n), Lang::Ru) => ("Дамп повреждён", format!("Не те байты в {n}. Снимите дамп ещё раз.")),
        (Damaged(n), Lang::En) => ("The dump is damaged", format!("Wrong bytes in {n}. Dump the game again.")),
        (NoSpace, Lang::Ru) => ("Не хватает места", format!("Нужно {room} ГБ.")),
        (NoSpace, Lang::En) => ("Not enough space", format!("It takes {room} GB.")),
        (SmallFiles, Lang::Ru) => ("Диск не принимает большие файлы", "На нём FAT32.".into()),
        (SmallFiles, Lang::En) => ("This drive takes no large files", "It is FAT32.".into()),
        (ReadOnly, Lang::Ru) => ("В эту папку нельзя писать", String::new()),
        (ReadOnly, Lang::En) => ("This folder cannot be written to", String::new()),
        (Keys(n), Lang::Ru) => ("В prod.keys не хватает ключа", format!("Нет {n}. Снимите ключи ещё раз, программой Lockpick_RCM.")),
        (Keys(n), Lang::En) => ("A key is missing in prod.keys", format!("No {n}. Dump the keys again, with Lockpick_RCM.")),
        (Unlike, Lang::Ru) => ("Файл вышел не таким, как должен", "Попробуйте ещё раз. Если повторится, пришлите отчёт.".into()),
        (Unlike, Lang::En) => ("The file is not what it should be", "Try again. If it repeats, send the report.".into()),
        (Incomplete(n), Lang::Ru) => ("Не хватает части программы", format!("Нет {n}. Распакуйте архив целиком. Если он распакован, файл мог убрать антивирус.")),
        (Incomplete(n), Lang::En) => ("A part of the program is missing", format!("No {n}. Unpack the whole archive. If it is unpacked, an antivirus may have taken the file.")),
        (Stopped, Lang::Ru) => ("Остановлено", String::new()),
        (Stopped, Lang::En) => ("Stopped", String::new()),
        (System, Lang::Ru) => ("Windows не дал закончить", f.more.clone()),
        (System, Lang::En) => ("Windows would not let it finish", f.more.clone()),
    }
}
