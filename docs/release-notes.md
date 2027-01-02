**Mods, out of the window.** *Mods* shows what there is for the game at [GameBanana](https://gamebanana.com/games/18557). Every mod has its page there, with pictures and words. Connect the Switch, press *To the Switch*: it is fetched, made over from the PC's format and put on the card. Where a mod brings clothes or portraits to choose from, you choose on its page. *On the Switch* turns them on and off, says which one wins and takes them away. A mod of your own goes the same way: drop it into the window as you have it (`.7z`, `.zip`, `.rar` or its folder). A mod that keeps the game from starting is held back by itself. 311 of the 351 there run, all of it or nearly all: models, clothes, portraits, music, voices, battle themes, scripts, colours of the interface. *Always Cutin*, *Growth 3 For All*, *Social Stat Tracker*, *Guard Regen* and *Level UP BGM* run as well, though they are programs for the PC: the port does the same by itself. What a mod's own program asks on a PC, its page asks here. [What works and what does not](https://github.com/kirukayu/p3r/blob/main/docs/mods.md)

**FemC Reloaded Project** runs as a whole, in Episode Aigis too: the heroine with her clothes, portraits, voices, songs, scenes and pink menus. So does **P3P Kotone Cutscenes For Reload**, her own animated films.

**A smaller game.** All of it is 16.7 GB now instead of 23.5. Four of these gigabytes cost nothing: archives and sounds are packed anew and come out byte for byte as they were; left out is only the machine code of the Switch 2's shaders, which no other chip can run. The others come from the twelve largest films: their hardest scenes stay as they are, the rest is packed anew so close to the originals that on the Switch's screen it is a fifth of one step of 255 apart. Two rows before the build: *Videos: Original* keeps the films as they are (19.3 GB), *Voices* leaves one language out (13.6 GB). This comes with a whole build; *Only the port* leaves the game on the console as it is.

**Linux and macOS.** The builder runs there too, in a terminal: start it and drag your dump into it. Mods and saves of the PC version go the same way, onto the card of the Switch. Any 64-bit Linux since 2021, the Steam Deck among them; macOS 12 or newer, on Apple's processors and Intel's. New, and tried on fewer computers than the window.

**Quick start**, a row of the menu (**+** and **−**): the title at once, without notices, logos and opening.

**Motion blur**, a slider in the same menu: as much of it as you like while the camera turns. Off at first; while it is on, a turn costs some resolution.

**A tidier menu.** What you use is on the first page; everything else lies behind *Advanced*, in five short pages.

**Cheats**, a page in the same menu, all off at first: up to ten times the experience and the damage you deal, less damage taken or none at all, HP, SP and Theurgy that stay full, Shuffle Time wherever the game throws dice for it, money that stays at its most.

**Faster where it was slowest.** Some halls of the tower hold models with over a million triangles. What of them lies outside the picture, behind something or farther than anybody can tell apart is not drawn any more, and lamps cost less. The train holds 30 frames a second; it ran at about 20, and at 13 with frame generation on. With frame generation on, the slowest street went from 15 frames a second to 30 and three halls from 24 and 27 to 30.

**It does not run out of memory any more** where it did: leafing through Personas in the menu, holding R in a battle, long play. Switching frame generation on does not stop the game any more either.

**No blue frame any more** where the window of a dialogue had just been. It flashed for a picture or two, with frame generation and without.

**Frame generation:**

- people are shown between two poses the game itself has drawn: as new as the world round them, a sixtieth of a second sooner after your stick than in 7.31, and as even as it where the game runs at 20
- when a wall pushes the camera the picture goes on; it stopped for a moment each time
- the sides of the picture stay sharp and even while the camera turns; they were a blurred band in every second picture, and a little lighter or darker
- nothing is torn in battles any more: not the smoke of a blast, not the picture with the eyes at a shot, not the words on the floor at the start
- the people in the streets walk as evenly as you do; they went in small jerks
- a shadow goes along with whoever throws it; there was a second, fainter one behind the hero
- whoever calls a Persona or runs into the picture is whole; now and then somebody was cut in half, or a cap came without a head
- the common attack is clean: no light blue rags, no shadow of somebody who has gone, nobody there twice
- captions that come in from an edge are not cut any more
- nothing in the interface flashes: neither the letters of a dialogue nor the words beside a button
- behind a heavy page the 60 come back at once
- it rests where it costs the game too much: the train ran at 20 with it and flickered, and holds its 30 now
- nobody jumps back who comes into the picture again after a while

**Controls:** pushing the stick sideways does not lift the camera any more.

**Saves:** a slot that cannot be read is never taken for an empty one; the port's settings are not lost when the card is full.

To update, choose *Only the port* and install the small file (232 MB) over the old one. Your saves stay.

New here? Unpack `0x1A-P3R.zip`, start `0x1A-P3R.exe`, drop your dump (Switch 2, version 1.0.3) into the window. On Linux and macOS take the `.tar.gz` with that name; `README.txt` in it says how it starts.

[Known faults](https://github.com/kirukayu/p3r/blob/main/docs/known-faults.md) · [Check it yourself](https://github.com/kirukayu/p3r/blob/main/docs/verify.md)
