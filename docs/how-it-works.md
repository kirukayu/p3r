# How it works

Persona 3 Reload was never made for the first Switch. The Switch 2 version is the closest relative there is: the same kind of processor and graphics chip, eight years younger. A program for it is almost a program for the old one. *Almost* is what this port is made of, and the builder carries out the part of it that needs the game's files.

## From the dump to the title

| Step | What happens | Where |
|---|---|---|
| dump | The `.nup` or the folder is opened and checked: the right game, the right version, nothing missing. The icon is made from the game's own art, unless you give one of your own. | `engine/src/{dump,paks,icon}.rs` |
| game code | The game's program uses instructions the old processor does not have, 113,000 times. Each is replaced by a branch to a short piece of code that does the same with what there is. 110,000 of those pieces can do without saving registers, because nothing reads them afterwards; that is looked up, one by one. Then 43 words are changed: [`port/main.patch`](../port/main.patch) says which and why. | `engine/src/a57.rs` |
| shaders | 32,285 shaders are taken out of the archives, translated from the new chip's code to GLSL ([`translator/`](../translator), Ryujinx's translator) and compiled for the old one ([`compiler/`](../compiler), uam). 3,954 of them exist in a second, cheaper form that gives the same picture or one very close to it: [`port/recipes/`](../port/recipes) names the game's shader each starts from and holds only the lines that are new. | `engine/src/shaders.rs` |
| models | A shadow needs a character's outline, not the folds of the clothes. For every character two shorter lists of triangles are computed, exact to 4 and 8 millimetres. | `engine/src/meshes.rs` |
| packing | The runtime, its settings and everything made above become one content of the title, the game's own 23 GB another. A new version of the port replaces only the first. | `engine/src/nsp.rs` |
| final check | The file is read back and summed up: what the disk did not keep shows here, not on the console. | |

Besides that the port changes a few numbers in the game's scripts ([`port/scripts.patch`](../port/scripts.patch): the picture behind the pause menu at the size of the screen, a crowd that costs less) and in two of its settings files ([`port/config.txt`](../port/config.txt)).

## Saves

The PC and the console keep the same thing in two ways. A save is the game's own memory, seven pages of it. The PC writes every number that is not nought by itself, with its place, and locks the file; the console writes one block of 917,888 bytes. [`runtime/src/common/save_steam.c`](../runtime/src/common/save_steam.c) makes one into the other. Three things in it are not the same: the settings (the PC keeps its keyboard there); five places in the field, the hero's the first of them, whose size begins one number earlier on the console; and the mark of the ninth add-on, which only the PC has; with that mark the console's game would refuse the save.

The builder puts them into `/switch/ounce2nx/games/p3r/save-import` on the card. When the game opens its saves for the first time after a start, the port lays them into free slots and takes them out of that folder; whatever finds no slot waits there. Steam's own `.sav` files, copied into that folder by hand, are made over by the port itself ([not yet rightly](known-faults.md)).

Before every start the port copies all of the game's saves to `save-backup` on the card.

## On the console

The runtime (`runtime/`, a fork of [Ounce2NX](https://github.com/traumzip/Ounce2NX)) starts in the game's place, loads the game's program beside itself and answers it as a Switch 2 would: the system calls, the services, the graphics library. The game runs natively; nothing is emulated instruction by instruction.

What this port adds to it is mostly graphics, because the old chip has a seventh of the new one's power:

- draws the picture does not need are left out, shaders are joined and split where that saves work, shadows of what stands still are kept
- the picture is drawn at 704 to 1268 points across, as much as the scene leaves time for, and brought to 1280x720 by an upscaler made for this chip
- frame generation, if you want it: between two frames of the game a third picture is made from them, with the camera of the newest one, so the turn of the camera is seen a sixtieth of a second earlier than the game alone would show it
- the engine's own pacing is replaced, which takes 10 to 25 milliseconds off the way from the button to the picture
- between two places the screen is dark for about 2 seconds instead of 4: the game's files are unlocked with the processor's own instructions and unpacked by [libdeflate](https://github.com/ebiggers/libdeflate), the world nobody can see is not drawn, and the console is in the mode Nintendo has for loading screens, asked for through its ordinary interface and given back before the picture returns

## What is not in here

No file of the game, no part of one, and no key. Where the port has to name a place in the game's files it names a number and a checksum. The key the game's archives are locked with is read out of the program in your dump (`engine/src/paks.rs`). A title's headers are locked with keys, too: as the same dump gives the same title everywhere, they come ready in `port/seals.txt`.
