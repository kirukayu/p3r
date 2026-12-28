#!/usr/bin/env bash
# runtime/npdm.sh: the finished runtime and the title's description, where the builder looks for them (port/).
set -e
cd "$(dirname "$0")/.."
tool=$(command -v npdmtool || echo /opt/devkitpro/tools/bin/npdmtool)
"$tool" runtime/config/p3r.npdm.json port/runtime.npdm
cp runtime/build/o2n-game.nso port/runtime.nso
sha256sum port/runtime.nso port/runtime.npdm
