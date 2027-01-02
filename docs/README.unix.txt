0x1A P3R: Persona 3 Reload on the first Nintendo Switch, from your own dump of the Switch 2 version.

macOS: before the first start, once, in a terminal in this folder (the program is not signed with an Apple account):

    xattr -dr com.apple.quarantine .

Then double-click "0x1A P3R.command".

Linux: in a terminal, in this folder:

    ./p3r-cli

It asks for your dump (drag it into the window), for the voices and the videos, and for a folder. Keep "bin" and "port" beside it.
A mod, or saves of the PC version, go the same way: drag them in, then the card of the Switch.

Without questions:

    ./p3r-cli "the dump" --out "a folder for the NSP" [--voices en|ja] [--original-films] [--update]
    ./p3r-cli --mod "a mod: its folder, .7z, .zip or .pak" --out "the card of the Switch"
    ./p3r-cli --saves "the saves, or their folder" --out "the card of the Switch"

You need: a dump of version 1.0.3 (a .nup, or a folder with exefs and romfs) and 25 GB of free space.
For a new version of the port take "The port alone" (--update) and install the small file over the old one.

Free software under the GNU GPL, version 2. Not made or approved by ATLUS, SEGA or Nintendo.
Do not share the NSP it builds: your copy of the game is inside.
