# Mods

Most mods for the PC version work here: models, clothes, pictures, films, music, voices, battle themes, scripts, scenes, texts, numbers, and the colours of the interface. FemC Reloaded Project works as a whole.

## From the computer

1. Start `0x1A-P3R.exe`, press **Mods**. There is every mod [GameBanana](https://gamebanana.com/games/18557) has for the game and a console can run.
2. Connect the Switch with a cable and open **Run MTP responder** in DBI, or put its card into the computer.
3. Press a mod: its page opens, with its pictures and what its maker says of it. **To the Switch** fetches it, makes it over and puts it there. While it loads: **Pause**, **Resume**, **Cancel**. The small line under a mod in the list does the same without the page.

The mod is on when the game starts next. The one chosen last wins over the others where two change the same thing.

**Options.** Some mods bring things to choose from: clothes for the same person, one portrait or another. They stand on the mod's page under **Options**; so does what a mod's own program asks on the PC, in its maker's words and as it is set there at first. Of those that change the same thing one is on. On a mod that is on the Switch already, **Apply** puts the new choice there.

**On the Switch** lists what is there: on or off, up and down (the upper one wins), away. A mod of your own goes at the second press, for nobody can fetch it again. When its maker has put out a newer version, the list says so, and **Update** on the mod's page takes it with the parts you had chosen.

**Saves.** What is on a mod's page is sometimes no mod but saves. They open in the window's list of saves, where you choose which go to the Switch; a slot that is taken is never written over.

**A mod of your own**: drop it on the window just as it was downloaded, a `.7z`, a `.zip`, a `.rar` or its folder. Several at once are fine.

On the way a mod is made over for the console: loose files become an archive, archives packed with Oodle are unpacked, pictures that are not packed get packed. What programs do for mods on the PC while the game runs (sounds, clothes, single numbers, scripts, scenes, colours) is written down in lists, and the port does it. A mod's own program is never run: the window reads in it which folder goes with which setting. Nothing of the game is changed. What comes out of the net is checked against the sum GameBanana gives for it.

**New clothes** (mods for P3R.CostumeFramework) take the place of what that person wears every day, in the tower and outside; special clothes stay as they are. Where a mod says itself which clothes it stands for, that counts. Its voices, songs and pictures for the end of an all-out attack go along.

What other mods ask for on the PC (Reloaded-II, Unreal Essentials, Ryo Framework, Costume Framework, BGME, Unreal Atlus Script, Unreal Toolkit) is not needed: the port does their work.

Without the window: `p3r-cli --mod <the mod> --out <the card, or a folder>`.

## In the game

Press **+** and **−** together, page **Mods**.

- Left and right: off, on. A mod with all its parts is one line; which of them are in it is chosen in the window
- **X** and **Y**: up, down. If two mods change the same thing, the upper one wins

Changes count from the next start. To delete a mod, delete its folder on the card: `/switch/ounce2nx/games/p3r/mods/`.

## What does not work

A mod can also be a program for Windows, and what the program itself does cannot run on a console: trackers, editors, new rules, menus of its own. The window says which mods are such. What of a mod can run is put on the Switch all the same.

Six of these programs the port has of its own, written anew for the Switch's program, and it switches them on with the mod: *Always Cutin*, *Growth 3 For All*, *Social Stat Tracker*, *Guard Regen*, *Level UP BGM*, *Main Menu Music*.

Shaders are made for one graphics card only. A mod's new material keeps the game's shader of the same name and gets the mod's numbers and colours; one that the game has no such shader for shows the nearest thing the game has.

## Something is wrong

**Broken** beside a mod: it cannot be read and is left out, the others run. The log says why (`/switch/ounce2nx/games/p3r/logs/last-summary.txt`).

**Held back**: the game fell twice in a row right after its start, so it has started without mods. Change something on the page, and they are tried again.

## By hand

```
/switch/ounce2nx/games/p3r/mods/<its name>/
    paks/     name_P.pak, name_P.utoc, name_P.ucas
    romfs/    single files, under the path they have in the game
    mod.ini   may be missing: name = ..., version = ...

    sound.txt, sound.bin      sounds in the place of the game's
    objects.txt, scripts.bin  changes to the game's tables, its scripts and its texts
    colours.txt               colours of the interface
    patches.txt               words of the game's program: patch = main+0x<where> 0x<what stands there> 0x<what comes there>,
                              and what the port does itself (runtime: include/o2n/own.h)
```

The lists are plain text, one change a line; the computer's window writes them. If one word of a `patches.txt` is not what stands there, none of that mod's is written.

Archives of Unreal Engine 4.27, packed with Zlib or not at all.
