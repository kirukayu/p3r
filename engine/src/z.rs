//! zlib, both ways (libdeflate by Eric Biggers, MIT): unpacks twice as fast as the usual ones and packs tighter, which the changed scripts need:
//! they have to fit where the game's own were.

use std::ffi::c_void;

unsafe extern "C" {
    fn libdeflate_alloc_compressor(level: i32) -> *mut c_void;
    fn libdeflate_zlib_compress(c: *mut c_void, from: *const u8, n: usize, to: *mut u8, room: usize) -> usize;
    fn libdeflate_zlib_compress_bound(c: *mut c_void, n: usize) -> usize;
    fn libdeflate_free_compressor(c: *mut c_void);
    fn libdeflate_alloc_decompressor() -> *mut c_void;
    fn libdeflate_zlib_decompress(d: *mut c_void, from: *const u8, n: usize, to: *mut u8, room: usize, made: *mut usize) -> i32;
    fn libdeflate_deflate_decompress(d: *mut c_void, from: *const u8, n: usize, to: *mut u8, room: usize, made: *mut usize) -> i32;
    fn libdeflate_free_decompressor(d: *mut c_void);
}

struct Unpacker(*mut c_void);

impl Drop for Unpacker {
    fn drop(&mut self) {
        // SAFETY: made by the library, given back once.
        unsafe { libdeflate_free_decompressor(self.0) }
    }
}

/// None: not zlib, or longer than `most`.
pub fn unpack(d: &[u8], most: usize) -> Option<Vec<u8>> {
    undo(libdeflate_zlib_decompress, d, most)
}

/// The same without zlib's head and sum: what lies in a .zip.
pub fn inflate(d: &[u8], most: usize) -> Option<Vec<u8>> {
    undo(libdeflate_deflate_decompress, d, most)
}

type Undo = unsafe extern "C" fn(*mut c_void, *const u8, usize, *mut u8, usize, *mut usize) -> i32;

fn undo(way: Undo, d: &[u8], most: usize) -> Option<Vec<u8>> {
    thread_local!(static ONE: Unpacker = Unpacker(unsafe { libdeflate_alloc_decompressor() }));
    let (mut out, mut n) = (vec![0; most], 0);
    // SAFETY: both lengths are those of the slices; the library writes no farther and reads no farther.
    let ok = ONE.with(|z| !z.0.is_null() && unsafe { way(z.0, d.as_ptr(), d.len(), out.as_mut_ptr(), out.len(), &mut n) } == 0);
    out.truncate(n);
    ok.then_some(out)
}

/// As tight as it goes.
pub fn pack(d: &[u8]) -> Vec<u8> {
    Packer::new(12).pack(d)
}

/// Nearly as tight, many times as fast.
pub fn pack_fast(d: &[u8]) -> Vec<u8> {
    thread_local!(static ONE: Packer = Packer::new(6));
    ONE.with(|z| z.pack(d))
}

struct Packer(*mut c_void);

impl Drop for Packer {
    fn drop(&mut self) {
        // SAFETY: made by the library, given back once.
        unsafe { libdeflate_free_compressor(self.0) }
    }
}

impl Packer {
    fn new(level: i32) -> Self {
        let z = unsafe { libdeflate_alloc_compressor(level) };
        assert!(!z.is_null(), "no memory");
        Self(z)
    }

    fn pack(&self, d: &[u8]) -> Vec<u8> {
        // SAFETY: as above; the room asked for is the most the library ever needs.
        unsafe {
            let mut out = vec![0; libdeflate_zlib_compress_bound(self.0, d.len())];
            let n = libdeflate_zlib_compress(self.0, d.as_ptr(), d.len(), out.as_mut_ptr(), out.len());
            assert!(n > 0, "the bound is an upper one");
            out.truncate(n);
            out
        }
    }
}

#[cfg(test)]
mod tests {
    #[test]
    fn there_and_back() {
        let d: Vec<u8> = (0..100_000u32).map(|i| (i.wrapping_mul(2_654_435_761) >> 27) as u8).collect();
        let z = super::pack(&d);
        assert_eq!(super::unpack(&z, d.len()).unwrap(), d);
        assert_eq!(super::unpack(&super::pack_fast(&d), d.len()).unwrap(), d);
        assert!(super::unpack(&z, d.len() - 1).is_none());
        assert!(super::unpack(&z[..z.len() / 2], d.len()).is_none());
        assert!(super::unpack(b"not zlib at all", 100).is_none());
        // what stands behind the stream is not read
        let mut more = z.clone();
        more.extend([7; 40]);
        assert_eq!(super::unpack(&more, d.len()).unwrap(), d);
    }
    /// What is packed lies in the title, whose checksum is known.
    #[test]
    fn the_same_on_every_computer() {
        use sha2::{Digest, Sha256};
        let mut x = 1u32;
        let d: Vec<u8> = (0..300_000)
            .map(|i| {
                x = x.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
                if i % 97 < 60 { (i / 13 % 251) as u8 } else { (x >> 27) as u8 }
            })
            .collect();
        let z = super::pack(&d);
        assert_eq!((z.len(), format!("{:x?}", &Sha256::digest(&z)[..8])), (88680, "[32, fb, 54, 68, e0, 93, 54, c7]".into()));
    }
}
