//! From the player's own dump of Persona 3 Reload for Switch 2 to a title for the first Switch. Nothing of the game is in here.

pub mod a57;
pub mod archive;
pub mod build;
pub mod config;
pub mod dump;
mod exact;
pub mod films;
pub mod huge;
pub mod icon;
pub mod keys;
pub mod meshes;
pub mod mods;
pub mod nso;
pub mod nsp;
pub mod paks;
mod rsa;
pub mod saves;
pub mod scripts;
pub mod shaders;
pub mod small;
pub mod sounds;
pub mod stubs;
pub mod tight;
pub mod z;
pub mod zfile;
pub mod zstd;

use std::fmt;

/// Why something did not go: what the player can be told, and what a report should say.
#[derive(Debug, Clone, PartialEq)]
pub enum Kind {
    /// Nothing of the game was found there.
    NotADump,
    /// A download that is not whole: its beginning or its end is still missing.
    Unfinished,
    /// A .zip, .rar or .7z: the dump is still inside.
    Archive,
    /// An NSP or XCI: those of the Switch 2 cannot be opened off the console.
    Locked,
    /// The game's add-ons without the game.
    OnlyAddons,
    /// Another game: its number.
    OtherGame(u64),
    /// The right game, another version: the number the console gives it.
    OtherVersion(u32),
    /// Files are missing: the first of them.
    Missing(String),
    /// A file is not what it should be: its name.
    Damaged(String),
    NoSpace,
    /// The drive's file system takes no files of this size (FAT32).
    SmallFiles,
    /// The folder for the file does not let itself be written to.
    ReadOnly,
    /// The player's key file lacks this key.
    Keys(String),
    /// What came out is not what comes out everywhere, and there are no keys to lock it with.
    Unlike,
    /// A part of this very program is not beside it: which.
    Incomplete(String),
    Stopped,
    System,
}

#[derive(Debug, Clone)]
pub struct Fail {
    pub kind: Kind,
    pub more: String,
}

pub type Res<T> = Result<T, Fail>;

impl Fail {
    pub fn new(kind: Kind, more: impl Into<String>) -> Self {
        Self { kind, more: more.into() }
    }

    pub fn damaged(more: &str) -> Self {
        Self::new(Kind::Damaged(String::new()), more)
    }
}

impl fmt::Display for Fail {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        write!(f, "{:?}: {}", self.kind, self.more)
    }
}

impl std::error::Error for Fail {}

impl From<std::io::Error> for Fail {
    fn from(e: std::io::Error) -> Self {
        // one of ours that went through a reader
        if let Some(f) = e.get_ref().and_then(|x| x.downcast_ref::<Fail>()) {
            return f.clone();
        }
        let kind = match e.kind() {
            std::io::ErrorKind::StorageFull => Kind::NoSpace,
            std::io::ErrorKind::InvalidData | std::io::ErrorKind::UnexpectedEof => Kind::Damaged(String::new()),
            _ => Kind::System,
        };
        Self::new(kind, e.to_string())
    }
}

pub(crate) fn u32_at(b: &[u8], at: usize) -> u32 {
    u32::from_le_bytes(b[at..at + 4].try_into().unwrap())
}

pub(crate) fn u64_at(b: &[u8], at: usize) -> u64 {
    u64::from_le_bytes(b[at..at + 8].try_into().unwrap())
}
