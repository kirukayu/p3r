// Numbers of 113 bits where the compiler has none (Apple's): + - * / rounded to the nearest, a tie to the even one, so that exact_math.c works out the
// very same shaders there. The exponent has no bounds; nothing in exact_math.c comes back from beyond those of a __float128.
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

class quad
{
	typedef unsigned __int128 wide;
	// m * 2^e; m has 113 bits, or is 0
	bool neg;
	int e;
	wide m;

	quad(bool neg_, int e_, wide m_) : neg(neg_), e(e_), m(m_) {}

	static int bits(wide v)
	{
		const uint64_t h = (uint64_t)(v >> 64), l = (uint64_t)v;
		return h ? 128 - __builtin_clzll(h) : l ? 64 - __builtin_clzll(l) : 0;
	}

	// v * 2^e brought to n bits; `more`: something was lost below v
	static wide round(wide v, int &e, int n, bool more)
	{
		const int over = bits(v) - n;
		if (over <= 0) {
			e += over;
			return v << -over;
		}
		if (over > 127) {
			e += over;
			return 0;
		}
		const wide half = (wide)1 << (over - 1), rest = v & ((half << 1) - 1);
		v >>= over;
		e += over;
		if (rest > half || (rest == half && (more || (v & 1))))
			if (++v >> n) {
				v >>= 1;
				e++;
			}
		return v;
	}

	static quad made(bool neg, int e, wide v, bool more)
	{
		if (!v)
			return quad(neg, 0, 0);
		v = round(v, e, 113, more);
		return quad(neg, e, v);
	}

	// how the sizes compare
	static int order(const quad &a, const quad &b)
	{
		if (!a.m || !b.m)
			return a.m ? 1 : b.m ? -1 : 0;
		if (a.e != b.e)
			return a.e > b.e ? 1 : -1;
		return a.m == b.m ? 0 : a.m > b.m ? 1 : -1;
	}

	// to a number of `n` bits whose smallest step is 2^low
	double to(int n, int low) const
	{
		if (!m)
			return neg ? -0.0 : 0.0;
		int x = e;
		wide v = m;
		const int keep = 113 + e - low < n ? 113 + e - low : n; // fewer near nothing
		if (keep < 0)
			return neg ? -0.0 : 0.0;
		if (keep == 0) { // between nothing and the smallest one
			const bool up = v > (wide)1 << 112;
			return neg ? -ldexp(up, low) : ldexp(up, low);
		}
		v = round(v, x, keep, false);
		const double r = ldexp((double)(uint64_t)v, x);
		return neg ? -r : r;
	}

public:
	quad() : neg(false), e(0), m(0) {}

	quad(double d) : neg(signbit(d)), e(0), m(0)
	{
		if (d == 0)
			return;
		int x;
		const double f = frexp(fabs(d), &x);
		m = (wide)(uint64_t)ldexp(f, 53) << 60;
		e = x - 113;
	}

	quad(int v) : quad((int64_t)v) {}
	quad(int64_t v) : quad((__int128)v) {}
	quad(__int128 v) : neg(v < 0), e(0), m(0)
	{
		if (v)
			m = round(neg ? -(wide)v : (wide)v, e, 113, false);
	}

	// the 112 bits after the point, the 1 before it left out, as a __float128 has them
	static quad of(int power, uint64_t high, uint64_t low)
	{
		return quad(false, power - 112, (wide)1 << 112 | (wide)high << 64 | low);
	}

	// a number as it is written, of up to 34 digits; rounded once
	static quad read(const char *s)
	{
		__int128 v = 0, ten = 1;
		for (bool after = false; *s; s++) {
			if (*s == '.') {
				after = true;
				continue;
			}
			v = v * 10 + (*s - '0');
			if (after)
				ten *= 10;
		}
		return quad(v) / quad(ten);
	}

	quad operator-() const { return quad(!neg, e, m); }

	friend quad operator+(quad a, quad b)
	{
		if (order(a, b) < 0) {
			const quad c = a;
			a = b;
			b = c;
		}
		if (!b.m)
			return a.m ? a : quad(a.neg && b.neg, 0, 0);
		const int far = a.e - b.e;
		const wide x = a.m << 14;
		wide y = b.m << 14;
		bool more = false;
		if (far > 127) {
			y = 0;
			more = true;
		} else if (far > 0) {
			more = (y & (((wide)1 << far) - 1)) != 0;
			y >>= far;
		}
		if (a.neg == b.neg)
			return made(a.neg, a.e - 14, x + y, more);
		if (x == y && !more)
			return quad();
		// what is lost of b takes a little off: one less, and something over
		return made(a.neg, a.e - 14, x - y - more, more);
	}

	friend quad operator-(const quad &a, const quad &b) { return a + -b; }

	friend quad operator*(const quad &a, const quad &b)
	{
		if (!a.m || !b.m)
			return quad(a.neg != b.neg, 0, 0);
		const uint64_t ah = (uint64_t)(a.m >> 64), al = (uint64_t)a.m, bh = (uint64_t)(b.m >> 64), bl = (uint64_t)b.m;
		const wide ll = (wide)al * bl, lh = (wide)al * bh, hl = (wide)ah * bl, hh = (wide)ah * bh;
		const wide mid = (ll >> 64) + (uint64_t)lh + (uint64_t)hl;
		const wide high = hh + (lh >> 64) + (hl >> 64) + (mid >> 64), low = mid << 64 | (uint64_t)ll;
		// 225 or 226 bits: 97 or 98 of them in `high`
		return made(a.neg != b.neg, a.e + b.e + 98, high << 30 | low >> 98, (low << 30) != 0);
	}

	friend quad operator/(const quad &a, const quad &b)
	{
		const bool neg = a.neg != b.neg;
		if (!b.m) // nothing divides by 0 but a power that has left the range
			return quad(neg, 1 << 24, (wide)1 << 112);
		if (!a.m)
			return quad(neg, 0, 0);
		wide rest = a.m, r = 0;
		int e = a.e - b.e;
		for (int n = 0;; n++) {
			r <<= 1;
			if (rest >= b.m) {
				rest -= b.m;
				r |= 1;
			}
			if (n == 116)
				break;
			rest <<= 1;
			e--;
		}
		return made(neg, e, r, rest != 0);
	}

	quad &operator+=(const quad &b) { return *this = *this + b; }
	quad &operator-=(const quad &b) { return *this = *this - b; }
	quad &operator*=(const quad &b) { return *this = *this * b; }
	quad &operator/=(const quad &b) { return *this = *this / b; }

	friend bool operator<(const quad &a, const quad &b)
	{
		if (!a.m && !b.m)
			return false;
		if (a.neg != b.neg)
			return a.neg ? a.m || !b.neg : false;
		return a.neg ? order(a, b) > 0 : order(a, b) < 0;
	}
	friend bool operator>(const quad &a, const quad &b) { return b < a; }

	explicit operator double() const { return to(53, -1074); }
	explicit operator float() const { return (float)to(24, -149); }
	explicit operator int64_t() const
	{
		const int64_t v = e <= -128 || !m ? 0 : e < 0 ? (int64_t)(m >> -e) : 0;
		return neg ? -v : v;
	}
	explicit operator int() const { return (int)(int64_t)*this; }
};

#define Q(x) quad::read(#x)
