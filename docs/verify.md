# Check it yourself

## Built by GitHub from this code

```
gh attestation verify 0x1A-P3R.zip --repo kirukayu/p3r
```

(or `0x1A-P3R-linux.tar.gz`, `0x1A-P3R-macos.tar.gz`) names the commit and the workflow. Nobody can sign that for a file built at home, me included.

One file in it is not GitHub's: `port/runtime.nso`, which runs on the console. It is built from `runtime/` on my computer: the seals in `port/seals.txt` hold for one very file, and GitHub's machine makes it a little differently. The workflow builds it as well (its artifact `runtime`), so that you can see the source is whole. (7.31.1 brings the runtime of 7.31.0 along, made from the tag `v7.31.0`: the change to `save_steam.c` after it is so far only in the program for the computer.)

## The same code gives the same file

Fork the repository, open *Actions*, run *release*: GitHub builds everything on a fresh machine and prints the checksums. They are the ones in `SHA256SUMS.txt`. By hand, with the compilers the workflow names:

```powershell
.\build.ps1 -All
```

or, on Linux and macOS, `./build.sh --all && python3 pack.py`. Another version of Visual C++, GCC or Xcode gives another checksum.

## It never goes online

```
python app/imports.py --none 0x1A-P3R.exe
python app/imports.py --none bin/translate.exe
python app/imports.py --none bin/uam.exe
```

looks for the names of Windows' network libraries anywhere in the file. Expected: none. Or run it in Windows Sandbox with the network off; save this as `p3r.wsb` with your own folders:

```xml
<Configuration>
  <Networking>Disable</Networking>
  <MappedFolders>
    <MappedFolder><HostFolder>C:\0x1A-P3R</HostFolder><ReadOnly>true</ReadOnly></MappedFolder>
    <MappedFolder><HostFolder>D:\dump</HostFolder><ReadOnly>true</ReadOnly></MappedFolder>
    <MappedFolder><HostFolder>D:\out</HostFolder></MappedFolder>
  </MappedFolders>
</Configuration>
```

On Linux and macOS `python3 app/imports.py --none p3r-cli bin/translate bin/uam` looks for the functions that open a connection. Or run it with no network at all:

```
unshare -rn ./p3r-cli <dump>
sandbox-exec -p '(version 1)(allow default)(deny network*)' ./p3r-cli <dump>
```

the first on Linux, the second on macOS.

## It touches only your dump and one new file

[Process Monitor](https://learn.microsoft.com/sysinternals/downloads/procmon), filtered for `0x1A-P3R.exe`, `translate.exe`, `uam.exe`, shows

- read: the dump, the program's own folder, Windows' own files
- written: `Persona 3 Reload.nsp.part`, renamed at the end

## It holds no keys

The contents of a title have headers locked with keys of Nintendo. The same dump gives the same contents everywhere, so their locked headers are known: they are in `port/seals.txt`, each with the checksum of what it locks.

An icon of your own, or a choice of DLC nobody sells, makes a title that is not known. Then, too, `prod.keys` is read, for `header_key` and `key_area_key_application_00` ([`engine/src/keys.rs`](../engine/src/keys.rs)).

## Your result is the right one

The same dump gives the same bytes on every computer. The window compares them and speaks up if they differ. By hand:

```
p3r-cli <dump> --parts parts
```

SHA-256 of every part: [`port/reference.sha256`](../port/reference.sha256). Windows, Linux and macOS, Intel and ARM: [`tests/same_shaders.py`](../tests/same_shaders.py) puts random programs through both shader tools and compares them with what comes out on Windows, on GitHub before every release. [`tests/check_nsp.py`](../tests/check_nsp.py), which shares no code with the program, takes a finished NSP apart.

## Why Windows warns

SmartScreen counts how many people have run a file. A new one starts at nothing: *More info*, *Run anyway*. If an antivirus complains, please open an issue with its name and what it says.

## Why macOS does not start it

A program from the internet starts on a Mac only if its maker has an Apple developer account, for 99 dollars a year, and has sent it to Apple. This one has not been. `xattr -dr com.apple.quarantine .` in its folder takes the mark off that the browser gave the files; nothing else on the Mac changes. A file fetched with `curl` has no such mark.
