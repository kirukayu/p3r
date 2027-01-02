# Licences

What is in which program, and under which licence. The texts lie beside this file.

| Program | Licence | Made with |
|---|---|---|
| `0x1A-P3R.exe`, `p3r-cli.exe` | GPL-2.0 | zbic (GPL-2.0), meshoptimizer (MIT), libdeflate (MIT), Zstandard (BSD-3-Clause), the LZMA SDK (public domain), x264 (GPL-2.0 or later), OpenH264 (BSD-2-Clause), bc7enc (MIT), vgmstream (ISC; how the sounds are written), oozextract (MIT), Rust and the libraries in `Rust libraries.txt` (MIT and the like), the font Martian Grotesk (OFL) |
| `bin/translate.exe`, a program of its own | MIT | Ryujinx's shader translator with nxnative's and Ounce2NX's additions (MIT), .NET (MIT), Gommon (MIT), Humanizer (MIT), MsgPack-Cli (Apache-2.0), the SPIR-V headers (Khronos) |
| `bin/uam.exe`, a program of its own | zlib, MIT | uam by fincs, Mesa's GLSL and nouveau compilers, MinGW-w64, the GCC runtime (GPL with its runtime exception) |
| `port/runtime.nso`, runs on the console | GPL-2.0 or later, for FFmpeg's sake; its own source is MIT | Ounce2NX (MIT), nxnative (MIT), FFmpeg (GPL), libvpx (BSD), libdeflate (MIT), Zstandard (BSD-3-Clause), vgmstream (ISC; how the sounds are written), deko3d (zlib), libnx (ISC), newlib, zlib, FidelityFX FSR 1 (MIT), Ryujinx's translator for the shaders it carries |

For Linux `bin/uam` has the GNU C library in it (LGPL-2.1 or later) in place of MinGW-w64; `compiler/build.sh` puts it together with another one, if you want. The programs for macOS have nothing of MinGW-w64 and GCC in them.

Everything else in this repository, the recipes and lists in `port/` included, is under the GPL-2.0.
