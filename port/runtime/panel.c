/* The bottom screen: title and controls in the game's own fonts, white with a black outline. */
#include "tw68k.h"
#include "game_funcs.h"
static u16 *out;
static void block(int x, int y, int w, int h, u16 c) {
    for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) if (i >= 0 && j >= 0 && i < PANEL_W && j < PANEL_H) {
        int m = 0; for (int k = 0; k < 3; k++) m |= (i >> k & 1) << (2 * k) | (j >> k & 1) << (2 * k + 1);
        out[((j >> 3) * 64 + (i >> 3)) * 64 + m] = c; }
}
/* font: 8x8 tiles from the space character on. c < 0: only measure. s: size of a font pixel, in half pixels; grow: outline around it */
static int text(u32 font, int x, int y, int s, int grow, int c, const char *t) {
    for (; *t; t++) {
        const u8 *g = tw_rom + font + (*t - 32) * 32; int lo = 8, hi = -1;
        for (int j = 0; j < 8; j++) { u32 r = be32(g + j * 4); for (int i = 0; i < 8; i++) if (r >> (28 - i * 4) & 15) { if (i < lo) lo = i; if (i > hi) hi = i; } }
        if (hi < 0) { x += 2 * s; continue; }
        if (c >= 0) for (int j = 0; j < 8; j++) { u32 r = be32(g + j * 4); for (int i = lo; i <= hi; i++) if (r >> (28 - i * 4) & 15) {
            int a = (i - lo) * s / 2, b = j * s / 2; block(x + a - grow, y + b - grow, (i - lo + 1) * s / 2 - a + 2 * grow, (j + 1) * s / 2 - b + 2 * grow, (u16)c); } }
        x += (hi - lo + 2) * s / 2;
    }
    return x;
}
void panel_draw(u16 *tex) {
    static const char *const head[] = { "Big Evil Corporation", "(c) 2018, GPLv3", "Unofficial 3DS port" };
    static const char *const key[][2] = { { "D-Pad/Circle", "move" }, { "B", "jump" }, { "A", "colour power" }, { "X / Y", "interact" },
        { "START", "pause (A: save)" }, { "L+R+START", "reset" }, { "L+R+SELECT", "quit" } };
    const u32 big = SYM_tiles_twfontb, plain = SYM_tiles_sansfont;
    out = tex;
    for (int p = 0; p < 2; p++) {               /* all outlines first, so that none covers a letter */
        int g = p ? 0 : 2, c = p ? 0xeee8 : 0x0008, y = 5;
        text(big, (PANEL_W - text(big, 0, 0, 6, 0, -1, "TANGLEWOOD")) / 2, y, 6, g, c, "TANGLEWOOD");
        for (int i = 0; i < 3; i++) text(plain, (PANEL_W - text(plain, 0, 0, 3, 0, -1, head[i])) / 2, 38 + i * 17, 3, g, c, head[i]);
        y = 112; g /= 2;                        /* the controls: small, in a block in the middle */
        for (int i = 0; i < 7; i++, y += 16) { text(plain, 60, y, 2, g, c, key[i][0]); int w = text(plain, 0, 0, 2, 0, -1, key[i][1]); text(plain, PANEL_W - 60 - w, y, 2, g, c, key[i][1]); }
    }
}
u32 panel_color(void) {                         /* fades to vdp_common within about 12 frames; shown at half brightness */
    static int now[3]; u32 r = 0;
    for (int k = 0; k < 3; k++) { int d = (int)(vdp_common >> (8 * k) & 255) - now[k]; now[k] += d > 0 ? (d + 3) / 4 : -((3 - d) / 4); r |= (u32)(now[k] / 2) << (8 * k); }
    return r;
}
