#!/usr/bin/env bash
# compiler/build.sh (in MSYS2's UCRT64 shell): the shader compiler as one file, without the libraries of MinGW beside it. Into bin/uam.exe.
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-$here/build-static}
# no folder of this computer in the file, and no time: its --version would name the minute it was built
export SOURCE_DATE_EPOCH=1767225600
map="-ffile-prefix-map=$here=compiler -ffile-prefix-map=$(cygpath -m "$here")=compiler"
CFLAGS="$map" CXXFLAGS="$map" LDFLAGS="-static -static-libgcc -static-libstdc++ -Wl,--no-insert-timestamp" meson setup "$out" "$here" --buildtype=release --wipe 2>/dev/null ||
CFLAGS="$map" CXXFLAGS="$map" LDFLAGS="-static -static-libgcc -static-libstdc++ -Wl,--no-insert-timestamp" meson setup "$out" "$here" --buildtype=release
ninja -C "$out" -j "${JOBS:-$(nproc)}"
mkdir -p "$here/../bin"
cp "$out/uam.exe" "$here/../bin/uam.exe"
sha256sum "$here/../bin/uam.exe"
