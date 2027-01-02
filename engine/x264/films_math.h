/* The few functions with fractions that x264 asks the system for, by sums and products alone: a system's own may differ from one processor to the next in the last bit, and a film would
   then come out otherwise than on another computer. Included before everything else in x264 (engine/build.rs). */
#ifndef FILMS_MATH_H
#define FILMS_MATH_H
#include <math.h>
#include <stdint.h>
#include <string.h>

/* log2: the number's own power of two, and a row for the rest, which lies between 0.7 and 1.42 */
static inline double films_log2(double x)
{
    uint64_t b;
    double m, t, s, r = 0;
    int e, k;
    if (!(x > 0)) return -1e300;
    memcpy(&b, &x, 8);
    e = (int)(b >> 52) - 1023;
    b = (b & 0xFFFFFFFFFFFFFull) | 0x3FF0000000000000ull;
    memcpy(&m, &b, 8);
    if (m > 1.4142135623730951) { m *= 0.5; e++; }
    t = (m - 1) / (m + 1);
    s = t * t;
    for (k = 21; k > 0; k -= 2) r = r * s + 1.0 / k;
    return e + 2.8853900817779268 * t * r; /* 2 / ln 2 */
}

static inline double films_exp2(double x)
{
    uint64_t b;
    double f, r = 1, p;
    int n, k;
    if (x < -1000) return 0;
    if (x > 1000) x = 1000;
    n = (int)(x + (x < 0 ? -0.5 : 0.5));
    f = (x - n) * 0.69314718055994531;
    for (k = 14; k > 0; k--) r = 1 + r * f / k;
    b = (uint64_t)(n + 1023) << 52;
    memcpy(&p, &b, 8);
    return r * p;
}

static inline double films_pow(double x, double y) { return y == 0 || x == 1 ? 1 : x <= 0 ? 0 : y == 1 ? x : films_exp2(y * films_log2(x)); }
static inline double films_exp(double x) { return films_exp2(x * 1.4426950408889634); }

#undef pow
#undef powf
#undef exp
#undef log2
#undef log2f
#define pow(x, y) films_pow(x, y)
#define powf(x, y) ((float)films_pow(x, y))
#define exp(x) films_exp(x)
#define log2(x) films_log2(x)
#define log2f(x) ((float)films_log2(x))
#endif
