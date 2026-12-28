"""collect_rust.py: the licence texts of the Rust libraries that end up in the programs, into "Rust libraries.txt". Run it when Cargo.lock changes."""
import json, os, subprocess
MIT = """Copyright (c) %s

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE."""
here = os.path.dirname(os.path.abspath(__file__))
m = json.loads(subprocess.run(['cargo', 'metadata', '--format-version', '1', '--locked', '--filter-platform', 'x86_64-pc-windows-msvc'], capture_output=True, cwd=here, check=True).stdout)
packages = {p['id']: p for p in m['packages']}
nodes = {n['id']: n for n in m['resolve']['nodes']}
todo, used = list(m['workspace_members']), set()
while todo:  # what is linked in: not what only builds
    i = todo.pop()
    if i in used or any('proc-macro' in t['kind'] for t in packages[i]['targets']):
        continue
    used.add(i)
    todo += [d['pkg'] for d in nodes[i]['deps'] if any(k['kind'] is None for k in d['dep_kinds'])]
texts = {}
for i in used - set(m['workspace_members']):
    p = packages[i]
    d = os.path.dirname(p['manifest_path'])
    names = sorted(n for n in os.listdir(d) if n.lower().startswith(('license', 'licence', 'copying', 'unlicense')) and 'apache' not in n.lower() and os.path.isfile(os.path.join(d, n)))
    assert 'MIT' in p['license'], p['license']
    t = '\n'.join(open(os.path.join(d, n), encoding='utf-8').read().strip().replace('\r\n', '\n') for n in names)
    if not names:  # the library names its licence but carries no text of it
        t = MIT % (', '.join(a.split(' <')[0] for a in p['authors']) or 'the authors of ' + p['name'])
    texts.setdefault(t, []).append('%s %s (%s)' % (p['name'], p['version'], p['license']))
out = ['The Rust libraries in 0x1A-P3R.exe and p3r-cli.exe. Where a library offers a choice of licences, it is used under the MIT licence.']
for t, n in sorted(texts.items(), key=lambda x: sorted(x[1])):
    out.append('=' * 78 + '\n' + '\n'.join(sorted(n)) + '\n' + '=' * 78 + '\n\n' + t)
open(os.path.join(here, 'Rust libraries.txt'), 'w', encoding='utf-8', newline='\n').write('\n\n'.join(out) + '\n')
print(len(used) - len(m['workspace_members']), 'libraries,', len(texts), 'texts')
