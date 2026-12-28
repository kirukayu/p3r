#pragma once

/*
 * P3R fork (sf261), camera_step: the camera answers the stick at once.
 *
 * The game's free camera (school, dormitory, Tartarus: UFldCameraBehaviorFree) has waits of its own in it. In the school (tools/hitch/camfree.py reads them out of the
 * running game) it does nothing for 0.05 s after the stick has moved, which at 30 frames a second are two whole frames, takes 0.1 s to its full 125 degrees a
 * second, goes on turning at that speed for 0.1 s after the stick is let go, and takes 0.1 s to stop: 17 to 20 degrees too far, a quarter of a second late. No
 * shorter way of a frame through the engine and the GPU makes up for that.
 *
 * The function that moves it once a frame (main.elf 0xc22c6c, the behaviour and the step in seconds) is wrapped: while it runs, the four waits and times of both
 * axes are what the player chose; after it they are the game's own again, so nothing else that reads them sees a difference. How fast it turns and how the stick's
 * way translates into speed stay the game's.
 *
 * The hero (sf262, main.elf 0xc61070, the walk by the stick): a turn of the stick by less than 25 degrees goes through in steps over three frames, one of more than
 * 45 in one. At once here means one frame for all of them.
 *
 * The stick as it is now (sf263). The game reads its pads as a frame begins and moves the camera 11 to 21 ms later, when everybody else has had their turn (exp397). So the
 * pad is asked once more right before the camera moves, and what the game made of the first reading is corrected by the difference. Only where the game does hand the
 * stick on to the camera as it is: what it had must be what its own rule (stick_of) makes of the first reading. A stick that has just left the middle waits for the
 * next frame: nobody could tell whether the game would listen to it. The hero's walk goes by the left stick as it is now in the same way.
 */

#include <stdbool.h>
#include <stdint.h>

/* which: 0 the camera's step, 1 the hero's, 2 (sf273) the function that reads both sticks for the game (main.elf 0xd88dc4): Direct has its own dead zone, a tenth of the way, round, for 46 % of each axis. */
uint64_t o2n_cam_target(uint32_t which);
void o2n_cam_ready(uint32_t which, uint64_t game_fn);
bool o2n_cam_there(void);

/* 0: as the game has it; 1: at once; 2: the camera without its waits, the game's own ramps, the hero as the game has it. The port menu's Controls row. */
extern volatile uint32_t g_o2n_cam_direct;

/* The last steps, for reads from the PC (tools/hitch/camlog.py): the engine's frame, us since the game read the pads, the behaviour's state, then as floats: the
   step, the stick (x, y), how fast it turns after it (across, up). */
#define O2N_CAM_RING 512u
extern volatile uint32_t g_o2n_cam_log[O2N_CAM_RING][8], g_o2n_cam_log_n;

/* A test's switch: 0: the stick as the game read it. What the last correction went by: the first reading as the camera should have had it (x, y), as it had it, the
   second reading (floats); then how often the camera was corrected, and how often the game did not hand the stick on. */
extern volatile uint32_t g_o2n_cam_late, g_o2n_cam_late_n[2];
extern volatile float g_o2n_cam_late_at[6];

/* The hero's steps: how often the walk was corrected by the left stick as it is now, how often not (the middle, or the game had another), us since the game read
   the pads. */
extern volatile uint32_t g_o2n_hero_n[3];

/* (sf273) How often the game asked for the sticks, was given our reading of the left one, of the right one, had another than the pad's. A test's switch: 0: the game's own dead zones. */
extern volatile uint32_t g_o2n_stick_n[4], g_o2n_stick_own;

/* port_menu.c, the game's thread: when the game last read a connected pad (system ticks); and that pad's left (0) or right (1) stick then and now (false: none, or
   the port menu has it). */
extern volatile uint64_t g_o2n_pad_tick;
extern volatile uint64_t g_o2n_walk_tick; /* (sf501) camstep.c: when the game last asked for the sticks because the player may walk (system ticks) */
bool o2n_pm_stick(uint32_t which, int32_t was[2], int32_t now[2]);
