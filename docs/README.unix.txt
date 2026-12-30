0x1A P3R: Persona 3 Reload on the first Nintendo Switch, from your own dump of the Switch 2 version.

In a terminal, in this folder:

    ./p3r-cli "path to the dump" --out "folder for the NSP"

You can drag the dump into the terminal instead of typing its path. Keep the folders "bin" and "port" beside p3r-cli.

macOS: before the first start, once, in this folder (the program is not signed with an Apple account):

    xattr -dr com.apple.quarantine .

You need: a dump of version 1.0.3 (a .nup, or a folder with exefs and romfs) and 25 GB of free space.
For a new version of the port add --update and install the small file over the old one.

Free software under the GNU GPL, version 2. Not made or approved by ATLUS, SEGA or Nintendo.
Do not share the NSP it builds: your copy of the game is inside.
