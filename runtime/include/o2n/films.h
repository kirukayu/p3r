/* P3R fork (7.32): the colours of films that mods bring. The console's game has its films as H.264 and takes every film for one that the console's decoder has unpacked: a plane of light, and
   one of colours that alternate. The film library still unpacks its own old kind by itself (MPEG, called Sofdec), and most mods bring that one: there each of the two colours has a plane of
   its own, the game took the first for both, and all of it turned violet. A picture of such a film is handed on with its colours in one plane, in the order the game goes by (films.c). */
#ifndef O2N_FILMS_H
#define O2N_FILMS_H

#include <stdint.h>

/* The library's function that hands a picture on, by its name; `own`: where the game's own is called from then on. */
#define O2N_FILMS_REFER "criManaPlayer_ReferFrame"
uint64_t o2n_films_target(void);
void o2n_films_ready(uint64_t own);

/* Two planes of `line` bytes a row, each so far apart, as one whose rows have one of this, one of that. */
void o2n_films_mix(const uint8_t *u, uint32_t us, const uint8_t *v, uint32_t vs, uint8_t *to, uint32_t line, uint32_t lines);

/* Now and then, from a thread of the port's own: the room goes when no such film has been shown for a while. */
void o2n_films_rest(void);

#endif
