#pragma once

/*
 * P3R fork (sf192), screen_times: when pictures really come onto the screen (src/runtime/screentime.c, notes/pacing).
 *
 * A frame counter says how many pictures were handed over in a second, not how long each stayed, and that is what the eye sees. The
 * window's old meter (screen_meter) took the fence of an acquired image for the moment the display let go of it; with five images the
 * next free one was let go of long ago, so it measured when the runtime asks. Here a thread of its own waits for the display's
 * refresh (vi's vsync event) and asks the system's window for its own book of the last eight pictures: when each was handed over and
 * when it was shown. Another thread waits for the end of every frame's work on the GPU.
 */

#include <stdbool.h>
#include <stdint.h>

/* Boot: on or off (a measurement; its times also steer the pacing where that is on). */
void o2n_st_set(uint32_t mode);
uint32_t o2n_st_mode(void);

/* The rings, for reads from the PC (tools/hitch/show.py). Times in us since the console started, low 32 bits. */
#define O2N_ST_RING 4096u
typedef struct {
    uint32_t frame;    /* the window's own number of the picture */
    uint32_t queued;   /* handed over */
    uint32_t shown;    /* on the screen (0: not yet, or never) */
    uint32_t state;    /* the slot's state in the system's words */
} O2nStShow;
typedef struct {
    uint32_t present;  /* the game's present */
    uint32_t game_us;  /* the engine's step of this frame (View.DeltaTime), us */
    uint32_t real_us;  /* the engine's real clock (View.RealTime), us, low 32 bits */
    uint32_t called;   /* the present ran on the service thread */
    uint32_t done;     /* the GPU was through with the frame */
    uint32_t pictures; /* handed over for it; (sf246) + 256: the camera cut in this frame */
    uint32_t first;    /* the first one's number among all pictures handed over */
    uint32_t pad;
} O2nStFrame;
/* (sf275) n more pictures of the last present's frame are handed over; its entry says so: + 512, they come after the frame's own. Service thread. */
void o2n_st_more(uint32_t n);
extern volatile uint32_t g_o2n_st_vsync[O2N_ST_RING], g_o2n_st_vsync_n;
extern volatile O2nStShow g_o2n_st_show[O2N_ST_RING];
extern volatile uint32_t g_o2n_st_show_n;
extern volatile O2nStFrame g_o2n_st_frame[O2N_ST_RING];
extern volatile uint32_t g_o2n_st_frame_n;
