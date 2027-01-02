//!
//! Extracts data compressed in the Kraken, Mermaid, Selkie, Leviathan, LZNA, or Bitknit formats.
//!
//! oozextract 0.5.8 by its authors (MIT), without its tests, its programs and its log: with them it would bring forty other libraries along.
#![allow(warnings, clippy::all)]
mod algorithm;
mod decoder;
mod now;
mod ooz;

pub use crate::ooz::error::OozError;
pub use crate::ooz::Extractor;

#[cfg(feature = "x86_sse")]
pub use crate::decoder::huffman::{reverse_naive, reverse_portable, reverse_x86};
