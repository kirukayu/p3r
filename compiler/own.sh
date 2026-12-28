#!/usr/bin/env bash
# compiler/own.sh: the port's own shaders (the upscaler, frame generation, the menu's blur ...), compiled with bin/uam.exe into the runtime's folder of finished
# modules. Their checksums are known: the compiler and the texts together are what the port was tested with.
set -e
cd "$(dirname "$0")/.."
from=runtime/src/runtime/shaders_own
to=runtime/src/runtime/shaders_bin
rm -rf "$to"
mkdir -p "$to"
one() {
    case $1 in *_vsh.glsl) s=vert ;; *_csh.glsl) s=comp ;; *_gsh.glsl) s=geom ;; *) s=frag ;; esac
    ./bin/uam.exe -s $s -o "$2/$(basename "$1" .glsl).dksh" "$1"
}
export -f one
ls $from/*.glsl | xargs -P "${JOBS:-4}" -I{} bash -c 'one {} '"$to"
if [ "$1" = "--sums" ]; then (cd $to && sha256sum -- *.dksh | sed 's/ \*/  /') > $from/SHA256SUMS; fi
(cd $to && sha256sum --quiet -c "../shaders_own/SHA256SUMS") && echo "$(ls $to | wc -l) shaders of the port, every one as it should be"
