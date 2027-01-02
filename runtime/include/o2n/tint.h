/*
 * P3R fork (7.32): the colours of a mod for the interface. The game draws nearly all of it through one vertex shader and gives it plain colours, whole bytes; a mod's folder may hold colours.txt, which says for the game's colours which ones the mod has:
 *
 *   colours 1
 *   rule<tab>1                    what is blue and in no line turns pink as well (cyan cream), light and depth stay
 *   RRGGBB<tab>RRGGBB             the game's colour, the mod's; <tab>menu behind it: only in the pause menu (red stands for other things elsewhere). The same twice: it stays
 *   material<tab>its name<tab>parameter<tab>0.95 0.35 0.52 1      or one number
 *
 * The last kind is for what is drawn through materials (water, backgrounds). On the PC a mod brings such a material with shaders, which nothing here can run; but most of them differ from the game's only in the numbers and
 * colours they are made with, and these can be given to the game's material, or instance of one, of the same name. They stand in for the value it was made with; what the game sets itself while it runs stays.
 *
 * The first mod that names a colour wins. The table goes to a shader of the port's own that stands in for the game's (shaders/tint_vsh.glsl); without such a file the game's own is loaded and nothing here does anything. The same table and rule hold for colours the game's code
 * sets on the interface's materials while it runs (matfeed.h): the words of the pause menu, the date's band.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define O2N_TINT_PLACES 256u
#define O2N_TINT_MOST 192u /* so that a place is found within eight steps */

typedef struct {
    uint64_t name; /* the parameter's (o2n_name_step), the list is sorted by it */
    uint32_t of;   /* whose: a place in g_o2n_feed_of */
    uint32_t vector;
    float v[4];
} O2nFeed;
extern const O2nFeed *g_o2n_feed;
extern const uint64_t *g_o2n_feed_of; /* the materials' names, sorted */
extern uint32_t g_o2n_feeds, g_o2n_feed_ofs;
extern volatile uint32_t g_o2n_fed; /* so many values were given since the start */

/* Names, large or small letters alike. */
#define O2N_NAME_SEED 0xCBF29CE484222325ull
static inline uint64_t o2n_name_step(uint64_t h, uint32_t c)
{
    return (h ^ (c - 'A' < 26u ? c | 32u : c)) * 0x100000001B3ull;
}

/* Boot, behind o2n_mods_start. dir: the game's folder on the card. */
void o2n_tint_start(const char *dir);
/* The shader that looks colours up, NULL without any; and what it looks them up in. */
const uint8_t *o2n_tint_shader(uint32_t *size);
const uint32_t *o2n_tint_table(uint32_t *size);
#define O2N_TINT_MENU (8u * O2N_TINT_PLACES + 4u) /* in it: 1 while the pause menu is open */
extern uint32_t g_o2n_tints; /* there are colours */
/* A colour of the interface as that shader sees it, for what the port draws or clears by itself. */
void o2n_tint(float rgb[3]);
