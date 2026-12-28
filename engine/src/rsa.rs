//! A signature over a title's header. The console's loader wants one made with the key that the title itself names; the key is this one,
//! open to everybody: it proves nothing, it only fills the place.

use sha2::{Digest, Sha256};

pub static N: &[u8; 256] = include_bytes!("../data/sign.n");
static D: &[u8; 256] = include_bytes!("../data/sign.d");

type Big = [u64; 32];

fn big(b: &[u8; 256]) -> Big {
    std::array::from_fn(|i| u64::from_be_bytes(b[256 - 8 * (i + 1)..256 - 8 * i].try_into().unwrap()))
}

fn bytes(v: &Big) -> [u8; 256] {
    let mut b = [0; 256];
    for (i, w) in v.iter().enumerate() {
        b[256 - 8 * (i + 1)..256 - 8 * i].copy_from_slice(&w.to_be_bytes());
    }
    b
}

fn less(a: &Big, b: &Big) -> bool {
    a.iter().rev().zip(b.iter().rev()).find(|(x, y)| x != y).is_some_and(|(x, y)| x < y)
}

fn minus(a: &mut Big, b: &Big) {
    let mut borrow = false;
    for (x, y) in a.iter_mut().zip(b) {
        let (v, p) = x.overflowing_sub(*y);
        let (v, q) = v.overflowing_sub(borrow as u64);
        (*x, borrow) = (v, p || q);
    }
}

/// a * b / 2^2048 modulo n (Montgomery).
fn mul(a: &Big, b: &Big, n: &Big, inv: u64) -> Big {
    let mut t = [0u64; 34];
    for &x in a {
        let mut c = 0u128;
        for j in 0..32 {
            c += t[j] as u128 + x as u128 * b[j] as u128;
            t[j] = c as u64;
            c >>= 64;
        }
        c += t[32] as u128;
        (t[32], t[33]) = (c as u64, (c >> 64) as u64);
        let m = t[0].wrapping_mul(inv);
        let mut c = (t[0] as u128 + m as u128 * n[0] as u128) >> 64;
        for j in 1..32 {
            c += t[j] as u128 + m as u128 * n[j] as u128;
            t[j - 1] = c as u64;
            c >>= 64;
        }
        c += t[32] as u128;
        t[31] = c as u64;
        t[32] = t[33] + (c >> 64) as u64;
    }
    let mut r: Big = t[..32].try_into().unwrap();
    if t[32] != 0 || !less(&r, n) {
        minus(&mut r, n);
    }
    r
}

fn power(m: &[u8; 256], e: &[u8]) -> [u8; 256] {
    let n = big(N);
    let mut inv = 1u64;
    for _ in 0..6 {
        inv = inv.wrapping_mul(2u64.wrapping_sub(n[0].wrapping_mul(inv)));
    }
    let inv = inv.wrapping_neg();
    // 2^4096 modulo n, by doubling
    let mut rr: Big = [0; 32];
    rr[0] = 1;
    for _ in 0..4096 {
        let high = rr[31] >> 63 == 1;
        for i in (0..32).rev() {
            rr[i] = rr[i] << 1 | if i > 0 { rr[i - 1] >> 63 } else { 0 };
        }
        if high || !less(&rr, &n) {
            minus(&mut rr, &n);
        }
    }
    let mut one: Big = [0; 32];
    one[0] = 1;
    let base = mul(&big(m), &rr, &n, inv);
    let mut r = mul(&one, &rr, &n, inv);
    for byte in e {
        for k in (0..8).rev() {
            r = mul(&r, &r, &n, inv);
            if byte >> k & 1 == 1 {
                r = mul(&r, &base, &n, inv);
            }
        }
    }
    bytes(&mul(&r, &one, &n, inv))
}

fn mask(seed: &[u8], n: usize) -> Vec<u8> {
    (0u32..).flat_map(|i| Sha256::new().chain_update(seed).chain_update(i.to_be_bytes()).finalize().to_vec()).take(n).collect()
}

/// RSA-2048, PSS with SHA-256. The salt is all zeros: the same header always gets the same signature.
pub fn sign(message: &[u8]) -> [u8; 256] {
    let h = Sha256::new().chain_update([0; 8]).chain_update(Sha256::digest(message)).chain_update([0; 32]).finalize();
    let mut db = vec![0u8; 223];
    db[190] = 1;
    for (a, b) in db.iter_mut().zip(mask(&h, 223)) {
        *a ^= b;
    }
    db[0] &= 0x7F;
    let mut em = [0u8; 256];
    em[..223].copy_from_slice(&db);
    em[223..255].copy_from_slice(&h);
    em[255] = 0xBC;
    power(&em, D)
}

#[cfg(test)]
mod tests {
    #[test]
    fn a_signature_opens_again() {
        let s = super::sign(b"abc");
        let em = super::power(&s, &[1, 0, 1]);
        assert_eq!(em[255], 0xBC);
        assert_eq!(super::sign(b"abc"), s);
        assert_ne!(super::sign(b"abd"), s);
    }
}
