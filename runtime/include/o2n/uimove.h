#ifndef O2N_UIMOVE_H
#define O2N_UIMOVE_H
/* P3R fork (sf277): what the interface draws, frame by frame. A quad of the interface is told again in the next frame by its shaders, its texture and its place among such draws; how it moved is known then. Here: a record of it for the PC (tools/hitch/uirates.py: which
 * parts move in every frame of the game, which only in every second one). Service thread. */
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint64_t vkey, fkey;       /* the shaders */
    uint32_t tex, target;      /* its first texture's handle; the slot of the texture it is drawn into */
    uint32_t prim, count;      /* count: vertices */
    uint32_t stride, window;   /* window: the target is the window's picture */
    const uint8_t *v;          /* the first vertex, in the game's memory (the CPU does not cache it) */
    const float *m;            /* the vertex shader's matrix, 16 floats (columns); NULL: not known */
    uint32_t cut[4];           /* the scissor, for o2n_ui_half: left, top, right, bottom; all 0: not told */
} O2nUiDraw;

/* Test: poke how many frames to record (up to 120); g_o2n_ui_done: the number of the last file written, ui-<n>.bin in the log folder. */
extern volatile uint32_t g_o2n_ui_go, g_o2n_ui_done;
extern bool g_o2n_ui_look; /* a record runs: o2n_ui_draw wants the draws */
void o2n_ui_draw(const O2nUiDraw *d);
void o2n_ui_frame(uint32_t present); /* a present */

/* (sf279) gpu_ui_even (o2n/config.h). While pictures are made between the game's (gpu_framegen) the world moves at every refresh and the interface, drawn by the same draws into both, at every second one: beside the rest it looked like a quarter of the rate, and
 * whatever hangs over somebody's head shook against them. Here every draw of the interface finds itself in the last frame; the first of the two pictures gets it half way from there, the second one where the game has it. Nothing is guessed ahead: no overshoot when a
 * window stops, and what is new comes as it is. All of one frame's draws in turn, then o2n_ui_next. Service thread. */
#define O2N_UI_STRIDE 48u /* FDefaultVS's vertex: place (4 floats), colour (4), texture coordinates (2), and two more */
/* The draw's vertices half way (count of them, O2N_UI_STRIDE bytes each; good until the next call); NULL: it stands still, is new, or is another one. m is needed. */
const void *o2n_ui_half(const O2nUiDraw *d);
/* What the last call found: the thing stands, it has moved (that is when there are vertices half way), or nobody knows it from the last frame; and, where it has moved, the scissor half way. */
enum { O2N_UI_STILL, O2N_UI_MOVED, O2N_UI_NEW };
extern uint32_t g_o2n_ui_what, g_o2n_ui_cut[4];
void o2n_ui_next(void); /* a frame is done: its draws are the last ones now */
void o2n_ui_forget(void);
extern volatile uint32_t g_o2n_ui_n[6]; /* draws asked for: that stood still, moved, were new, too much for the lists; frames; draws that chose among several */

#endif
