"""same_shaders.py [--sums]: programs put together at random from instructions the console's shaders are made of, through bin/translate and bin/uam.

What the two make of them is known: tests/shaders.sha256 comes from Windows, where the port was made. Another processor, another compiler or another library
has to give the same bytes, or a dump gives another title there. The words in tests/shaders.txt are random, too: nothing of a game is in them.
--sums writes the checksums anew."""
import hashlib, os, struct, subprocess, sys

here = os.path.dirname(os.path.abspath(__file__))
bin_ = os.environ.get('BIN') or os.path.join(here, '..', 'bin')
exe = '.exe' if os.name == 'nt' else ''
PROGRAMS = 800


class Random:
    def __init__(self):
        self.x = 1

    def __call__(self, n):
        self.x = (self.x * 6364136223846793005 + 1442695040888963407) & (1 << 64) - 1
        return (self.x >> 33) % n


def run(name, *args):
    half = ['arch', '-' + os.environ['ARCH']] if 'ARCH' in os.environ else []  # macOS: the programs hold two, and Apple's processors run Intel's as well
    return subprocess.Popen([*half, os.path.join(bin_, name + exe), *args], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, env={**os.environ, 'UAM_RA_RETRIES': '16'})


def program(r, words):
    """A pixel shader: every one of the first 32 registers is a colour in the end, so that nothing is thrown away."""
    n = 6 + r(8) * r(9)
    code = [words[r(len(words))] for _ in range(n)]
    for i in range(n):
        k = r(16)
        if k < 2:  # only if a predicate holds
            code[i] = code[i] & ~(15 << 12) | (r(3) | r(2) << 3) << 12
        elif k == 2:  # a jump ahead
            code[i] = 0x947 | (r(3) | r(2) << 3) << 12 | (4 * r(n - i)) << 34 | 7 << 87
    head = struct.pack('<20I', 2 | 3 << 5 | 5 << 10, 0, 0, 0, 0, 0, *[0xAAAAAAAA] * 8, 0, 0, 0, 0, 0xFFFFFFFF, 0) + bytes(48)
    return head + b''.join(c.to_bytes(16, 'little') for c in code + [0x794D | 7 << 87])


def main():
    words = [int(w, 16) for w in open(os.path.join(here, 'shaders.txt')).read().split()]
    translate, uam, r, out = run('translate'), run('uam', '--serve'), Random(), []
    made = 0
    for i in range(PROGRAMS):
        p = program(r, words)
        translate.stdin.write(b'ps 29' + b' 0' * 13 + b' %d 0\n' % len(p) + p)
        translate.stdin.flush()
        w = translate.stdout.readline().split()
        text = translate.stdout.read(int(w[1]))
        module, fell = b'', False
        if w[0] == b'ok':
            translate.stdout.read(int(w[2]))
            uam.stdin.write(struct.pack('<III', 4, 0, len(text)) + text)
            uam.stdin.flush()
            head = uam.stdout.read(8)
            if len(head) == 8:
                bad, n = struct.unpack('<II', head)
                module = uam.stdout.read(n)
                made += not bad
            else:  # no compiler of a game writes such a program, and this one falls over it: nothing to compare
                fell = True
                uam.wait()
                uam = run('uam', '--serve')
        text, module = (hashlib.sha256(b).hexdigest()[:16] for b in (text, module))
        out.append('%s %s' % (text, '-' if fell else module))
    for p in (translate, uam):
        p.stdin.close()
        p.wait()
    known = os.path.join(here, 'shaders.sha256')
    if '--sums' in sys.argv:
        with open(known, 'w', newline='\n') as f:
            f.write('\n'.join(out) + '\n')
    want = open(known).read().split('\n')[:-1]
    texts = [i for i in range(PROGRAMS) if out[i].split()[0] != want[i].split()[0]]
    modules = [i for i in range(PROGRAMS) if want[i].split()[1] not in ('-', out[i].split()[1])]
    print('%d programs, %d of them to the end; %d translated otherwise %s, %d compiled otherwise %s' % (PROGRAMS, made, len(texts), texts[:9], len(modules), modules[:9]))
    sys.exit(bool(texts or modules))


main()
