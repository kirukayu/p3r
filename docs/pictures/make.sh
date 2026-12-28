#!/usr/bin/env bash
# docs/pictures/make.sh: the picture of the window in README, drawn by the program itself (built with --features pictures). Nothing of the game is in it.
cd "$(dirname "$0")"
"${EXE:-../../target/release/p3r-window-pictures.exe}" --picture window.bmp empty en 2
${PYTHON:-python} - <<'PY'
import os
from PIL import Image, ImageDraw
p = Image.open('window.bmp').convert('RGB')
m = Image.new('L', (p.width * 2, p.height * 2), 0)
ImageDraw.Draw(m).rounded_rectangle((0, 0, m.width - 1, m.height - 1), 64, 255)
p.putalpha(m.resize(p.size, Image.BOX))
p.save('window.png', optimize=True)
os.remove('window.bmp')
PY
