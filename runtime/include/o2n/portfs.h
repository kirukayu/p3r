#pragma once

/*
 * P3R fork (7.32): the port's large files lie packed in its title.
 *
 * The translated shaders and the lists of triangles are 330 MB; packed they are less than half of that, and whoever updates the port installs that much less. The builder writes such a file as <name>.z (evoker: engine/src/zfile.rs): a head,
 * where each block begins, the blocks (o2n/untight.h), 32 KiB of the file in each. Here the title's RomFS gets a second name that knows them: whoever opens port:/<name> reads the file as it was, from any place in it.
 */

#include <stdbool.h>

/* Launcher thread, once: from now on the device to (without its colon) has the files that begin at from (a device with its colon, and a folder on it if need be). False: there is no such device, and nothing is there under that name. */
bool o2n_portfs_start(const char *from, const char *to);
