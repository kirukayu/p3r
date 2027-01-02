# Known faults

- **Frame generation is a beta.** With it, for a sixtieth of a second at a time: a few crumbs beside whoever a fast turn uncovers a wall behind, a dark line under a heel, a strip in slightly different light at the edge the camera turns to. At 30, as it starts, there is nothing of the kind.
- Some halls of the tower, the largest ones, run at 20 to 29 frames a second. Where the game would stay under 25 with frame generation on, as on the train, frame generation rests by itself; it comes back in the next lighter place.
- The pause menu takes about a tenth of a second to open. Its Persona page runs at 30 frames a second, the others at 60.
- A shader the port has never met is loaded when it is first seen: a short hitch, once.
- No reflections of the screen, and no ambient occlusion at first (Advanced, Light in the port's menu). Docked shows the same 1280x720.
- Not played from start to end yet.
- Saves: those of the Steam version were tried, up to the end of May. Those of the Microsoft Store version were not, nor any of Episode Aigis.
- Mods: FemC Reloaded has been played through the first battles and walked through the game's places; most others have only been packed, not played. A mod can also be heavier than the port has time for.
- If the log names an older version than the one you installed, or nothing changes after an update: a folder `/atmosphere/contents/0100DAF710194000` from an older install is on the card, and the console takes the program out of it. Move it elsewhere.

## The hero is flat, or not to be seen, in a save of the PC

*Saves* of 7.31.0 put one number of the hero's size in the wrong place. The save on the PC is whole; the one on the Switch stays as it is.

1. Take 7.31.1 or newer and send the saves again with *Saves*. They go into free slots, beside the faulty ones.
2. No slot is free? Then make the folder `/switch/ounce2nx/games/p3r/save-remove` on the card, and copy the faulty saves into it from `save-backup` beside it (there is a folder for the player in there: copy the files, never that folder; they are called `SaveData001`, `SaveData002` and so on, and the number is the slot). At the next start **every slot named in that folder is emptied**, whatever is in it, and then the new saves come in. What was in the slots stays in `save-backup` until the start after that. Look afterwards whether `save-remove` is gone from the card (it is called `save-remove.done` then). If it is still there, delete it, or it empties the slots at every start.
