# 0x1A | P3R

Persona 3 Reload on the first Nintendo Switch, from your own dump of the Switch 2 version.

![The window](docs/pictures/window.png)

Drop the dump into the window, get `Persona 3 Reload.nsp`, install it with DBI.

## You need

- your own dump of Persona 3 Reload for Switch 2, version 1.0.3 (update 262144): a `.nup`, or a folder with `exefs` and `romfs`. DLC in it are used
- a first-generation Switch with Atmosphère and signature patches, 24 GB free on the card
- Windows 10 or 11, or [Linux or macOS](#linux-and-macos); 25 GB free

No `prod.keys`. Only an icon of your own, or a choice of DLC nobody sells, takes them ([why](docs/verify.md#it-holds-no-keys)).

For a new version of the port choose **Only the port** and install the small file over the old one.

## Linux and macOS

The same builder without its window: `0x1A-P3R-linux.tar.gz` (x86-64; Ubuntu 22.04, Debian 12 and whatever is as new) and `0x1A-P3R-macos.tar.gz` (macOS 12 or newer, Apple's processors and Intel's). In a terminal:

```
tar -xzf 0x1A-P3R-macos.tar.gz
cd 0x1A-P3R-macos
xattr -dr com.apple.quarantine .
./p3r-cli ~/Downloads/dump --out ~/Desktop
```

`xattr` is for macOS alone and only once: the program is not signed with an Apple account, and macOS would not start it ([why](docs/verify.md#why-macos-does-not-start-it)). A folder can be dragged into the terminal instead of typing its path. `--update` makes only the port.

Saves of the PC version need the window, for now.

## Saves

**Saves** in the window lists those of the PC version and puts them on the Switch: through the cable (DBI, *Run MTP responder*) or onto its card. At the next start they are in the game's list; a slot that is taken is never written over.

Another port's saves on the same Switch come over by themselves if the game has none yet.



## On the Switch

|          |                                                                                            |
| -------- | ------------------------------------------------------------------------------------------ |
| Speed    | 30 frames a second at stock clocks; stable 60 with frame generation, a beta that is off at first |
| Picture  | 704 to 1268 wide, by what the scene leaves room for, scaled to 1280x720                    |
| Settings | **+** and **−** together                                                                   |

[Known faults](docs/known-faults.md)



## More

[How it works](docs/how-it-works.md) · [Reports and changes](CONTRIBUTING.md) · [Licences](licences/README.md)

Build it with `.\build.ps1`, on Linux and macOS with `./build.sh --all`; `.github/workflows/release.yml` names every tool and version.

## Thanks !!

The runtime is a fork of [Ounce2NX](https://github.com/traumzip/Ounce2NX) by traumzip. nxnative, Ryujinx's shader translator, [uam](https://github.com/devkitPro/uam) by fincs, Mesa, [deko3d](https://github.com/devkitPro/deko3d), libnx, FFmpeg, [meshoptimizer](https://github.com/zeux/meshoptimizer), [libdeflate](https://github.com/ebiggers/libdeflate), [zbic](https://github.com/kinnay/zbic), [NUP](https://github.com/a55uka/nup), hacBrewPack, [switchbrew](https://switchbrew.org), [Martian Grotesk](https://github.com/evilmartians/grotesk), NASA's map of the moon.

Free software under the [GNU GPL, version 2](LICENSE).
