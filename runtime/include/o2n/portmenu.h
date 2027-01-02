/*
 * P3R fork (12-18): the port's own menu (+ and - together), its drawing. Plain C without the console's libraries, so the same
 * code runs on the PC against the approved mock (notes/port_menu_mock/menu2.html; tools/portmenu_test.c).
 *
 * The game stands still while the menu is open: o2n_pm_back takes its last picture (RGBA8, 1280x720) once and makes the left
 * part's background from it, blurred and darkened towards the left as the mock's layers are; o2n_pm_draw lays the rows over
 * that for every picture of the menu.
 */
#ifndef O2N_PORTMENU_H
#define O2N_PORTMENU_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define O2N_PM_W 1280u
#define O2N_PM_H 720u
#define O2N_PM_RW 640u     /* the menu changes the left O2N_PM_RW columns only */
#define O2N_PM_ROWS_MAX 12u

typedef struct {
    const char *label; /* UTF-8, the font's characters (portmenu_font.h) */
    const char *value;
    float slider;      /* 0 to 1: the chosen row's pill is the value's slider; below 0: a choice between < and > */
    bool gap;          /* a gap above the row (a new group) */
    bool less, more;   /* a choice with a value before (after) this one: its arrow is shown */
    bool pending;      /* (sf114) chosen, not in effect yet (the next area): the value is drawn dimmer */
} O2nPmRow;

/* (sf130) The pages above the rows: their names, how many, the one shown. L and R move between them. */
typedef struct {
    const char *const *name;
    uint32_t n;
    uint32_t cur;
    uint32_t rows_max, gaps_max; /* the tallest page's rows and gaps: the line and the rows stand where they do on it */
    bool sub;                    /* (7.32) name[0] alone, opened from a row: a way back before it, no L and R */
} O2nPmTabs;

/* Bytes of work memory o2n_pm_back needs (float-aligned); only during the call. */
size_t o2n_pm_work_size(void);
/* The background of the left part, O2N_PM_RW x O2N_PM_H RGBA8 without padding, from the picture (stride in bytes). */
void o2n_pm_back(const uint8_t *pic, uint32_t stride, uint8_t *back, void *work);
/* One picture of the menu into out (as back). tabs: the pages' line above the rows (NULL: none); open: 0 the game's picture,
   1 the menu; sel: the chosen row, fractions while the pill moves from one to the next; rows_in: 0 to 1 while a page's rows
   come in (sf130), 1 otherwise. rows_only: out holds the last picture of the open menu, so only the rows' box (O2N_PM_BOX_*,
   the whole height) is written. */
#define O2N_PM_BOX_X 30u
#define O2N_PM_BOX_W 482u /* (7.32) the names of five pages, which go farther than the rows */
void o2n_pm_draw(const uint8_t *pic, uint32_t stride, const uint8_t *back, const O2nPmTabs *tabs, const O2nPmRow *rows,
                 uint32_t n, float sel, float open, float rows_in, bool rows_only, uint8_t *out);
/* A short text (the frame counter in play) alone on w x h RGBA8 pixels with premultiplied alpha: ink with a soft dark edge, its
   left edge at x, its line's top at y. */
void o2n_pm_tile(uint8_t *px, uint32_t w, uint32_t h, float x, float y, const char *s);
float o2n_pm_text_width(const char *s);

/* --- + and - together ------------------------------------------------------
 * Both open the menu. They rarely go down in the same reading, so one alone is held back for O2N_PM_CHORD_US; if the other does
 * not follow, the game gets it then, and a press that was already over gets O2N_PM_TAP_US of its own. */
#define O2N_PM_PLUS (1ull << 10) /* nn::hid's button bits */
#define O2N_PM_MINUS (1ull << 11)
#define O2N_PM_CHORD_US 90000u
#define O2N_PM_TAP_US 45000u

typedef struct {
    uint32_t state; /* 0 none down, 1 one down and held back, 2 passed on, 3 both came (hidden until both are up), 4 a late tap */
    uint64_t btn;
    uint64_t t;     /* since when */
} O2nPmChord;

/* One reading's buttons and its time; the buttons the game gets. *both: set in the reading where the pair is complete. */
static inline uint64_t o2n_pm_chord(O2nPmChord *c, uint64_t b, uint64_t now_us, bool *both)
{
    const uint64_t pair = O2N_PM_PLUS | O2N_PM_MINUS, d = b & pair, rest = b & ~pair;
    if (d == pair) {
        if (c->state != 3u) {
            *both = c->state != 2u; /* the second one long after the first: the game has that one already, no menu */
            c->state = c->state == 2u ? 2u : 3u;
        }
        return c->state == 2u ? b : rest;
    }
    if (d) {
        switch (c->state) {
        case 3u:
            return rest;
        case 2u:
            return b;
        case 1u:
            if (d == c->btn && now_us - c->t < O2N_PM_CHORD_US) {
                return rest;
            }
            c->state = 2u;
            return b;
        default:
            c->state = 1u;
            c->btn = d;
            c->t = now_us;
            return rest;
        }
    }
    if (c->state == 1u) {
        c->state = 4u;
        c->t = now_us;
    }
    if (c->state == 4u && now_us - c->t < O2N_PM_TAP_US) {
        return rest | c->btn;
    }
    c->state = 0;
    return rest;
}

/* --- the runtime's side (runtime/port_menu.c) ----------------------------- */

#define O2N_PM_PADS 5u
/* The SDK's i-th pad read (mangled name) and the function that takes its place; the way to the original. At boot. */
const char *o2n_pm_pad(uint32_t i, uint64_t *target);
void o2n_pm_set_pad(uint32_t i, uint64_t orig);
void o2n_pm_setup(bool on, const char *dir); /* dir: the game's folder, for port.ini */
/* (7.32) At boot, before that: the number of a row as port.ini has it, or none. */
uint32_t o2n_pm_saved(const char *dir, const char *key, uint32_t none);
/* (sf349z) Nobody has opened the menu yet (no port.ini, and not in this run): the presents show O2N_PM_HINT for a while. */
bool o2n_pm_hint(void);
#define O2N_PM_HINT "Port settings: + and \xe2\x80\x93 together"
/* (sf124) gpu_sun_gate (o2n/config.h): the mode (0 off, 1 count, 2 on, 3 sparse), its steps, and the pixels a frame may have lit and
   still count as dark (gpu_sun_gate_px). At boot, with the menu or without it. */
void o2n_pm_sun_gate(uint32_t mode, uint32_t n, const float *rt, const int32_t *casc, uint32_t px);
/* (sf248) While the camera stands the resolution does too. The engine's rule (UE 4.27, DynamicResolution.cpp) has a threshold for going up only: every
   8 frames it creeps down by whatever the last frames say, and back up by 2 % when that has added up. Every such step moves every sample of a picture that should
   stand still, and the calm picture (notes/upscaler/fast) can only compare frames of one size. So once the camera has stood RS_SETTLE frames, the time
   between two changes (r.DynamicRes.MinResolutionChangePeriod) is made endless; the engine's other way, at once after two frames over the budget, stays. When
   the GPU has had room for a while the engine may look again. g_o2n_cam_still: frames the camera has stood, from the frame's own matrix (nvn_dk.c). */
extern volatile uint32_t g_o2n_cam_still;
bool o2n_pm_turns(void); /* (7.32) any thread: the right stick is pushed, on whichever pad, by what the game read last */
extern volatile uint32_t g_o2n_light_stays; /* (7.32) this frame's own picture: 1: what changes on the spot is not taken half way */
extern volatile uint32_t g_o2n_cam_went; /* (7.32) centimetres since the last frame, as g_o2n_cam_turned hundredths of a degree */
extern volatile uint32_t g_o2n_cam_turned; /* (7.32) hundredths of a degree: how far the camera has turned since the frame before (nvn_dk.c) */
bool o2n_pm_walks(void); /* (7.32) any thread: the hero is the player's to walk at this moment: the field, and no talk, film or battle */
bool o2n_pm_pushed(void); /* (sf500) any thread: whether a stick of a pad the game goes by is pushed at this moment */
/* (sf265) when a button other than the directions was last down, as the game read the pads (system ticks). */
extern volatile uint64_t g_o2n_press_tick;
/* (sf265, nvn_dk.c us_*) gpu_unseen's counters: [6] frames in a row with an empty main view under the pause menu's background, [7] pictures of other scenes in the last
   frame. (sf269) The scene's targets in the last frame, width and height, and the frames since a button was down. */
extern volatile uint32_t g_o2n_us_n[8], g_o2n_us_size[3];
extern volatile uint32_t g_o2n_res_still_on;   /* 1; a test's switch */
extern volatile uint32_t g_o2n_res_still_n[3]; /* frames held, holds, times the engine was let look again */
/* After each of the game's presents was queued, on the thread that presents. */
void o2n_pm_after_present(uint32_t qslot, uint32_t wslot, uint32_t idx);

/* What the service thread does for the menu (nvn_dk.c menu_job), with all queued work done before. */
enum { O2N_PM_GRAB = 1, O2N_PM_SHOW, O2N_PM_DONE };
typedef struct {
    uint32_t what;
    uint32_t q, w, idx; /* the present that the menu follows: queue, window, window texture */
    uint8_t *px;        /* GRAB: the picture's left px_w columns, O2N_PM_H rows, RGBA8, are written here; SHOW: the menu's */
    uint32_t px_w;
    bool box;           /* SHOW: only the rows' box differs from the last one shown */
} O2nPmJob;
uint32_t o2n_nvn_menu(O2nPmJob *job); /* 0: done */

#endif
