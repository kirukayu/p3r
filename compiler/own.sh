#!/usr/bin/env bash
# compiler/own.sh: the port's own shaders (the upscaler, frame generation, the menu's blur ...), compiled with bin/uam into the runtime's folder of finished
# modules. Their checksums are known: the compiler and the texts together are what the port was tested with.
set -e
cd "$(dirname "$0")/.."
from=runtime/src/runtime/shaders_own
to=runtime/src/runtime/shaders_bin
rm -rf "$to"
mkdir -p "$to"
uam=./bin/uam
if [ -f bin/uam.exe ]; then uam=./bin/uam.exe; fi
export uam
one() {
    case $1 in *_vsh.glsl) s=vert ;; *_csh.glsl) s=comp ;; *_gsh.glsl) s=geom ;; *) s=frag ;; esac
    $uam -s $s -o "$2/$(basename "$1" .glsl).dksh" "$1"
}
export -f one
sum() { if command -v sha256sum > /dev/null; then sha256sum "$@"; else shasum -a 256 "$@"; fi; }
ls $from/*.glsl | xargs -P "${JOBS:-4}" -I{} bash -c 'one {} '"$to"
if [ "$1" = "--sums" ]; then (cd $to && sum -- *.dksh | sed 's/ \*/  /') > $from/SHA256SUMS; fi
(cd $to && sum --quiet -c "../shaders_own/SHA256SUMS") && echo "$(($(ls $to | wc -l))) shaders of the port, every one as it should be"
