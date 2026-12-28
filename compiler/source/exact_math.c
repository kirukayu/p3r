/* What the compiler works out beforehand (sin(2.0), pow(x, 2.2) of a known x) it asks the C library. The one of Windows gives another last digit from
 * processor to processor and from version to version: two computers, two shaders. These take its place: worked out in 113 bits with + - * / alone, then
 * rounded, so the result is the true one to the last digit, and the same everywhere. */
#include <math.h>
#include <stdint.h>
#include <string.h>

typedef __float128 quad;

#define LN2 0.693147180559945309417232121458176568075500134360255254120680Q
#define PI  3.14159265358979323846264338327950288419716939937510582097494Q

static double from_bits(uint64_t b)
{
	double d;
	memcpy(&d, &b, 8);
	return d;
}

static uint64_t bits_of(double d)
{
	uint64_t b;
	memcpy(&b, &d, 8);
	return b;
}

/* 2^k for k from -2000 to 2000 */
static quad two_to(int k)
{
	quad r = 1;
	for (; k > 1000; k -= 1000)
		r *= from_bits((uint64_t)(1023 + 1000) << 52);
	for (; k < -1000; k += 1000)
		r *= from_bits((uint64_t)(1023 - 1000) << 52);
	return r * from_bits((uint64_t)(1023 + k) << 52);
}

static int nearest(quad x)
{
	return (int)(x < 0 ? x - 0.5Q : x + 0.5Q);
}

/* e^x for |x| < 1200 */
static quad exp_of(quad x)
{
	int k = nearest(x / LN2), n;
	quad r = x - k * LN2, s = 1;
	for (n = 30; n > 0; n--)
		s = 1 + s * r / n;
	return s * two_to(k);
}

/* x = 2^e (1 + ...): the natural logarithm of the second factor, for finite x above 0 */
static quad log_of(double x, int *e)
{
	uint64_t b;
	int n;
	quad m, s, t = 0;
	*e = 0;
	if (x < 0x1p-1000) {
		x *= 0x1p200;
		*e = -200;
	}
	b = bits_of(x);
	*e += (int)(b >> 52) - 1023;
	m = from_bits((b & 0xFFFFFFFFFFFFFull) | (uint64_t)1023 << 52);
	if (m > 1.4142135623730950488Q) {
		m /= 2;
		*e += 1;
	}
	s = (m - 1) / (m + 1);
	for (n = 26; n >= 0; n--)
		t = t * s * s + 1.0Q / (2 * n + 1);
	return 2 * s * t;
}

static double log2_of(double x)
{
	int e;
	quad l;
	if (x != x || x == INFINITY)
		return x;
	if (x < 0)
		return NAN;
	if (x == 0)
		return -INFINITY;
	l = log_of(x, &e);
	return (double)(e + l / LN2);
}

/* one for the angle, one for the angle and a quarter turn */
static float sine(float x, int quarter)
{
	quad r, s = 1;
	int64_t k;
	int n;
	if (x != x || fabsf(x) == INFINITY)
		return NAN;
	if (x == 0)
		return quarter ? 1 : x;
	r = x;
	/* whole turns off, as many bits at a time as the constant is good for; no shader asks for the sine of more */
	if (fabsf(x) > 0x1p60f)
		return quarter ? (float)cos(x) : (float)sin(x);
	k = (int64_t)(r / (PI / 2) + (r < 0 ? -0.5Q : 0.5Q));
	r -= k * (PI / 2);
	k = (k + quarter) & 3;
	if (k & 1) {
		for (n = 15; n > 0; n--)
			s = 1 - s * r * r / ((2 * n) * (2 * n - 1));
	} else {
		for (n = 15; n > 0; n--)
			s = 1 - s * r * r / ((2 * n) * (2 * n + 1));
		s *= r;
	}
	return (float)(k & 2 ? -s : s);
}

/* the power of two numbers for which it is a finite one; the exact product where a small whole power is asked for */
static quad power(double x, double y)
{
	int e, odd = 0;
	quad p, l;
	if (fabs(y) <= 64 && y == (int)y) {
		int n = abs((int)y);
		for (p = 1; n > 0; n--)
			p *= x;
		return y < 0 ? 1 / p : p;
	}
	if (x < 0) {
		odd = fabs(y) < 0x1p53 && ((int64_t)y & 1);
		x = -x;
	}
	l = log_of(x, &e);
	p = y * (l + e * LN2);
	if (p > 1100)
		p = 1100;
	if (p < -1100)
		p = -1100;
	p = exp_of(p);
	return odd ? -p : p;
}

/* the cases in which there is nothing to work out, as C99 has them */
static int plain(double x, double y, double *r)
{
	int whole = fabs(y) >= 0x1p53 || y == (double)(int64_t)y, odd = whole && fabs(y) < 0x1p53 && ((int64_t)y & 1);
	if (y == 0 || x == 1)
		return *r = 1, 1;
	if (x != x || y != y)
		return *r = NAN, 1;
	if (fabs(y) == INFINITY)
		return *r = fabs(x) == 1 ? 1 : (fabs(x) > 1) == (y > 0) ? INFINITY : 0, 1;
	if (x == 0 || fabs(x) == INFINITY) {
		*r = (x == 0) == (y > 0) ? 0 : INFINITY;
		if (odd && signbit(x))
			*r = -*r;
		return 1;
	}
	if (x < 0 && !whole)
		return *r = NAN, 1;
	return 0;
}

double pow(double x, double y)
{
	double r;
	return plain(x, y, &r) ? r : (double)power(x, y);
}

float powf(float x, float y)
{
	double r;
	return plain(x, y, &r) ? (float)r : (float)power(x, y);
}

float exp2f(float x)
{
	if (x != x)
		return x;
	if (x >= 128)
		return INFINITY;
	if (x < -150)
		return 0;
	if (x == (int)x)
		return (float)two_to((int)x);
	return (float)exp_of((quad)x * LN2);
}

float expf(float x)
{
	if (x != x)
		return x;
	return x > 100 ? INFINITY : x < -120 ? 0 : (float)exp_of(x);
}

double log2(double x)
{
	return log2_of(x);
}

float log2f(float x)
{
	int e;
	if (!(x > 0) || x == INFINITY)
		return (float)log2_of(x);
	return (float)(log_of(x, &e) / LN2 + e);
}

float logf(float x)
{
	int e;
	quad l;
	if (!(x > 0) || x == INFINITY)
		return (float)log2_of(x);
	l = log_of(x, &e);
	return (float)(l + e * LN2);
}

float sinf(float x)
{
	return sine(x, 0);
}

float cosf(float x)
{
	return sine(x, 1);
}
