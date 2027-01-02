#pragma once

/*
 * P3R fork (7.32): the Switch 2's shader code stays out of memory.
 *
 * Every material of the game carries the machine code of its shaders in its own package (FShaderMapResourceCode: a list of hashes and a list of packed records), and the engine keeps all of it for as long as the material is loaded,
 * because it makes a shader only when something is first drawn with it. By day at the school that is 67,000 records of 554 materials: 272 MiB. None of that code can run on this console; the runtime takes no more out of it than the
 * shader's name (nvn.c, shader_key) and draws with the port's own.
 *
 * The builder writes every record of the game once more without its code into a table, shaders.stub: 52,000 of them, a little over 2 MB. As soon as the engine has read such a list, each record in it is exchanged for sixteen bytes that
 * say which one of the table it is; when the engine makes the shader and unpacks the record, it gets the one of the table. That one has the shader's name where the compiler's own number was, and a version of its own by which nvn.c knows it.
 * A record the table does not have (a mod's own shader, or one of the few with constants behind the code) stays as it is.
 *
 * In a game the builder has packed anew the sixteen bytes lie in the packages already (evoker: engine/src/stubs.rs).
 */

#include <stdbool.h>
#include <stdint.h>

#define O2N_STUB_FILE "shaders.stub"
#define O2N_STUB_MARK 0x62757453u /* "Stub": a record of sixteen bytes that begins so */
#define O2N_STUB_VER 0x53C9u      /* the version of a control section whose shader has no code: its name is at +0x28 */

/* Launcher thread, before the game runs: the table of dir. False: there is none, and nothing is exchanged. */
bool o2n_stubs_read(const char *dir);
uint64_t o2n_stubs_target(void);
/* The engine's function that reads such a list, and its two for memory. */
void o2n_stubs_ready(uint64_t engine_fn, uint64_t alloc, uint64_t release);
bool o2n_stubs_on(void); /* in place */
/* The engine unpacks a record of sixteen bytes: 1 if out holds it, 0 if it is none of the table. */
uint32_t o2n_stub_give(void *out, uint32_t out_bytes, const void *in);

extern volatile uint32_t g_o2n_st_on; /* live: 0 leaves lists as they come */
enum { O2N_STN_LISTS, O2N_STN_TAKEN, O2N_STN_KIB, O2N_STN_LEFT, O2N_STN_GIVEN, O2N_STN_US, O2N_STN_BAD, O2N_STN_N };
extern volatile uint32_t g_o2n_st_n[O2N_STN_N]; /* lists read; records exchanged, KiB they had; left as they were; given to the engine for a shader; us in all of that; faults */
