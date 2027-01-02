/*
 * P3R fork (7.32): what mods change in the game's own things while the game runs: single numbers and words in its tables and data assets, by the names
 * the engine itself has for them. On a PC a program does that (Unreal Toolkit, from "<the thing>.obj.xml"); clothes are handed out so, too. The PC's
 * program for mods writes the changes down, one a line, in games/p3r/mods/<mod>/objects.txt:
 *
 *   objects 1
 *   <words> TAB <thing> TAB <class> TAB <way> TAB <value>
 *
 * words: the language it is for ("en"), or "-". thing: its name, or its whole path. way: the names of fields with '/' between them; '#' goes before the
 * number (from 1) or the key of one of many. A key or a row that is not there is made, but for "#?" before it; "#+" is one more behind the last.
 *
 * A thing is changed on the thread that has loaded it, as soon as the engine has done with it and before anybody else gets to see it. Nothing is
 * touched when the game's program is another one than this was written for, and nothing is looked at when no mod has such a list.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "o2n/romfs_io.h"

/*
 * A list of bytes (the game keeps its scripts, BfAsset, and its texts, BmdAsset, in one called mBuf) takes "@<place> <size>": these bytes of the file scripts.bin beside the list. The builder makes them out of a mod's
 * sources, as the PC's program does. The words of such a line, with commas between them: a language; "astrea": what belongs to the second story, "main": what does not.
 *
 * In a list "#=name=value,name=value" is the one whose fields have these numbers, made with them if there is none: a scene of a mod's own in EvtPreDataAsset. A list without a value is emptied. The list of places a world may load later on
 * (StreamingLevels) takes "+/Game/.../LV_X": a place it does not know yet. The thing "@hero" is nobody's: "wears" and a number, whose armour the hero wears (2: the women's).
 */

typedef struct {
    const char *words; /* NULL: whatever the language is */
    const char *way, *value;
} O2nObjLine;

typedef struct {
    const char *name; /* the thing's own */
    const char *path; /* its package's, or NULL */
    uint32_t first, n;
    uint32_t id;      /* the engine's number for its name, once it has one */
} O2nObjThing;

/* Boot, while the game's program is made ready: is there a mod at all? Only then the end of loading is wrapped. */
bool o2n_objects_there(const char *dir);
/* Boot, after o2n_mods_start (dir: the game's folder), before the game runs: the lists of the mods that are on. How many lines; 0: there is nothing to do. */
uint32_t o2n_objects_read(const char *dir);

/* The place in the game's program is the end of loading a thing (game.ini objects); the others by their distance from it. */
#define O2N_OB_NAME (0x19F2600 - 0x1B42CD0)  /* a name out of letters */
#define O2N_OB_MEM (0x1899C18 - 0x1B42CD0)   /* memory: more of it, less, or the first */
#define O2N_OB_NAMES (0x7E44180 - 0x1B42CD0) /* all names (data) */
#define O2N_OB_MAKE (0x369CE90 - 0x1B42CD0)  /* a thing of a class, inside another */
#define O2N_OB_WEARS (0xDFC970 - 0x1B42CD0)  /* (one of the party, item) whether it can be worn */
#define O2N_OB_WHOSE (0xDB9160 - 0x1B42CD0)  /* (item) everybody it is for, a bit each */
#define O2N_OB_SIGN (0xB2CEA0 - 0x1B42CD0)   /* (item) the sign that says so */

/* Boot: NULL when the program at `text` is the one this was written for, else what is another. at: the offset of the end of loading. */
const char *o2n_objects_look(const uint8_t *text, uint64_t size, uint32_t at);
/* Boot: orig: the wrapped function itself; at: its address. Until the lists come it does nothing of its own. */
void o2n_objects_ready(uint64_t orig, uint64_t at);
void o2n_objects_lists(O2nObjThing *t, uint32_t things, const O2nObjLine *l, uint32_t lines);
uint64_t o2n_objects_target(void);
/* Boot: what is wrapped besides, each by its distance from the end of loading; false: there are no more. */
bool o2n_objects_also(uint32_t i, int64_t *from, uint64_t *target);
void o2n_objects_also_ready(uint32_t i, uint64_t orig);
/* Boot, with the lists: whose armour the hero wears, 0: his own. */
void o2n_objects_hero(uint32_t like);
/* The files of the mods that have one; a line's value begins with the number of its. */
void o2n_objects_files(const O2nRomfsHandle *files, uint32_t n);

/* The supervisor, now and then: one line for the log when things have been changed. */
void o2n_objects_tick(void);
