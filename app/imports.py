"""What a Windows program can ask the system for: its libraries and their functions, and whether the name of a network library stands anywhere in the file.

imports.py <program>... [--all]     the list (--all: every function)
imports.py --none <program>...      nothing but the verdict; fails if there is a network library, or a trace of the computer it was built on"""
import os, struct, sys

NET = ('ws2_32', 'wsock32', 'wininet', 'winhttp', 'urlmon', 'dnsapi', 'iphlpapi', 'mswsock', 'httpapi', 'rasapi32', 'websocket', 'netapi32', 'fwpuclnt', 'webio')


def libraries(d):
    pe = struct.unpack_from('<I', d, 60)[0]
    n, o = struct.unpack_from('<H', d, pe + 6)[0], struct.unpack_from('<H', d, pe + 20)[0]
    sections = [struct.unpack_from('<IIII', d, pe + 24 + o + 40 * i + 8) for i in range(n)]
    at = lambda r: next(p + r - v for vs, v, ps, p in sections if v <= r < v + max(vs, ps))
    name = lambda r: d[at(r):d.index(b'\0', at(r))].decode()
    for table, size in ((1, 20), (13, 32)):  # asked for at the start, asked for later
        r = struct.unpack_from('<I', d, pe + 24 + 112 + 8 * table)[0]
        while r:
            e = d[at(r):at(r) + size]
            if table == 1:
                dll, thunk = struct.unpack_from('<I', e, 12)[0], struct.unpack_from('<I', e, 0)[0] or struct.unpack_from('<I', e, 16)[0]
            else:
                dll, thunk = struct.unpack_from('<I', e, 4)[0], struct.unpack_from('<I', e, 16)[0]
            if not dll:
                break
            f, t = [], at(thunk)
            while q := struct.unpack_from('<Q', d, t)[0]:
                f.append('#%d' % (q & 0xFFFF) if q >> 63 else name((q & 0x7FFFFFFF) + 2))
                t += 8
            yield name(dll), f
            r += size


def main():
    files = [a for a in sys.argv[1:] if not a.startswith('--')]
    bad = False
    own = [w for w in (os.environ.get('USERNAME', ''), os.environ.get('COMPUTERNAME', '')) if len(w) > 3]
    for p in files:
        d = open(p, 'rb').read()
        low = d.lower()
        has = lambda w: w.lower().encode() in low or w.lower().encode('utf-16-le') in low
        if '--none' not in sys.argv:
            print(p)
            for dll, f in libraries(d):
                print('   ', dll, len(f), ' '.join(f) if '--all' in sys.argv else ' '.join(f[:6]))
        net = [x for x in NET if has(x)]
        traces = [x for x in own + [':\\Users\\'] if has(x)]
        print('%s: names of network libraries anywhere in the file: %s; traces of the computer it was built on: %s' % (os.path.basename(p), net or 'none', traces or 'none'))
        bad |= bool(net or traces)
    sys.exit(bad and '--none' in sys.argv)


main()
