#!/usr/bin/env bash
# shots.sh <out folder>: every state of the window in both languages, drawn by the program itself (built with --features pictures). P3R_DUMP names a dump for the covers, EXE the program.
cd "$(dirname "$0")"; O=${1:-preview/raw}; EXE=${EXE:-./target/release/p3r-window-pictures.exe}; mkdir -p "$O"
S="empty drag looking ready nokeys tight building leaving done unmatched how failed failed.space failed.small failed.keys failed.unlike failed.unfinished failed.archive failed.locked failed.addons failed.parts failed.bytes"
export EXE O; for l in ru en; do for s in $S; do echo $l $s; done; done | xargs -P 5 -L 1 bash -c '"$EXE" --picture "$O/$0.$1.bmp" $1 $0 1 0.46'
${PYTHON:-python} - "$O" $S <<'PY'
import sys
from PIL import Image
O, S = sys.argv[1], sys.argv[2:]
for l in ('ru', 'en'):
    k, w, h = 3, 900, 560
    sheet = Image.new('RGB', (k * (w + 24) + 24, -(-len(S) // k) * (h + 24) + 24), (30, 32, 36))
    for i, s in enumerate(S):
        sheet.paste(Image.open(f'{O}/{l}.{s}.bmp').convert('RGB'), (24 + i % k * (w + 24), 24 + i // k * (h + 24)))
    sheet.save(f'{O}/{l}.png')
PY
