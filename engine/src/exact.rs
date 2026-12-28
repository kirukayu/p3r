//! Sine, exponential function, power and distance out of + - * / and the square root alone. Those of Windows differ in the last digit
//! from processor to processor, and the icon would with them: here it is the same everywhere.

use std::f64::consts::{LN_2, PI, SQRT_2};

fn near(x: f64) -> i64 {
    (x + if x < 0.0 { -0.5 } else { 0.5 }) as i64
}

fn exp64(x: f64) -> f64 {
    if x < -700.0 {
        return 0.0;
    }
    let k = near(x.min(700.0) / LN_2);
    let r = x.min(700.0) - k as f64 * LN_2;
    let sum = (1..=18).rev().fold(1.0, |s, n| 1.0 + s * r / n as f64);
    sum * f64::from_bits(((1023 + k) as u64) << 52)
}

/// Of a number above nothing.
fn ln64(x: f64) -> f64 {
    let b = x.to_bits();
    let (mut e, mut m) = ((b >> 52) as i64 - 1023, f64::from_bits(b & (1 << 52) - 1 | 1023 << 52));
    if m > SQRT_2 {
        (e, m) = (e + 1, m / 2.0);
    }
    let s = (m - 1.0) / (m + 1.0);
    let sum = (0..=14).rev().fold(0.0, |t, n| t * s * s + 1.0 / (2 * n + 1) as f64);
    e as f64 * LN_2 + 2.0 * s * sum
}

pub fn exp(x: f32) -> f32 {
    exp64(x as f64) as f32
}

/// Of a number that is not below nothing, to a power above it.
pub fn pow(x: f32, y: f32) -> f32 {
    if x <= 0.0 { 0.0 } else { exp64(y as f64 * ln64(x as f64)) as f32 }
}

pub fn sin(x: f32) -> f32 {
    let k = near(x as f64 / PI);
    let r = x as f64 - k as f64 * PI;
    let sum = (1..=12).rev().fold(1.0, |s, n| 1.0 - s * r * r / ((2 * n) * (2 * n + 1)) as f64);
    (if k % 2 == 0 { r * sum } else { -r * sum }) as f32
}

pub fn hypot(x: f32, y: f32) -> f32 {
    (x as f64 * x as f64 + y as f64 * y as f64).sqrt() as f32
}

#[cfg(test)]
mod tests {
    use super::*;

    /// As good as those of the system, to the last digit of theirs or one beside it.
    #[test]
    fn beside_the_system() {
        let close = |a: f32, b: f32| (a.to_bits() as i64 - b.to_bits() as i64).abs() <= 1;
        for i in 0..200_000 {
            let x = i as f32 * 1.7e-4;
            assert!(close(exp(-x), (-x).exp()) && close(exp(x), x.exp()), "exp {x}");
            assert!(close(pow(x, 0.9), x.powf(0.9)) && close(pow(x, 1.2), x.powf(1.2)), "pow {x}");
            assert!(close(hypot(x, 3.0 - x), x.hypot(3.0 - x)), "hypot {x}");
            // near its zeros the last digit is a small one
            assert!(close(sin(x), x.sin()) || (sin(x) - x.sin()).abs() < 1e-9, "sin {x}: {} {}", sin(x), x.sin());
        }
        assert_eq!((exp(0.0), pow(1.0, 0.9), pow(0.0, 1.2), sin(0.0), hypot(3.0, 4.0)), (1.0, 1.0, 0.0, 0.0, 5.0));
    }
}
