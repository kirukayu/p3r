"""What a program can ask the system for. Windows: its libraries and their functions, and whether the name of a network library stands anywhere in the file.
Linux and macOS: the functions it takes from the system or, where it has the system's library in it, those that are there; and whether one opens a connection.

imports.py <program>... [--all]     the list (--all: every function)
imports.py --none <program>...      nothing but the verdict; fails if there is a network library or function, or a trace of the computer it was built on
imports.py --only winhttp.dll <program>...      the same, but this one network library may be there"""
import os, struct, sys

NET = ('ws2_32', 'wsock32', 'wininet', 'winhttp', 'urlmon', 'dnsapi', 'iphlpapi', 'mswsock', 'httpapi', 'rasapi32', 'websocket', 'netapi32', 'fwpuclnt', 'webio')

# without one of the first two no program for Linux or macOS reaches another computer; the rest ask for names and wait for calls
CALLS = ('socket', 'connect', 'connectx', 'bind', 'listen', 'accept', 'accept4', 'getaddrinfo', 'gethostbyname', 'gethostbyname_r', 'getnameinfo', 'res_query', 'res_search', 'nw_connection_create', 'CFSocketCreate', 'CFStreamCreatePairWithSocketToHost')


def functions(d):
    """The names of functions in a program for Linux (ELF) or macOS (Mach-O, for one kind of processor or several)."""
    text = lambda at: d[at:d.index(b'\0', at)].decode('utf-8', 'replace')
    out = set()
    if d[:4] == b'\x7fELF':
        at, size, n = struct.unpack_from('<Q', d, 40)[0], *struct.unpack_from('<HH', d, 58)
        sections = [struct.unpack_from('<IIQQQQIIQQ', d, at + size * i) for i in range(n)]
        for s in sections:
            if s[1] in (2, 11):  # all of its names, those for the system's libraries
                names = sections[s[6]][4]
                out |= {text(names + struct.unpack_from('<I', d, s[4] + k)[0]).split('@')[0] for k in range(0, s[5], 24)}
    else:
        parts = [struct.unpack_from('>5I', d, 8 + 20 * i)[2] for i in range(struct.unpack_from('>I', d, 4)[0])] if d[:4] == b'\xca\xfe\xba\xbe' else [0]
        for base in parts:
            c = base + 32
            for _ in range(struct.unpack_from('<I', d, base + 16)[0]):
                kind, size = struct.unpack_from('<II', d, c)
                if kind == 2:
                    at, n, names = struct.unpack_from('<III', d, c + 8)
                    out |= {text(base + names + struct.unpack_from('<I', d, base + at + 16 * k)[0]).removeprefix('_') for k in range(n)}
                c += size
    return out - {''}


def unix(d):
    return d[:4] in (b'\x7fELF', b'\xca\xfe\xba\xbe', b'\xcf\xfa\xed\xfe')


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
    known = sys.argv[sys.argv.index('--only') + 1] if '--only' in sys.argv else ''
    files = [a for a in sys.argv[1:] if not a.startswith('--') and a != known]
    bad = False
    own = [w for w in (os.environ.get('USERNAME', ''), os.environ.get('COMPUTERNAME', '')) if len(w) > 3]
    home = os.path.expanduser('~')
    for p in files:
        d = open(p, 'rb').read()
        if unix(d):
            f = functions(d)
            if '--none' not in sys.argv:
                print(p, len(f), ' '.join(sorted(f)) if '--all' in sys.argv else '')
            net = [x for x in CALLS if x in f or '__' + x in f]
            traces = [x for x in {home, '/home/runner', '/Users/runner', '/Users/', os.getcwd()} if len(x) > 5 and x.encode() in d]
            print('%s: functions for a network among its %d: %s; traces of the computer it was built on: %s' % (os.path.basename(p), len(f), net or 'none', traces or 'none'))
            bad |= bool(net or traces) or len(f) < 20  # with no names in it, it tells nothing
            continue
        low = d.lower()
        has = lambda w: w.lower().encode() in low or w.lower().encode('utf-16-le') in low
        if '--none' not in sys.argv and not known:
            print(p)
            for dll, f in libraries(d):
                print('   ', dll, len(f), ' '.join(f) if '--all' in sys.argv else ' '.join(f[:6]))
        net = [x for x in NET if has(x)]
        traces = [x for x in own + [':\\Users\\'] if has(x)]
        print('%s: names of network libraries anywhere in the file: %s; traces of the computer it was built on: %s' % (os.path.basename(p), net or 'none', traces or 'none'))
        bad |= bool([x for x in net if x != known.removesuffix('.dll')] or traces)
    sys.exit(bad and ('--none' in sys.argv or bool(known)))


main()
