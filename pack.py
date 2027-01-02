"""pack.py: the archive for Linux or macOS, whichever this runs on (Windows: pack.ps1). Everything has to be built already (build.sh --all)."""
import gzip, hashlib, os, shutil, sys, tarfile

here = os.path.dirname(os.path.abspath(__file__))
os.chdir(here)
name = '0x1A-P3R-' + ('macos' if sys.platform == 'darwin' else 'linux')
to = os.path.join('out', name)


def sha(p):
    with open(p, 'rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


# the locked headers in port/seals.txt fit one runtime only
seals = open('port/seals.txt').read()
for n in ('runtime.nso', 'runtime.npdm'):
    if '# %s %s' % (n, sha('port/' + n)) not in seals:
        sys.exit('port/seals.txt was made for another %s than this one' % n)
shutil.rmtree('out', ignore_errors=True)
os.makedirs(to + '/bin')
programs = ['p3r-cli', 'bin/translate', 'bin/uam']
for p in programs:
    shutil.copyfile('bin/' + os.path.basename(p), to + '/' + p)
shutil.copytree('port', to + '/port')
shutil.copytree('licences', to + '/licences')
shutil.copyfile('LICENSE', to + '/licences/0x1A-P3R (GPL-2.0).txt')
shutil.copyfile('docs/README.unix.txt', to + '/README.txt')
if sys.platform == 'darwin':  # a terminal by a double click
    programs.append('0x1A P3R.command')
    with open(to + '/0x1A P3R.command', 'w') as f:
        f.write('#!/bin/sh\ncd "$(dirname "$0")" && exec ./p3r-cli\n')

# the archive: names in order, one date and no owner for all, so that the same files give the same archive
archive = to + '.tar.gz'
files = sorted(os.path.relpath(os.path.join(d, f), 'out') for d, _, fs in os.walk(to) for f in fs)
with open(archive, 'wb') as raw, gzip.GzipFile('', 'wb', 9, raw, 0) as z, tarfile.open(fileobj=z, mode='w', format=tarfile.GNU_FORMAT) as t:
    for f in files:
        i = tarfile.TarInfo(f)
        i.size, i.mtime = os.path.getsize('out/' + f), 1767225600
        i.mode = 0o755 if f[len(name) + 1:] in programs else 0o644
        with open('out/' + f, 'rb') as b:
            t.addfile(i, b)
sums = ''.join('%s  %s\n' % (sha('out/' + f), f) for f in [name + '.tar.gz'] + ['%s/%s' % (name, p) for p in programs])
with open('out/SHA256SUMS-%s.txt' % name.rsplit('-', 1)[1], 'w') as f:
    f.write(sums)
print(sums + '%.1f MB' % (os.path.getsize(archive) / 1e6))
