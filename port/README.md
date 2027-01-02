# What the port brings along

Everything here is the port's own. Nothing in it is a file of the game or a part of one: where a place in the game's files is meant, there is a number and, where it matters, a checksum.

| File | What it is |
|---|---|
| `game.ini` | The settings of the port and the changes to the program that are made while it runs, sorted by what they are for |
| `main.patch` | The 43 changes to the program that are made when the title is built |
| `main.walls` | Places in the program where its shortening stops, because `game.ini` changes them later |
| `config.txt` | The lines the port puts into two settings files of the game |
| `scripts.patch` | The bytes the port changes in the game's scripts: a crowd that costs less, the picture behind the pause menu |
| `shaders.idx` | Where each of the 32,285 shaders lies in the game's archives |
| `stubs.idx` | More packages with shaders, for the list of what the game has to know of each of them when its code is left out |
| `tight.tab` | Which way each piece of the game's newer archives is packed anew: numbers, nothing of the game's |
| `sounds.tab` | How long each piece of the game's sounds gets when it is packed anew |
| `recipes/` | The port's own shaders: which of the game's each starts from, which runs of its lines are kept, and every new line |
| `crowd.lists` | Shorter lists of triangles for the crowd's shadows: numbers of points, no shapes. For everybody else such lists are computed from the dump |
| `runtime.nso`, `runtime.npdm` | The runtime, built from [`runtime/`](../runtime), and what the console wants to know about it |
| `reference.sha256` | What the finished parts have to come out as |
| `dump.sha256` | The checksums of version 1.0.3's files |
| `seals.txt` | The locked headers of the finished title's contents, each behind the checksum of what it locks: with them nobody needs keys. They belong to the runtime named in the first lines |

`files/` goes into the title as it is:

| File | What it is |
|---|---|
| `settings.ini` | How the runtime starts: no overlay, no diagnostics, errors in the log |
| `shaders.dither`, `.fsplit`, `.fsset`, `.vsprobe`, `.mats` | Tables: which of the game's shaders has a shorter form, and when that one may be used |
| `shaders.earlyz`, `.tex3d`, `.pointfold`, `.gsfold` | The same as numbers: which shaders can ask for depth first, which read light volumes, which shadow draws can do without a geometry shader |
| `shaders-warm.txt` | The shaders met so far in play, by number: the runtime makes them before they are needed |
| `shaders.ilist` | Eight lists of triangles for the crowd far away: numbers of points, no shapes |
