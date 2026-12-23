"""Cuts the pieces listed in extend.txt out of the level maps.  usage: extend.py game.pkl extend.txt extend.h"""
import pickle, struct, sys
g = pickle.load(open(sys.argv[1], 'rb')); img = bytes(g['img']); lab = g['labels']; sym = g['syms']
w = lambda a: struct.unpack('>H', img[a:a + 2])[0]
def blocks(name):                       # run-length packed columns of block numbers
    a = lab['map_blockmap_' + name]; H = sym['map_blockmap_%s_height' % name]; cols = []
    for x in range(sym['map_blockmap_%s_width' % name]):
        c = []
        while len(c) < H: v = w(a); a += 2; c += [v & 0x1fff] * ((v >> 13) + 1)
        cols.append(c)
    return cols
cache = {}; out = open(sys.argv[3], 'w'); rows = []
out.write('/* made by tools/extend.py */\n')
for l in open(sys.argv[2]):
    l = l.split('#')[0].split()
    if not l: continue
    dst, src = l[:2]; dx, dy, x0, x1, y0, y1 = map(int, l[2:]); b = cache.setdefault(src, blocks(src)); t = []
    for y in range(y0 + dy, y1 + dy + 1):
        for x in range(x0 + dx, x1 + dx + 1): t.append(w(lab['map_blocks_l1'] + b[x >> 2][y >> 2] * 32 + ((y & 3) * 4 + (x & 3)) * 2) & 0x9fff)
    out.write('static const u16 ext_%d[]={%s};\n' % (len(rows), ','.join(map(hex, t))))
    rows.append('{0x%x,%d,%d,%d,%d,ext_%d}' % (lab['map_blockmap_' + dst], x0, y0, x1 - x0 + 1, y1 - y0 + 1, len(rows)))
out.write('static const struct { u32 map; short x, y, w, h; const u16 *t; } ext_piece[]={%s};\n#define EXT_N %d\n' % (','.join(rows), len(rows)))
