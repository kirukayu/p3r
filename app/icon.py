"""icon.py: icon.png and, for the small sizes, icon_small.png (icon.html) at every size Windows asks for -> icon.ico"""
import io, struct
from PIL import Image

SIDES = (16, 20, 24, 32, 40, 48, 64, 96, 128, 256)
large, small, parts = Image.open('icon.png').convert('RGBA'), Image.open('icon_small.png').convert('RGBA'), []
for s in SIDES:
    b = io.BytesIO()
    (small if s < 64 else large).resize((s, s), Image.LANCZOS).save(b, 'PNG', optimize=True)
    parts.append(b.getvalue())
at, head = 6 + 16 * len(parts), struct.pack('<3H', 0, 1, len(parts))
for s, p in zip(SIDES, parts):
    head += struct.pack('<4B2H2I', s % 256, s % 256, 0, 0, 1, 32, len(p), at)
    at += len(p)
open('icon.ico', 'wb').write(head + b''.join(parts))
