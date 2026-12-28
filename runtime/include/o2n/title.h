#pragma once
/* P3R fork (sf349x): the runtime out of its own title. A title as the builder makes it carries the port's files in its RomFS and the
   game's in an add-on content of its own (title ID + 0x1001), so a new port is a small install and the game's 23 GB stay. A title
   without a RomFS (the one of before) reads the folder on the card as ever; so does this one when the folder holds a file "loose".
   (sf349y) Without that content the game's files may lie on the card, from the time before: updates/262144/romfs in the port's folder. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define O2N_TITLE_PORT "port:"    /* the port's files */
#define O2N_TITLE_GAME "gamefs:"  /* the game's */
#define O2N_TITLE_FOLDER "p3r"    /* the folder on the card for what is written: settings, logs, copies of the saves */
#define O2N_TITLE_ID 0x0100DAF710194000ull /* the port's number; a title of another one is a test and has a folder of its own */

/* A file inside a storage: where its bytes begin. Both strings and numbers last as long as the program. */
typedef struct {
    const char *path; /* "xrd777/Content/..." */
    uint64_t at, size;
    uint32_t session, object;
} O2nTitleFile;

/* Launcher thread, once, before anything else is read. False: not such a title. */
bool o2n_title_open(uint64_t program_id);
bool o2n_title(void);
/* Every file of the game's content (game) or of the port's own; NULL and 0 without one. */
const O2nTitleFile *o2n_title_files(bool game, uint32_t *n);
/* The port's file of that name, or NULL. */
const O2nTitleFile *o2n_title_port_file(const char *path);
/* What the opening saw, for the log (which is not open yet then). */
const char *o2n_title_note(void);
/* The folder in games/ this title writes to. */
const char *o2n_title_folder(void);
/* The card's folder that stands for the game's content ("sdmc:/..."), or NULL. */
const char *o2n_title_loose(void);
