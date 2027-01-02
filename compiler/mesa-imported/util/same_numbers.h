// What C leaves open and x86-64 processors, which the port was made on, do in one way and ARM ones in another: a number too large for an int, or below
// nothing for an unsigned one, and the sign of a NaN that comes out of numbers. A shader with such a constant in it has to come out the same on both.
#pragma once
#include <stdint.h>

static inline int same_int(double x)
{
#if defined(__x86_64__)
	return (int)x;
#else
	return x > -2147483649.0 && x < 2147483648.0 ? (int)x : INT32_MIN;
#endif
}

static inline unsigned same_uint(double x)
{
#if defined(__x86_64__)
	return (unsigned)x;
#else
	return x >= -9223372036854775808.0 && x < 9223372036854775808.0 ? (unsigned)(int64_t)x : 0;
#endif
}

// r = a op b op c
template <class F>
static inline F same_nan(F r, F a, F b = 0, F c = 0)
{
#if !defined(__x86_64__)
	if (r != r && a == a && b == b && c == c)
		return -__builtin_fabs(r);
#endif
	(void)a, (void)b, (void)c;
	return r;
}
