#!/usr/bin/env bash
# compiler/build.sh: the shader compiler as one file. Into bin/uam.exe (Windows: in MSYS2's UCRT64 shell, without the libraries of MinGW beside it) or bin/uam.
#   Linux:  nothing of the system's in it, so that it starts on any
#   macOS:  for both kinds of processors in one file; Apple's own bison is too old, Homebrew's is taken
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-$here/build-static}
exe=
# no folder of this computer in the file, and no time: its --version would name the minute it was built
export SOURCE_DATE_EPOCH=1767225600
map="-ffile-prefix-map=$here=compiler"
link="-static -static-libgcc -static-libstdc++"
case $(uname -s) in
Linux) ;;
Darwin)
    export MACOSX_DEPLOYMENT_TARGET=12.0 ZERO_AR_DATE=1 PATH="$(brew --prefix bison)/bin:$PATH"
    map="-arch arm64 -arch x86_64 $map"
    link="-arch arm64 -arch x86_64"
    ;;
*)
    exe=.exe
    map="$map -ffile-prefix-map=$(cygpath -m "$here")=compiler"
    link="$link -Wl,--no-insert-timestamp"
    ;;
esac
CFLAGS="$map" CXXFLAGS="$map" LDFLAGS="$link" meson setup "$out" "$here" --buildtype=release --wipe 2>/dev/null ||
CFLAGS="$map" CXXFLAGS="$map" LDFLAGS="$link" meson setup "$out" "$here" --buildtype=release
ninja -C "$out" -j "${JOBS:-$(getconf _NPROCESSORS_ONLN)}"
mkdir -p "$here/../bin"
cp "$out/uam$exe" "$here/../bin/uam$exe"
if [ "$(uname -s)" = Darwin ]; then codesign --force --sign - --identifier uam "$here/../bin/uam"; fi
(cd "$here/../bin" && { sha256sum "uam$exe" 2>/dev/null || shasum -a 256 "uam$exe"; })
