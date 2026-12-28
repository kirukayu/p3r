"""For whoever works on the port: puts the contents of a small NSP (p3r-cli --update) into a whole one in place of its own, without writing the game's 23 GB again.
refresh_nsp.py <whole.nsp> <small.nsp>"""
import os, struct, sys


def entries(f):
    magic, n, room, _ = struct.unpack('<4sIII', f.read(16))
    assert magic == b'PFS0'
    e = [struct.unpack('<QQII', f.read(24)) for _ in range(n)]
    names = f.read(room)
    base = 16 + 24 * n + room
    return base, [(names[o:names.index(b'\0', o)].decode(), base + a, s) for a, s, o, _ in e]


with open(sys.argv[1], 'r+b') as w, open(sys.argv[2], 'rb') as s:
    base, old = entries(w)
    _, new = entries(s)
    assert len(old) == 5 and len(new) == 3, 'a whole title has five contents, an update three'
    keep = old[:2]  # the game's files and their list
    assert keep[0][2] > 20 << 30 and keep[1][0].endswith('.cnmt.nca')
    at = keep[1][1] + keep[1][2]
    w.seek(0)
    w.write(b'\0' * 16)  # not a title while it is half done
    w.seek(at)
    rows = list(keep)
    for name, o, size in new:
        s.seek(o)
        rows.append((name, at, size))
        left = size
        while left:
            b = s.read(min(left, 1 << 22))
            w.write(b)
            left -= len(b)
        at += size
    w.truncate(at)
    head = b'PFS0' + struct.pack('<III', 5, base - 16 - 24 * 5, 0)
    names = b''
    for name, o, size in rows:
        head += struct.pack('<QQII', o - base, size, len(names), 0)
        names += name.encode() + b'\0'
    assert len(head) + len(names) <= base
    w.seek(0)
    w.write((head + names).ljust(base, b'\0'))
print(os.path.getsize(sys.argv[1]), 'bytes')
