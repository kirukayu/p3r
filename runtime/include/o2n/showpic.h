#pragma once

/*
 * P3R fork (sf197), pictures: one a refresh (src/runtime/showpic.c, notes/pacing).
 *
 * exp335 read the system's own book of the pictures (GET_BUFFER_HISTORY): with frame generation on, a frame's two pictures came onto the screen in
 * the same refresh, always. Both were handed to the system as the frame's lists went to the GPU, a swap interval of one each. The compositor takes
 * a picture whose fence has not passed, and the display controller flips to it at the first refresh after that; the two had the same fence, so
 * both flips came due together and the second covered the first. No made picture was ever seen.
 *
 * So the pictures wait here, and the thread that follows the display's refreshes hands over one at a time, right before its own refresh and only when
 * the GPU is through with it. Measured (exp337, tools/hitch/lead.py): handed over a millisecond before a refresh it is on the screen at that refresh,
 * always; half a millisecond before, half of them come one later.
 */

#include <deko3d.h>
#include <stdbool.h>
#include <stdint.h>

struct NWindow;

/* Pictures go through here (pacing is set, and the display's refreshes are seen). */
bool o2n_show_on(void);
/* The graphics service thread: image img goes to window w's display when the ones before it have been seen, and stays for cover refreshes. done: the
   GPU is through with it. frame, x: the game's frame it belongs to and pacing.c's count of refreshes after it (0: not known). */
void o2n_show_put(struct NWindow *w, int32_t img, uint32_t cover, uint32_t frame, uint64_t x, const DkFence *done);
/* (sf275) With cover: another picture may come for the refresh after, or none may: then this one stays until the next one's own refresh, which the two x tell. */
#define O2N_SHOW_MORE 0x100u
/* (sf223) Pictures that came onto the screen so far, and the refresh the last of them came at: two looks give the pictures a second, exactly. */
void o2n_show_seen(uint32_t *pictures, uint64_t *refresh);
/* The window goes: nothing is handed over any more, what waits is forgotten. */
void o2n_show_drain(void);
/* (sf438) An image of w to draw into that the refreshes' thread took from the system ahead of time, and the fence behind which the display is done with it. False: there is none. The graphics service thread. */
bool o2n_show_taken(struct NWindow *w, int32_t *img, DkFence *f);
/* (sf466) The next image that is free, there or in the system, however long it takes. False: libnx has to ask for it itself. */
bool o2n_show_image(struct NWindow *w, int32_t *img, DkFence *f);
extern uint32_t g_o2n_show_images; /* how many the window has */

/* The refreshes' thread (screentime.c): how long until the next picture's moment, ns; that moment. */
uint64_t o2n_show_wait(void);
void o2n_show_step(void);

/* For tests: how long before a refresh the thread looks (us), the last moment for a picture to be done before it (us), the swap interval sent along. */
extern volatile uint32_t g_o2n_show_us[2], g_o2n_show_iv;
/* Pictures handed over, refreshes a picture stayed too long because the next one was not there, because the GPU was not through with it; calls the
   system refused and the last result; the most pictures waiting; steps missed because the thread woke too late. */
/* How late the thread woke for a picture, how long the wait for the GPU's end took, how long the call to the system: counts by time (under 0.1, 0.3,
   1, 2, 4, 8, 16 ms, more). The thread's core (0 to 2, 3 and up: as it was made) and priority (0: the same), applied live. */
extern volatile uint32_t g_o2n_show_t[3][8], g_o2n_show_core, g_o2n_show_prio;
void o2n_show_place(void);
/* The thread's steps at which a picture was due, for reads from the PC: when (us, low 32 bits), how late it woke, how long it waited for the picture,
   how long the call took (us); the outcome (1 handed over, 2 the GPU was not through, 3 no picture, 4 steps slept through before it) in the top byte
   of the last. */
#define O2N_SHOW_RING 4096u
extern volatile uint32_t g_o2n_show_log[O2N_SHOW_RING][4], g_o2n_show_log_n;
enum { SHOWN_N, SHOWN_DRY, SHOWN_LATE, SHOWN_REFUSED, SHOWN_RC, SHOWN_DEEP, SHOWN_SLEPT, SHOWN_COUNT };
extern volatile uint32_t g_o2n_show_n[SHOWN_COUNT];
