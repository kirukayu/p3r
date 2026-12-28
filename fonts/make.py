"""The window's fonts: five cuts of Martian Grotesk (Evil Martians, SIL Open Font License 1.1) cut from its variable file, only the signs the window needs.
make.py <MartianGrotesk-VF.ttf>   needs fontTools"""
import sys
from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont

SIGNS = ''.join(map(chr, range(0x20, 0x7F))) + ''.join(map(chr, range(0x410, 0x450))) + 'ЁёІіЇїЄєҐґÈèÉé«»“”„’–—…·•№%°×→\u00a0\u2009'
WEIGHTS = {'Text': 420, 'Strong': 540, 'Count': 420, 'Thin': 190, 'Fog': 900}
TIGHT = {'Thin': 18, 'Fog': 20}  # thousandths of an em between letters
WORD = 'P3R'  # what the fog stands in; its first and last letter have no air beside them


def main():
    for name, weight in WEIGHTS.items():
        f = instantiateVariableFont(TTFont(sys.argv[1]), {'wght': weight, 'wdth': 100})
        # a space no pair of letters may squeeze
        order = f.getGlyphOrder() + ['gap']
        f['glyf']['gap'], f['hmtx']['gap'] = f['glyf']['space'], f['hmtx']['space']
        f.setGlyphOrder(order)
        for t in f['cmap'].tables:
            for c in (0x20, 0xA0):
                if c in t.cmap:
                    t.cmap[c] = 'gap'
        o = subset.Options()
        o.layout_features = ['kern', 'case', 'ccmp', 'locl', 'liga', 'mark'] if name != 'Count' else []
        o.name_IDs = ['*']
        o.notdef_outline = True
        o.hinting = False
        s = subset.Subsetter(o)
        s.populate(text=WORD if name == 'Fog' else SIGNS)
        s.subset(f)
        have = f.getBestCmap()
        lack = [c for c in (WORD if name == 'Fog' else SIGNS) if ord(c) not in have]
        if name not in ('Text', 'Fog'):  # figures of one width: counters that do not tremble
            figures = [have[ord(c)] for c in '0123456789']
            w = max(f['hmtx'][g][0] for g in figures)
            for g in figures:
                old, left = f['hmtx'][g]
                shift = (w - old) // 2
                f['glyf'][g].coordinates.translate((shift, 0))
                f['glyf'][g].recalcBounds(f['glyf'])
                f['hmtx'][g] = (w, left + shift)
        by = round(TIGHT.get(name, 0) * f['head'].unitsPerEm / 1000)
        if by:
            for g, (w, left) in list(f['hmtx'].metrics.items()):
                f['hmtx'][g] = (max(0, w - by), left)
        if name == 'Fog':
            a, z = have[ord(WORD[0])], have[ord(WORD[-1])]
            w, left = f['hmtx'][a]
            f['glyf'][a].coordinates.translate((-left, 0))
            f['glyf'][a].recalcBounds(f['glyf'])
            f['hmtx'][a] = (w - left, 0)
            w, left = f['hmtx'][z]
            f['hmtx'][z] = (f['glyf'][z].xMax - f['glyf'][z].xMin + left, left)
        family = f'0x1A {name}'
        for n in list(f['name'].names):
            if n.nameID in (1, 3, 4, 6, 16, 17, 21, 22, 25):
                f['name'].removeNames(nameID=n.nameID)
        for i, v in ((1, family), (2, 'Regular'), (3, f'Martian Grotesk 1.100 {name}'), (4, family), (6, family.replace(' ', ''))):
            f['name'].setName(v, i, 3, 1, 0x409)
        f['OS/2'].usWeightClass, f['OS/2'].fsSelection, f['head'].macStyle = 400, 0x40, 0
        f['head'].created = f['head'].modified = 3786912000
        f.recalcTimestamp = False
        f.save(f'{name}.ttf')
        print(name, weight, len(have), 'signs, missing', lack)


main()
