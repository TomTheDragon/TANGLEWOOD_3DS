/* Draws the picture line by line without a GPU, for the Linux host. Included by vdp.c. */
u16 vdp_frame[2][VDP_H][VDP_W]; static u16 pal565[128];
/* ---- drawing ---- line buffers hold palette index | 0x40 for priority */
#define PAD 16              /* >= VDP_MAXDEPTH + 7 */
/* Pixels are handled four at a time: one byte each, first pixel in the lowest byte. */
static inline u32 spread(u32 v) { v = (v | v << 8) & 0x00ff00ff; return (v | v << 4) & 0x0f0f0f0f; }     /* 4 nibbles -> 4 bytes */
static inline u32 opaque(u32 v) { return ((v & 0x0f0f0f0f) + 0x0f0f0f0f) & 0x10101010; }                 /* 0x10 where a pixel is set */
static inline u32 rd4(const u8 *p) { u32 v; memcpy(&v, p, 4); return v; }
static inline void wr4(u8 *p, u32 v) { memcpy(p, &v, 4); }
static inline void tile_row(u8 *d, u32 nt, int fy) {
    u32 row = be32(vram + (((nt & 0x7ff) << 5) + (u32)((nt & 0x1000 ? 7 - fy : fy) << 2)));
    if (!row) { wr4(d, 0); wr4(d + 4, 0); return; }
    u32 at = (nt >> 13 & 3) << 4 | (nt >> 9 & 0x40), a, b;
    if (nt & 0x800) { a = spread(row & 0xffff); b = spread(row >> 16); }
    else { a = __builtin_bswap32(spread(row >> 16)); b = __builtin_bswap32(spread(row & 0xffff)); }
    wr4(d, a | (opaque(a) >> 4) * at); wr4(d + 4, b | (opaque(b) >> 4) * at);
}
static void plane(u8 *buf, int y, int b) {      /* fills screen x -8..VDP_W+7 */
    if (y < own_top(b)) { memset(buf, 0, VDP_W + PAD * 2 + 8); return; }
    static const u8 dim[4] = { 32, 64, 64, 128 };
    int w = dim[reg[16] & 3], h = b || !vdp_wide ? dim[reg[16] >> 4 & 3] : 64;
    u32 nt = b ? (u32)(reg[4] & 7) << 13 : PLANE_A, hs = (u32)(reg[13] & 0x3f) << 10;
    int hm = reg[11] & 3, hl = hm == 3 ? y : hm == 2 ? y & ~7 : 0;
    int sx = be16(vram + ((hs + (u32)hl * 4 + (b ? 2 : 0)) & 0xffff)) & 0x3ff;
    int x0 = (-sx - 8 - (vdp_wide ? 0 : NARROW_X)) & (w * 8 - 1), fx = x0 & 7, col = x0 >> 3;
    for (int i = 0; i <= VDP_W / 8 + 2; i++) {
        int c = reg[11] & 4 ? (i > 39 ? 39 : i) & ~1 : 0, vy = (y - (vdp_wide ? 0 : NARROW_Y) + (vsram[c + b] & 0x3ff)) & (h * 8 - 1);
        tile_row(buf + PAD - 8 + i * 8 - fx, be16(vram + wrap(nt + (u32)(((vy >> 3) * w + col) * 2))), vy & 7);
        col = (col + 1) & (w - 1);
    }
}
/* Screens made for 320 pixels: put the pieces from extend.txt behind the plane's own picture. */
static void extend(u8 *buf, int y, int b) {
    u8 t[8]; u32 add = (u32)(ram_r16(SYM_vram_addr_leveltiles) >> 5) + (SYM_PaletteId_World0 << 13);
    for (int k = EXT_N - 1; k >= 0; k--) {              /* front to back: fill only what is still empty */
        int r = ((y - NARROW_Y) >> 3) - ext_piece[k].y;
        if (ext_piece[k].map != ext_map[b] || r < 0 || r >= ext_piece[k].h) continue;
        u8 *d = buf + PAD + NARROW_X + ext_piece[k].x * 8; const u16 *s = ext_piece[k].t + r * ext_piece[k].w;
        for (int i = 0; i < ext_piece[k].w; i++, d += 8) {
            u32 p = rd4(d), q = rd4(d + 4), m = opaque(p) >> 4, n = opaque(q) >> 4;
            if ((m & n) == 0x01010101) continue;
            tile_row(t, s[i] + add, y & 7); m = (m << 8) - m; n = (n << 8) - n;
            wr4(d, p | (rd4(t) & ~m)); wr4(d + 4, q | (rd4(t + 4) & ~n));
        }
    }
}
#define LINESPR 32
static u8 spr_line[VDP_H][LINESPR], spr_cnt[VDP_H];
static void bucket_sprites(void) {
    const u8 *t = vram + ((u32)(reg[5] & 0x7f) << 9 & 0xfc00); int n = 0;
    memset(spr_cnt, 0, sizeof spr_cnt);
    for (int k = 0; k < MAXSPR; k++) {
        const u8 *s = t + n * 8; int y = (be16(s) & 0x3ff) - 128 + (vdp_wide ? 0 : NARROW_Y), h = ((s[2] & 3) + 1) * 8;
        for (int l = y < 0 ? 0 : y; l < y + h && l < VDP_H; l++) if (spr_cnt[l] < LINESPR) spr_line[l][spr_cnt[l]++] = (u8)n;
        n = s[3] & 0x7f; if (!n) break;
    }
}
/* winning sprite pixels of a line for one eye */
static void sprites(u8 *sb, int y, int eye) {
    const u8 *t = spr_table(); memset(sb, 0, VDP_W);
    for (int k = 0; k < spr_cnt[y]; k++) {
        const u8 *s = t + spr_line[y][k] * 8; int x = vdp_wide ? (s16)be16(s + 6) : be16(s + 6) & 0x1ff, a = be16(s + 4);
        int w = (s[2] >> 2 & 3) + 1, h = (s[2] & 3) + 1, sy = y + 128 - (vdp_wide ? 0 : NARROW_Y) - (be16(s) & 0x3ff);
        if (!x) { if (k) break; continue; }     /* x=0 masks the sprites behind it */
        x += (vdp_wide ? 0 : NARROW_X) - 128 + (front_sprite(spr_line[y][k], a) ? gfx_shift(GFX_FRONT, eye) : 0);
        if (a & 0x1000) sy = h * 8 - 1 - sy;
        for (int c = 0; c < w; c++) {
            u32 tn = (u32)(a & 0x7ff) + (u32)((a & 0x800 ? w - 1 - c : c) * h + (sy >> 3));
            u8 r[8]; tile_row(r, (tn & 0x7ff) | (a & 0xe800), sy & 7);
            for (int i = 0; i < 8; i++) { int p = x + c * 8 + i; if (p >= 0 && p < VDP_W && !(sb[p] & 15)) sb[p] = r[i]; }     /* first sprite wins */
        }
    }
}
/* letters on plane A move from buf to txt */
static void split(u8 *buf, u8 *txt, int y) {
    memset(txt, 0, VDP_W + PAD * 2 + 8);
    static const u8 dim[4] = { 32, 64, 64, 128 };
    int h = vdp_wide ? 64 : dim[reg[16] >> 4 & 3], hm = reg[11] & 3, hl = hm == 3 ? y : hm == 2 ? y & ~7 : 0;
    int sx = be16(vram + ((u32)(reg[13] & 0x3f) << 10) + hl * 4) & 0x3ff, r = ((y - (vdp_wide ? 0 : NARROW_Y) + (vsram[0] & 0x3ff)) & (h * 8 - 1)) >> 3;
    if (y < own_top(0)) return;
    for (int x = -8, last = -1, l = 0; x < VDP_W + 8; x++) {
        int c = ((x - sx - (vdp_wide ? 0 : NARROW_X)) & 511) >> 3;
        if (c != last) { last = c; l = letter(be16(vram + PLANE_A + (r * 64 + c) * 2)); }
        if (l) { txt[PAD + x] = buf[PAD + x]; buf[PAD + x] = 0; }
    }
}
static void compose(u16 *o, const u8 *bg, const u8 *fg, const u8 *txt, const u8 *sp, int eye) {
    int db = gfx_shift(GFX_BEHIND, eye), dt = gfx_shift(GFX_FRONT, eye);
    for (int x = 0; x < VDP_W; x++) {
        u8 b = bg[PAD + x - db], a = fg[PAD + x], t = txt[PAD + x - dt], p = b;
        if (a & 15) p = a;
        if (sp[x] & 15) p = sp[x];
        if (b & 15 && b & 0x40) p = b;
        if (a & 15 && a & 0x40) p = a;
        if (t & 15) p = t;
        if (sp[x] & 15 && sp[x] & 0x40) p = sp[x];
        o[x] = pal565[p & 0x7f];
    }
}
static void soft_begin(void) { if (!vdp_skip) bucket_sprites(); }
static void soft_line(int y) {
    static u8 fg[VDP_W + PAD * 2 + 8], bg[VDP_W + PAD * 2 + 8], txt[VDP_W + PAD * 2 + 8], sp[VDP_W];
    if (vdp_skip) return;
    for (int i = 0; i < 64; i++) { u32 v = cram[i], b = v >> 9 & 7, g = v >> 5 & 7, r = v >> 1 & 7;
        pal565[i] = pal565[i + 64] = (u16)((r << 2 | r >> 1) << 11 | (g << 3 | g) << 5 | (b << 2 | b >> 1)); }
    u16 back = pal565[reg[7] & 63]; pal565[0] = pal565[64] = back;       /* transparent everywhere: backdrop */
    if (reg[1] & 0x40) {
        plane(bg, y, 1); plane(fg, y, 0); split(fg, txt, y);
        if (!vdp_wide) { if (ext_map[0]) extend(fg, y, 0); if (ext_map[1]) extend(bg, y, 1); }
        for (int e = 0; e <= (vdp_depth > 0); e++) { sprites(sp, y, e); compose(vdp_frame[e][y], bg, fg, txt, sp, e); }
    } else for (int x = 0; x < VDP_W; x++) vdp_frame[0][y][x] = vdp_frame[1][y][x] = back;
    if (vdp_box) for (int e = 0; e < 2; e++) for (int x = 0; x < NARROW_X; x++) vdp_frame[e][y][x] = vdp_frame[e][y][VDP_W - 1 - x] = 0;     /* 4:3 */
}
