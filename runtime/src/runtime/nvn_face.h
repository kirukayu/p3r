/* nvn_face: the GPU's side of gpu_portrait's masks (P3R fork, sf349; notes/lean/faces): what each cell of 16 x 16 texels of a texture holds, a byte each, as facecut.h has it, drawn once a texture and read back. Recorded into the
   game's own list between nvn_dk.c's own_begin and own_end (pt_work). Service thread. */
#ifndef NVN_FACE_H
#define NVN_FACE_H
#include <deko3d.h>
#include <stdbool.h>
#include <stdint.h>
#define FACE_JOBS 4u /* textures on their way at a time: each has a target and a place to be read back to of its own */
/* The shaders, the targets and the memory, at the first call; false: not to be had (said once in the log), for good. */
bool o2n_face_ready(void);
/* The states its draws need. */
void o2n_face_begin(DkCmdBuf cb);
/* Rows y0 to y1 of the cells of a texture of w x h texels into job's target. */
void o2n_face_rows(DkCmdBuf cb, uint32_t job, const DkImageView *tex, uint32_t w, uint32_t h, uint32_t y0, uint32_t y1);
/* All that was drawn and copied so far is done before what follows (the copy engine works beside the 3D engine). */
void o2n_face_wait(DkCmdBuf cb);
/* job's cells into its memory: w / 16 bytes a row, one row behind the other. */
void o2n_face_back(DkCmdBuf cb, uint32_t job, uint32_t w, uint32_t h);
/* One row of a texture of 16 bit floats, w texels of four, into job's memory. */
void o2n_face_row(DkCmdBuf cb, uint32_t job, const DkImageView *tex, uint32_t row, uint32_t w);
/* job's memory, once the GPU is past the list the copy stands in. Not cached by the CPU: one wide read. */
const uint8_t *o2n_face_bytes(uint32_t job);
void o2n_face_device_gone(void);
#endif
