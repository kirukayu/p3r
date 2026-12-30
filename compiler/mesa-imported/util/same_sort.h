// std::sort for lists with equals in them. The standard leaves the order of those open, and what the compiler makes of a shader hangs on it: GCC's library,
// which the port was tested with, and Clang's give two. With Clang's this takes the same steps as GCC's.
#pragma once
#include <algorithm>
#include <utility>

#ifndef _LIBCPP_VERSION
#define same_sort std::sort
#else
template <class T, class Less>
void same_sort(T *first, T *last, Less less)
{
	T *const start = first, *const end = last;
	// quicksort down to pieces of 16, the longest left for the insertions; the pieces to the right are done first, but they do not touch each other
	struct Parts {
		static void run(T *first, T *last, int depth, Less &less)
		{
			while (last - first > 16) {
				if (depth-- == 0) {
					std::partial_sort(first, last, last, less); // a list made to be slow; no shader comes here
					return;
				}
				T *const a = first + 1, *const b = first + (last - first) / 2, *const c = last - 1;
				if (less(*a, *b))
					std::swap(*first, less(*b, *c) ? *b : less(*a, *c) ? *c : *a);
				else
					std::swap(*first, less(*a, *c) ? *a : less(*b, *c) ? *c : *b);
				T *l = first + 1, *r = last;
				for (;; ++l) {
					while (less(*l, *first))
						++l;
					--r;
					while (less(*first, *r))
						--r;
					if (!(l < r))
						break;
					std::swap(*l, *r);
				}
				run(l, last, depth, less);
				last = l;
			}
		}
	};
	int depth = 0;
	for (long n = end - start; n > 1; n >>= 1)
		depth += 2;
	Parts::run(start, end, depth, less);
	for (T *i = start; i != end; ++i) {
		T x = std::move(*i), *to = i;
		for (; to != start && less(x, to[-1]); --to)
			*to = std::move(to[-1]);
		*to = std::move(x);
	}
}

template <class T>
void same_sort(T *first, T *last)
{
	same_sort(first, last, [](const T &a, const T &b) { return a < b; });
}
#endif
