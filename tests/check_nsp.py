"""Takes a finished NSP apart, written from switchbrew's pages alone and sharing nothing with the engine: every checksum, the signature, every file.
check_nsp.py <file.nsp> <prod.keys> [folder the game's files came from] [folder for the contents]"""
import hashlib, os, struct, sys
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
from cryptography.hazmat.primitives.asymmetric import rsa, padding
from cryptography.hazmat.primitives import hashes
path, keyfile = sys.argv[1:3]; src = sys.argv[3] if len(sys.argv) > 3 and sys.argv[3] != '-' else None; save = sys.argv[4] if len(sys.argv) > 4 else None
K = {a.strip(): b.strip() for a, b in (l.split('=', 1) for l in open(keyfile) if '=' in l)}; HK, KA = bytes.fromhex(K['header_key']), bytes.fromhex(K['key_area_key_application_00'])
ecb = lambda k, d, enc=False: (lambda c: c.update(d) + c.finalize())((Cipher(algorithms.AES(k), modes.ECB()).encryptor if enc else Cipher(algorithms.AES(k), modes.ECB()).decryptor)())
def ctr(k, high, at, d): c = Cipher(algorithms.AES(k), modes.CTR(high + (at >> 4).to_bytes(8, 'big'))).decryptor(); return c.update(d) + c.finalize()
def xts(d):
    out = b''
    for s in range(len(d) // 512):
        t = int.from_bytes(ecb(HK[16:], s.to_bytes(16, 'big'), True), 'little')
        for i in range(32): b = d[512 * s + 16 * i:512 * s + 16 * i + 16]; m = t.to_bytes(16, 'little'); x = ecb(HK[:16], bytes(p ^ q for p, q in zip(b, m))); out += bytes(p ^ q for p, q in zip(x, m)); t = t << 1 ^ (0x87 if t >> 127 else 0); t &= (1 << 128) - 1
    return out
bad = []
def ok(c, what):
    if not c: bad.append(what)
    return c
f = open(path, 'rb'); magic, n, room, _ = struct.unpack('<4sIII', f.read(16)); ok(magic == b'PFS0', 'PFS0'); E = [struct.unpack('<QQII', f.read(24)) for _ in range(n)]; names = f.read(room); base = 16 + 24 * n + room
files = [(names[o:names.index(b'\0', o)].decode(), base + a, s) for a, s, o, _ in E]; ok(base + max(a + s for a, s, _, _ in E) == os.path.getsize(path), 'the file ends where the list says'); ok(base % 32 == 0, 'the list is 32-aligned')
class Sec:
    def __init__(s, nca, at, size, key, high): s.n, s.at, s.size, s.k, s.h = nca, at, size, key, high
    def read(s, o, n):
        a = o & ~15; f.seek(s.n + s.at + a); d = ctr(s.k, s.h, s.at + a, f.read(((o + n + 15) & ~15) - a)); return d[o - a:o - a + n]
kinds = {0: 'program', 1: 'meta', 2: 'control', 5: 'data'}; metas = []; seen = {}
for name, at, size in files:
    f.seek(at); h = hashlib.sha256(); left = size
    while left: b = f.read(min(left, 1 << 24)); h.update(b); left -= len(b)
    sha = h.digest(); ok(name.split('.')[0] == sha[:16].hex(), name + ': named by its checksum'); f.seek(at); H = xts(f.read(0xC00)); ok(H[0x200:0x204] == b'NCA3', name + ': NCA3')
    kind, csize, title = H[0x205], struct.unpack_from('<Q', H, 0x208)[0], struct.unpack_from('<Q', H, 0x210)[0]; ok(csize == size, name + ': size'); key = ecb(KA, H[0x300:0x340])[32:48]; seen[sha] = (kinds.get(kind), size)
    print('%s  %-8s %016x  %d bytes' % (name[:12], kinds.get(kind), title, size)); npdm = None
    for k in range(4):
        a, z = struct.unpack_from('<II', H, 0x240 + 16 * k)
        if not z: continue
        F = H[0x400 + 512 * k:0x600 + 512 * k]; ok(hashlib.sha256(F).digest() == H[0x280 + 32 * k:0x2A0 + 32 * k], '%s: header of section %d' % (name, k)); S = Sec(at, a * 512, (z - a) * 512, key, F[0x140:0x148][::-1]); ok(z * 512 <= size and F[4] == 3 and F[0] == 2, name + ': section')
        if F[2] == 1:
            ok(F[3] == 2, 'hash kind'); bs = struct.unpack_from('<I', F, 0x28)[0]; ho, hs, po, ps = struct.unpack_from('<4Q', F, 0x30); T = S.read(ho, hs); D = S.read(po, ps); ok(hashlib.sha256(T).digest() == F[8:40], name + ': master checksum'); ok(T == b''.join(hashlib.sha256(D[i:i + bs]).digest() for i in range(0, ps, bs)), name + ': list checksums')
            _, m, r, _ = struct.unpack_from('<4sIII', D); L = [struct.unpack_from('<QQII', D, 16 + 24 * i) for i in range(m)]; nm = D[16 + 24 * m:16 + 24 * m + r]; B = 16 + 24 * m + r
            for o, s, q, _ in L:
                x = nm[q:nm.index(b'\0', q)].decode(); d = D[B + o:B + o + s]; print('    ', x, s)
                if x == 'main.npdm': npdm = d
                if x.endswith('.cnmt'): metas.append((x, title, d))
                if save: os.makedirs(save, exist_ok=True); open(save + '/' + kinds.get(kind) + '_' + x, 'wb').write(d)
        else:
            ok(F[3] == 3 and F[8:12] == b'IVFC' and struct.unpack_from('<I', F, 8 + 12)[0] == 7, name + ': IVFC'); lv = [struct.unpack_from('<QQI', F, 8 + 16 + 24 * i) for i in range(6)]; want = F[8 + 0xC0:8 + 0xE0]; up = S.read(lv[0][0], lv[0][1]); ok(hashlib.sha256(up).digest() == want, name + ': master checksum of the tree')
            for i in range(1, 6):
                o, s, l = lv[i]; got = []; 
                for p in range(0, s, 1 << 24):
                    d = S.read(o + p, min(1 << 24, s - p))
                    got += [hashlib.sha256(d[q:q + (1 << l)].ljust(1 << l, b'\0')).digest() for q in range(0, len(d), 1 << l)]
                got = b''.join(got); ok(up[:len(got)] == got and not any(up[len(got):]), '%s: level %d' % (name, i + 1))
                if i < 5: up = S.read(o, s)
            o = lv[5][0]; R = struct.unpack('<10Q', S.read(o, 80)); dt, ft = S.read(o + R[3], R[4]), S.read(o + R[7], R[8]); dh, fh = (struct.unpack('<%dI' % (R[2 + 4 * i] // 4), S.read(o + R[1 + 4 * i], R[2 + 4 * i])) for i in (0, 1)); N = 0xFFFFFFFF
            def hsh(p, s):
                h = p ^ 123456789
                for c in s: h = (h >> 5 | h << 27) & N ^ c
                return h
            found = {}
            def files_of(e, at_):
                p, sib, cd, cf, nx, ln = struct.unpack_from('<6I', dt, e)
                while cf != N:
                    P, s2, do, ds, nx, ln = struct.unpack_from('<IIQQII', ft, cf); nmx = ft[cf + 32:cf + 32 + ln]; ok(P == e, name + ': a file\'s folder'); found[at_ + nmx.decode()] = (do, ds); q = fh[hsh(e, nmx) % len(fh)]
                    while q not in (N, cf): q = struct.unpack_from('<I', ft, q + 24)[0]
                    ok(q == cf, name + ': a file is found by its name'); cf = s2
                while cd != N:
                    P, s2, _, _, nx, ln = struct.unpack_from('<6I', dt, cd); nmx = dt[cd + 24:cd + 24 + ln]; ok(P == e, name + ': a folder\'s folder'); q = dh[hsh(e, nmx) % len(dh)]
                    while q not in (N, cd): q = struct.unpack_from('<I', dt, q + 16)[0]
                    ok(q == cd, name + ': a folder is found by its name'); files_of(cd, at_ + nmx.decode() + '/'); cd = s2
            files_of(0, ''); print('     %d files in the tree' % len(found))
            if kind == 5 and src:
                here = {os.path.relpath(os.path.join(d, x), src).replace('\\', '/'): os.path.join(d, x) for d, _, fs in os.walk(src) for x in fs}; ok(set(here) == set(found), 'the same names'); 
                for x, p in here.items():
                    do, ds = found.get(x, (0, -1)); ok(ds == os.path.getsize(p) and do % 16 == 0, x + ': size')
                    with open(p, 'rb') as g:
                        for q in range(0, max(ds, 0), 1 << 24): ok(g.read(min(1 << 24, ds - q)) == S.read(o + R[9] + do + q, min(1 << 24, ds - q)), x + ': bytes')
            elif save:
                for x, (do, ds) in found.items(): p = save + '/%s%d/' % (kinds[kind], k) + x; os.makedirs(os.path.dirname(p), exist_ok=True); open(p, 'wb').write(S.read(o + R[9] + do, ds))
    if npdm:
        q = struct.unpack_from('<I', npdm, 0x78)[0]; key2 = rsa.RSAPublicNumbers(65537, int.from_bytes(npdm[q + 0x100:q + 0x200], 'big')).public_key()
        try: key2.verify(H[0x100:0x200], H[0x200:0x400], padding.PSS(padding.MGF1(hashes.SHA256()), 32), hashes.SHA256()); print('     the signature holds')
        except Exception as e: ok(False, name + ': signature ' + type(e).__name__)
for x, title, d in metas:
    t, v, kd, _, eh, cc, mc = struct.unpack_from('<QIBBHHH', d); ok(t == title and '%016x' % t in x, x + ': title'); print(x, 'kind %#x version %d' % (kd, v), 'more', d[32:32 + eh].hex())
    for i in range(cc): r = d[32 + eh + 56 * i:32 + eh + 56 * i + 56]; s = seen.get(r[:32]); ok(s and r[32:48] == r[:16] and int.from_bytes(r[48:54], 'little') == s[1], x + ': a content'); ok(s and {1: 'program', 3: 'control', 2: 'data'}[r[54]] == s[0], x + ': kind of a content')
    ok(len(d) == 32 + eh + 56 * cc + 32, x + ': length')
print('ALL RIGHT' if not bad else 'WRONG: %d: %s' % (len(bad), bad[:12])); sys.exit(bool(bad))
