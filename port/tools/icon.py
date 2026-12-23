"""Makes the 48x48 icon from the game's own sprite of the player.
usage: icon.py game.pkl out.png SHEET_FRAME X Y SIZE     (a SIZE x SIZE square of the frame at X,Y, enlarged)"""
import pickle, struct, sys, zlib
g = pickle.load(open(sys.argv[1], 'rb')); img = bytes(g['img']); lab = g['labels']
w = lambda a: struct.unpack('>H', img[a:a + 2])[0]; l = lambda a: struct.unpack('>I', img[a:a + 4])[0]
def frame(name):                        # -> {(x, y): colour index}
    h = lab['actor_nymn_sheet_%s_header' % name]; n, art, dim, pos = w(h + 2), l(h + 4), l(h + 8), l(h + 12); px = {}
    for s in range(n):
        d = img[dim + s]; cw, ch = (d >> 2 & 3) + 1, (d & 3) + 1; x0, y0 = w(pos + s * 8), w(pos + s * 8 + 2)
        for c in range(cw):
            for r in range(ch):
                for y in range(8):
                    v = l(art + y * 4)
                    for x in range(8):
                        k = v >> (28 - 4 * x) & 15
                        if k: px.setdefault((x0 + c * 8 + x, y0 + r * 8 + y), k)
                art += 32
    return px
def colour(k): v = w(lab['pal_nymn_red'] + k * 2); return tuple((v >> s & 14) * 255 // 14 for s in (0, 4, 8))
def png(path, rows):
    c = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
    raw = b''.join(b'\0' + bytes(v for p in r for v in p) for r in rows)
    open(path, 'wb').write(b'\x89PNG\r\n\x1a\n' + c(b'IHDR', struct.pack('>IIBBBBB', len(rows[0]), len(rows), 8, 2, 0, 0, 0)) + c(b'IDAT', zlib.compress(raw, 9)) + c(b'IEND', b''))
if __name__ == '__main__':
    px = frame(sys.argv[3]); x0, y0, n = map(int, sys.argv[4:7]); N = 48; rows = []
    for y in range(N):
        t = y / (N - 1); bg = (int(24 + 20 * t), int(120 + 60 * t), int(110 + 50 * t))        # the teal of world 1's forest
        rows.append([colour(px[p]) if (p := (x0 + x * n // N, y0 + y * n // N)) in px else bg for x in range(N)])
    png(sys.argv[2], rows)
