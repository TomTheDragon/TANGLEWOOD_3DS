/* Mega Drive VDP: the subset the game uses (V28, no window, no shadow/highlight),
   widened to 400x240 pixels, with plane B as a separate layer for the 3D effect.
   This file keeps the chip's memory and turns it into textures and a list of rectangles (gfx_*), which
   ctr/main.c gives to the GPU. vdp_soft.c draws the same picture pixel by pixel, as a reference for tests.
   Plane A lives behind the 64 KB of video memory, at PLANE_A, and has 64 rows during levels. */
#include "tw68k.h"
#include "game_funcs.h"
#include "extend.h"

#define PLANE_A 0x10000
static u8 vram[PLANE_A + 0x2000 + 4], reg[32];
static u16 cram[64], vsram[40];
static u32 addr; static u8 code, pending, fill;
int vdp_skip, vdp_depth, vdp_wide, vdp_box = 1;
static u32 ext_map[2];             /* map shown on plane A/B that extend.txt may continue */
static inline u32 wrap(u32 a) { return a & PLANE_A ? PLANE_A | (a & 0x1fff) : a & 0xffff; }

/* what changed since the textures were last brought up to date */
static u8 pat_dirty[0x800], pat_any, map_dirty[2], cram_dirty = 1;
static inline void touch(u32 a) {
    if (a & PLANE_A) map_dirty[0] = 1;
    else { pat_dirty[a >> 5] = 1; pat_any = 1; if (a >> 13 == (reg[4] & 7u)) map_dirty[1] = 1; }
}
static void touch_range(u32 a, u32 n) { for (u32 e = a + n; a < e; a = (a | 31) + 1) touch(wrap(a)); }

static void mem_write(u16 v) {
    switch (code & 0xf) {
    case 1: if (addr & 1) v = (u16)(v << 8 | v >> 8); pb16(vram + (addr & ~1u), v); touch(addr); break;
    case 3: cram[addr >> 1 & 63] = v; cram_dirty = 1; break;
    case 5: if ((addr >> 1 & 63) < 40) vsram[addr >> 1 & 63] = v; break;
    }
    addr = wrap(addr + reg[15]);
}
static void front_latch(void); static const u8 *spr_table(void);
static void dma_68k(void) {
    u32 len = reg[19] | reg[20] << 8, src = (reg[21] | reg[22] << 8 | (reg[23] & 0x7f) << 16) << 1;
    if (!len) len = 0x10000;
    const u8 *base = src >= 0xE00000 ? tw_ram : src < ROM_SIZE ? tw_rom : 0;
    u32 mask = src >= 0xE00000 ? 0xffff : ROM_SIZE - 1;
    if (!base) return;
    src &= mask;
    if ((code & 0xf) == 1 && reg[15] == 2 && !(addr & 1) && src + len * 2 <= mask + 1 && addr + len * 2 <= 0x10000) {
        if (addr <= (u32)(spr_table() - vram) && addr + len * 2 > (u32)(spr_table() - vram)) front_latch();
        memcpy(vram + addr, base + src, len * 2); touch_range(addr, len * 2); addr = (addr + len * 2) & 0xffff; return;
    }
    while (len--) { mem_write(be16(base + src)); src = (src + 2) & mask; }
}
void vdp_write_ctrl(u16 v) {
    if (!pending && (v & 0xc000) == 0x8000) { int r = v >> 8 & 31; if (r < 24) reg[r] = (u8)v; return; }
    if (!pending) { addr = (addr & 0x1c000) | (v & 0x3fff); code = (u8)((code & 0x3c) | v >> 14); pending = 1; return; }
    pending = 0; addr = wrap((addr & 0x3fff) | (u32)(v & 7) << 14); code = (u8)((code & 3) | (v >> 2 & 0x3c));
    if ((code & 0x20) && (reg[1] & 0x10)) {
        if (!(reg[23] & 0x80)) dma_68k();
        else if ((reg[23] & 0xc0) == 0x80) fill = 1;
        else {                                          /* VRAM copy */
            u32 len = reg[19] | reg[20] << 8, src = reg[21] | reg[22] << 8; if (!len) len = 0x10000;
            while (len--) { vram[addr] = vram[src++ & 0xffff]; touch(addr); addr = wrap(addr + reg[15]); }
        }
    }
}
void vdp_write_data(u16 v) {
    pending = 0;
    if (fill) {
        u32 len = reg[19] | reg[20] << 8; if (!len) len = 0x10000;
        fill = 0;
        if ((code & 0xf) == 1) while (len--) { vram[addr ^ 1] = (u8)(v >> 8); touch(addr); addr = wrap(addr + reg[15]); }
        else while (len--) mem_write(v);
        return;
    }
    mem_write(v);
}
u16 vdp_read_data(void) {
    u16 v = 0; pending = 0;
    switch (code & 0xf) {
    case 0: v = be16(vram + (addr & ~1u)); break;
    case 8: v = cram[addr >> 1 & 63]; break;
    case 4: v = (addr >> 1 & 63) < 40 ? vsram[addr >> 1 & 63] : 0; break;
    }
    addr = wrap(addr + reg[15]); return v;
}
static u16 status_t;
u16 vdp_read_status(void) { pending = 0; status_t ^= 8; return 0x3400 | status_t; }

/* testing: plane A name table entry at a plane tile position, and its scroll */
u16 vdp_plane_a(int tx, int ty) { return be16(vram + PLANE_A + ((ty & 63) * 64 + (tx & 63)) * 2); }
int vdp_scroll_a(void) { return -be16(vram + ((u32)(reg[13] & 0x3f) << 10)) & 0x3ff; }
/* called where the game clears plane A, and where it loads a whole map to plane A (0) or B (1) */
void vdp_clear_a(void) { memset(vram + PLANE_A, 0, 0x2000); map_dirty[0] = 1; ext_map[0] = 0; }
void vdp_map_loaded(int b, u32 map) { ext_map[b] = map; }
int vdp_vscroll_a(void) { return vsram[0] & 0x1ff; }
int vdp_on(void) { return reg[1] & 0x40; }

#define NARROW_X 40         /* where a 320x224 screen starts */
#define NARROW_Y 8
#define MAXSPR 128          /* the console stops at 80, and at 20 on one line */

/* ---- textures ---- 512x512, RGBA4444 in the GPU's order: 8x8 tiles of 64 pixels, zigzag inside a tile.
   Alpha 0: transparent, 8: opaque, 15: opaque with priority. 4: priority, and not drawn at screen depth (text). A colour level 0..7 is stored as 0..14. */
u16 *gfx_tex[GFX_TEXTURES]; gfx_quad gfx_quads[GFX_MAXQUADS]; gfx_op gfx_ops[GFX_MAXOPS]; int gfx_nquads, gfx_nops;
static u16 lut[12][16], cram_seen[64], colmask[0x800];       /* colmask: which colours a tile uses */
static u8 pal_ver[4], spr_hi; static int spr_next;
static u8 cm_ok[0x800], used[0x800];                        /* used: tile is on plane A or B */
static u16 cell[2][64 * 64]; static u8 stale[2][64 * 64], hi_any[2], pal_used, ext_stale[2]; static u16 ext_add;
static inline u16 *tile_at(int tex, int cx, int cy) { return gfx_tex[tex] + (cy * 64 + cx) * 64; }
static void decode_as(u16 *d, u32 nt, int over, const u16 *l) {              /* over: keep what is there where this tile is transparent */
    static const u8 mx[8] = { 0, 1, 4, 5, 16, 17, 20, 21 };
    const u8 *s = vram + ((nt & 0x7ff) << 5);
    for (int y = 0; y < 8; y++) {
        u32 row = be32(s + ((nt & 0x1000 ? 7 - y : y) << 2)); u16 *e = d + mx[y] * 2;
        if (over) { for (int x = 0; x < 8; x++) { u32 c = row >> (nt & 0x800 ? x * 4 : 28 - x * 4) & 15; if (c) e[mx[x]] = l[c]; } continue; }
        if (!row) { e[0] = e[1] = e[4] = e[5] = e[16] = e[17] = e[20] = e[21] = 0; continue; }
        if (nt & 0x800) { e[0] = l[row & 15]; e[1] = l[row >> 4 & 15]; e[4] = l[row >> 8 & 15]; e[5] = l[row >> 12 & 15];
            e[16] = l[row >> 16 & 15]; e[17] = l[row >> 20 & 15]; e[20] = l[row >> 24 & 15]; e[21] = l[row >> 28]; }
        else { e[21] = l[row & 15]; e[20] = l[row >> 4 & 15]; e[17] = l[row >> 8 & 15]; e[16] = l[row >> 12 & 15];
            e[5] = l[row >> 16 & 15]; e[4] = l[row >> 20 & 15]; e[1] = l[row >> 24 & 15]; e[0] = l[row >> 28]; }
    }
}
static void decode(u16 *d, u32 nt, int over) { decode_as(d, nt, over, lut[nt >> 13 & 7]); }
static u32 colours(u32 t) {
    if (!cm_ok[t]) { u32 m = 0; const u8 *s = vram + (t << 5); for (int i = 0; i < 32; i++) m |= 1u << (s[i] >> 4) | 1u << (s[i] & 15); colmask[t] = (u16)m; cm_ok[t] = 1; }
    return colmask[t];
}
/* The pieces from extend.txt, which continue screens made for 320 pixels; the last piece is in front */
static void ext_update(int b) {
    memset(gfx_tex[GFX_EXT_A + b], 0, 64 * 30 * 128);           /* as on screen: 16 pixels further right, from row -1 on */
    for (int k = 0; k < EXT_N; k++) if (ext_piece[k].map == ext_map[b]) {
        const u16 *s = ext_piece[k].t;
        for (int j = 0; j < ext_piece[k].h; j++) for (int i = 0; i < ext_piece[k].w; i++, s++) {
            int cx = 7 + ext_piece[k].x + i, cy = NARROW_Y / 8 + ext_piece[k].y + j;
            if (cx >= 0 && cx < 64 && cy >= 0 && cy < 30) decode(tile_at(GFX_EXT_A + b, cx, cy), *s + (u32)ext_add, 1);
        }
    }
    ext_stale[b] = 0;
}
/* Row -1 of a plane is its last row, wrapped around. Where extend.txt has the real artwork for it, leave that out. */
static int own_top(int b) {
    if (!vdp_wide) for (int k = 0; k < EXT_N; k++) if (ext_piece[k].map == ext_map[b] && ext_piece[k].y < 0) return NARROW_Y;
    return 0;
}
static int ext_uses_dirty(int b) {
    for (int k = 0; k < EXT_N; k++) if (ext_piece[k].map == ext_map[b]) for (int i = 0, n = ext_piece[k].w * ext_piece[k].h; i < n; i++)
        if (pat_dirty[(ext_piece[k].t[i] + ext_add) & 0x7ff]) return 1;
    return 0;
}
/* ---- what moves out of the screen ---- text, the logo on the title screen, and falling leaves, the demon as a ball of light,
   rain and lightning while they are drawn above the player. Everything else stays at screen depth.
   Text is recognised by its artwork: tiles that are letters of one of the game's fonts. */
static u32 art[4096]; static u8 is_text[MAXSPR];
static u32 art_hash(const u8 *s) { u32 h = 2166136261u, any = 0; for (int i = 0; i < 8; i++) { u32 v = be32(s + i * 4); any |= v; h = (h ^ v) * 16777619u; h ^= h >> 15; } return any ? h | 2 : 0; }
static void art_add(u32 rom, int n, u32 logo) {
    for (; n--; rom += 32) { u32 h = art_hash(tw_rom + rom); if (!h) continue; h = (h & ~1u) | logo;
        u32 i = h >> 8 & 4095; while (art[i] && (art[i] ^ h) >> 1) i = (i + 1) & 4095; if (!art[i]) art[i] = h; }
}
static int art_kind(u32 t) {            /* 0: something else, 1: letter, 2: piece of the logo, 3: empty */
    u32 h = art_hash(vram + ((t & 0x7ff) << 5)); if (!h) return 3;
    for (u32 i = h >> 8 & 4095; art[i]; i = (i + 1) & 4095) if (!((art[i] ^ h) >> 1)) return 1 + (art[i] & 1);
    return 0;
}
static void find_text(void) {           /* which sprites are text */
    static u8 done; if (!done) { done = 1;
        static const u32 font[] = { SYM_tiles_twfont, SYM_tiles_twfontb, SYM_tiles_twfonts, SYM_tiles_twfontbs, SYM_tiles_twfontf, SYM_tiles_sansfont };
        for (int i = 0; i < 6; i++) art_add(font[i], 95, 0);
        art_add(SYM_spritesheet_twd_logo_twd_logo, SYM_actor_twd_logo_sheet_twd_logo_frame_0_size_t, 1); }
    const u8 *t = vram + ((u32)(reg[5] & 0x7f) << 9 & 0xfc00); memset(is_text, 0, sizeof is_text);
    for (int k = 0, n = 0; k < MAXSPR; k++) {
        const u8 *s = t + n * 8; int c = ((s[2] >> 2 & 3) + 1) * ((s[2] & 3) + 1), any = 0, i = 0;
        for (; i < c; i++) { int a = art_kind((u32)be16(s + 4) + (u32)i); if (!a || (a == 2 && vdp_wide)) break; any |= a != 3; }
        is_text[n] = i == c && any; n = s[3] & 0x7f; if (!n) break;
    }
}
static int pend_first = 0xffff, pend_end = 0xffff, first_player, player_end, ent_first; static u8 in_player, ent_front, pend_front[MAXSPR], is_front[MAXSPR];
void vdp_front_begin(void) { pend_first = pend_end = 0xffff; in_player = ent_front = 0; memset(pend_front, 0, sizeof pend_front); }
static int moves_out(u32 e) {
    u32 up = ram_r32(e + SYM_Entity_UpdateRoutine), v = SYM_EntityArray_VFX & 0xffff; e &= 0xffff;
    return up == SYM_LeafUpdate || (up == SYM_DemonUpdate && ram_r8(e + SYM_Demon_State) == SYM_DemonState_Wisp)
        || e == v + SYM_VfxId_RainLight * SYM_VfxObj_Struct_Size || e == v + SYM_VfxId_LightningBolt * SYM_VfxObj_Struct_Size;
}
void vdp_front_entity(u32 e) {          /* the next object to be drawn; 0 after the last */
    int n = ram_r16(SYM_next_sprite_index);
    if (ent_front) for (int i = ent_first; i < n && i < MAXSPR; i++) pend_front[i] = 1;
    if (in_player) { pend_end = n; in_player = 0; }
    ent_first = n; ent_front = e && moves_out(e);
    if (e && (e & 0xffff) == (ram_r32(SYM_Player1) & 0xffff)) { pend_first = n; in_player = 1; }
}
static void front_latch(void) {         /* the sprite list has been uploaded */
    first_player = pend_first == 0xffff ? 0 : pend_first; player_end = pend_end == 0xffff ? 0 : pend_end; memcpy(is_front, pend_front, sizeof is_front);
}
static const u8 *spr_table(void) { return vram + ((u32)(reg[5] & 0x7f) << 9 & 0xfc00); }
static int player_hi(void) { return player_end > first_player && spr_table()[first_player * 8 + 4] >> 7; }
static int front_sprite(int n, int a) {
    if (is_text[n]) return 1;
    if (!vdp_wide || !is_front[n]) return 0;
    int h = a >> 15 & 1, p = player_hi(); return h != p ? h : n < first_player;
}
int gfx_shift(int depth, int eye) {
    int d = vdp_box ? 0 : vdp_depth, s = depth == GFX_BEHIND ? -d : depth == GFX_FRONT ? (d + 1) / 2 : 0;
    return eye ? -s : s;
}
static u8 cell_text[64 * 64], text_any;      /* text on plane A (results, credits) */
static int letter(int v) { return v & 0x8000 && art_kind((u32)v) == 1; }
/* find out which tiles of the planes are out of date */
static void gfx_sync(void) {
    static u32 ext_seen[2]; int ext_on = !vdp_wide && (ext_map[0] || ext_map[1]);
    if (ext_on) {
        u16 a = (u16)((ram_r16(SYM_vram_addr_leveltiles) >> 5) + (SYM_PaletteId_World0 << 13));
        for (int b = 0; b < 2; b++) if (ext_map[b]) { if (ext_seen[b] != ext_map[b] || a != ext_add) ext_stale[b] = 1; }
        ext_add = a;
        for (int b = 0; b < 2; b++) if (ext_map[b]) { ext_seen[b] = ext_map[b]; if (pat_any && !ext_stale[b] && ext_uses_dirty(b)) ext_stale[b] = 1; }
    } else ext_seen[0] = ext_seen[1] = 0;
    int text = map_dirty[0];
    if (pat_any) {
        int hit = 0;
        for (int t = 0; t < 0x800; t++) if (pat_dirty[t]) { cm_ok[t] = 0; hit |= used[t]; }
        text |= hit;
        if (hit) for (int b = 0; b < 2; b++) for (int i = 0; i < 64 * 64; i++) stale[b][i] |= pat_dirty[cell[b][i] & 0x7ff];
        memset(pat_dirty, 0, sizeof pat_dirty); pat_any = 0;
    }
    static u8 base_b; if (base_b != reg[4]) { base_b = reg[4]; map_dirty[1] = 1; }
    if (map_dirty[0] | map_dirty[1]) {
        memset(used, 0, sizeof used); pal_used = 0;
        for (int b = 0; b < 2; b++) {
            const u8 *m = b ? vram + ((u32)(reg[4] & 7) << 13) : vram + PLANE_A; u32 any = 0;
            for (int i = 0; i < 64 * 64; i++) {
                u16 v = be16(m + i * 2);
                if (v != cell[b][i]) { cell[b][i] = v; stale[b][i] = 1; }
                any |= v; used[v & 0x7ff] = 1; pal_used |= (u8)(1 << (v >> 13 & 3));
            }
            hi_any[b] = any >> 15 & 1; map_dirty[b] = 0;
        }
    }
    if (text && (hi_any[0] || text_any)) { text_any = 0; for (int i = 0; i < 64 * 64; i++) { u8 l = (u8)letter(cell[0][i]); text_any |= l; if (l != cell_text[i]) { cell_text[i] = l; stale[0][i] = 1; } } }
    if (cram_dirty) {
        u32 ch[4] = { 0 }; cram_dirty = 0;
        for (int i = 0; i < 64; i++) if (cram[i] != cram_seen[i] || (i & 15 && !lut[i >> 4][i & 15])) {
            u32 v = cram_seen[i] = cram[i], c = (v & 14) << 12 | (v >> 4 & 14) << 8 | (v >> 8 & 14) << 4;
            if (!(i & 15)) continue;
            { ch[i >> 4] |= 1u << (i & 15); lut[i >> 4][i & 15] = (u16)(c | 8); lut[(i >> 4) + 4][i & 15] = (u16)(c | 15); lut[(i >> 4) + 8][i & 15] = (u16)(c | 4); }
        }
        int p = 0; for (int k = 0; k < 4; k++) if (ch[k] && pal_used >> k & 1) p = 1;
        if (p) for (int b = 0; b < 2; b++) for (int i = 0; i < 64 * 64; i++) { u32 c = ch[cell[b][i] >> 13 & 3]; if (c && c & colours(cell[b][i] & 0x7ff)) stale[b][i] = 1; }
        if (ch[SYM_PaletteId_World0]) ext_stale[0] = ext_stale[1] = 1;
        for (int k = 0; k < 4; k++) pal_ver[k] += ch[k] != 0;
    }
}

/* ---- rectangles ---- */
static void quad(int x, int y, int w, int h, int u, int v, int z) {
    if (gfx_nquads < GFX_MAXQUADS) gfx_quads[gfx_nquads++] = (gfx_quad){ (s16)x, (s16)y, (s16)w, (s16)h, (s16)u, (s16)v, (s16)z };
}
static void op(int kind, int tex, int first, int depth, u32 color) {
    if (gfx_nops < GFX_MAXOPS && gfx_nquads > first) gfx_ops[gfx_nops++] = (gfx_op){ (u8)kind, (u8)tex, (u8)depth, (u16)first, (u16)(gfx_nquads - first), color };
}
static void plane_quads(int b, int y0, int y1) {
    static const u8 dim[4] = { 32, 64, 64, 128 };
    int h = b || !vdp_wide ? dim[reg[16] >> 4 & 3] : 64; if (h > 64) h = 64;
    const u8 *hs = vram + ((u32)(reg[13] & 0x3f) << 10) + (b ? 2 : 0); int hm = reg[11] & 3;
#define SCROLL(y) (be16(hs + (hm == 3 ? (y) : hm == 2 ? (y) & ~7 : 0) * 4) & 0x3ff)
    int top = own_top(b), dy = vdp_wide ? 0 : -NARROW_Y;
    for (int y = y0 < top ? top : y0; y < y1; ) {
        int v = (y + dy + (vsram[b] & 0x3ff)) & (h * 8 - 1), n = h * 8 - v; if (n > y1 - y) n = y1 - y;
        int sx = SCROLL(y), u = (-sx - 8 - (vdp_wide ? 0 : NARROW_X)) & 511;
        if (hm) { int k = 1; while (k < n && (int)SCROLL(y + k) == sx) k++; n = k; }         /* lines that scroll separately (world 7) */
        for (int r = v >> 3; r <= (v + n - 1) >> 3; r++) for (int i = 0, c = u >> 3; i < 53; i++, c = (c + 1) & 63)
            if (stale[b][r * 64 + c]) { u32 nt = cell[b][r * 64 + c]; stale[b][r * 64 + c] = 0;
                decode_as(tile_at(GFX_PLANE_A + b, c, r), nt, 0, lut[!b && nt & 0x8000 && cell_text[r * 64 + c] ? (nt >> 13 & 3) + 8 : nt >> 13 & 7]); }
        quad(-8, y, VDP_W + 16, n, u, v, 0); y += n;
    }
}
/* only the tiles with priority: the texture may contain others, so one rectangle per run of tiles. text: only letters, or only the rest */
static void plane_hi_quads(int b, int first, int n, int text) {
    for (int k = first; k < first + n; k++) {
        gfx_quad q = gfx_quads[k];
        for (int y = 0; y < q.h; ) {
            int v = q.v + y, m = 8 - (v & 7), run = -1; if (m > q.h - y) m = q.h - y;
            const u16 *c = cell[b] + (v >> 3) * 64; const u8 *l = cell_text + (v >> 3) * 64; int u0 = q.u >> 3;
            for (int i = 0; i <= 53; i++) {
                int hi = i < 53 && c[(u0 + i) & 63] & 0x8000 && (b ? 0 : l[(u0 + i) & 63]) == text;
                if (hi && run < 0) run = i;
                if (!hi && run >= 0) { quad(q.x + run * 8 - (q.u & 7), q.y + y, (i - run) * 8, m, (u0 + run) * 8, v, 0); run = -1; }
            }
            y += m;
        }
    }
}
static void sprite_quads(int y0, int y1, int front) {
    const u8 *t = spr_table(); int n = 0;
    static s16 slot[MAXSPR]; static u8 ver[MAXSPR];
    if (spr_next < 0) { spr_next = 0; memset(slot, -1, sizeof slot); }        /* new frame */
    spr_hi = 0;
    for (int k = 0; k < MAXSPR; k++) {
        const u8 *s = t + n * 8; int y = (be16(s) & 0x3ff) - 128 + (vdp_wide ? 0 : NARROW_Y), w = (s[2] >> 2 & 3) + 1, h = (s[2] & 3) + 1, a = be16(s + 4);
        int x = (vdp_wide ? (s16)be16(s + 6) : (be16(s + 6) & 0x1ff) + NARROW_X) - 128, p = a >> 13 & 3, mine = front_sprite(n, a) == front;
        n = s[3] & 0x7f;
        int t0 = y < y0 ? y0 : y, t1 = y + h * 8 > y1 ? y1 : y + h * 8;
        if (mine && t0 < t1 && x > -w * 8 - 8 && x < VDP_W + 8) {
            if ((slot[k] < 0 || ver[k] != pal_ver[p]) && spr_next < 256) {
                slot[k] = (s16)spr_next++; ver[k] = pal_ver[p];
                for (int c = 0; c < w; c++) for (int r = 0; r < h; r++)
                    decode(tile_at(GFX_SPRITES, (slot[k] & 15) * 4 + c, (slot[k] >> 4) * 4 + r),
                           ((u32)((a & 0x7ff) + (a & 0x800 ? w - 1 - c : c) * h + (a & 0x1000 ? h - 1 - r : r)) & 0x7ff) | (a & 0xf800), 0);
            }
            if (slot[k] >= 0) { quad(x, t0, w * 8, t1 - t0, (slot[k] & 15) * 32, (slot[k] >> 4) * 32 + t0 - y, MAXSPR - k); spr_hi |= a >> 15 & 1; }     /* first sprite wins */
        }
        if (!n) break;
    }
}
static u32 rgb(u16 c) { return (u32)((c >> 1 & 7) * 255 / 7) | (u32)((c >> 5 & 7) * 255 / 7) << 8 | (u32)((c >> 9 & 7) * 255 / 7) << 16; }
/* Lines y0..y1-1, during which nothing changes. Back to front: everything first, then once more what has priority. */
static void band(int y0, int y1) {
    int q = gfx_nquads; quad(0, y0, VDP_W, y1 - y0, 0, 0, 0); op(GFX_FILL, 0, q, 0, rgb(cram[reg[7] & 63]));
    if (!(reg[1] & 0x40)) return;
    gfx_sync(); int lo[2], ln[2];
    for (int b = 1; b >= 0; b--) {
        if (!vdp_wide && ext_map[b]) { if (ext_stale[b]) ext_update(b); q = gfx_nquads; quad(-16, y0, 432, y1 - y0, 0, y0, 0); op(GFX_LAYER, GFX_EXT_A + b, q, b ? GFX_BEHIND : GFX_SCREEN, 0); }
        lo[b] = q = gfx_nquads; plane_quads(b, y0, y1); ln[b] = gfx_nquads - q; op(GFX_LAYER, GFX_PLANE_A + b, q, b ? GFX_BEHIND : GFX_SCREEN, 0);
    }
    int s0 = gfx_nops, s1; u8 hi = 0;
    for (int f = 0; f < 2; f++) { q = gfx_nquads; sprite_quads(y0, y1, f); hi |= spr_hi; op(GFX_SPR, GFX_SPRITES, q, f ? GFX_FRONT : GFX_SCREEN, 0); }
    s1 = gfx_nops;
    for (int b = 1; b >= 0; b--) if (hi_any[b]) { q = gfx_nquads; plane_hi_quads(b, lo[b], ln[b], 0); op(GFX_LAYER_HI, GFX_PLANE_A + b, q, b ? GFX_BEHIND : GFX_SCREEN, 0); }
    if (hi_any[0] && text_any) { q = gfx_nquads; plane_hi_quads(0, lo[0], ln[0], 1); op(GFX_LAYER_HI, GFX_PLANE_A, q, GFX_FRONT, 0); }
    if (hi) for (int i = s0; i < s1 && gfx_nops < GFX_MAXOPS; i++) { gfx_ops[gfx_nops] = gfx_ops[i]; gfx_ops[gfx_nops++].kind = GFX_SPR_HI; }
}
/* ---- the most common colour ---- of the planes, for the bottom screen. Looks at 250 points per picture, and decides after three. */
u32 vdp_common;
static u16 hist[0x1000], hist_used[750], common_c; static int hist_n, hist_row, hist_turn;
static void common_reset(void) { while (hist_n) hist[hist_used[--hist_n]] = 0; hist_row = 0; }
static void common_sample(void) {
    int x0 = vdp_box ? NARROW_X : 0;
    for (int row = hist_row; row < VDP_H / 8; row += 3) {
        int y = row * 8 + ((row * 5 + hist_turn) & 7), jit = row * 3 + hist_turn; u16 c[25] = { 0 };       /* not always the same pixel of a tile */
#define AT(i) ((i) * 16 + ((jit + (i) * 5) & 15))
        for (const gfx_op *o = gfx_ops, *e = o + gfx_nops; o < e; o++) {
            if (o->kind != GFX_FILL && o->kind != GFX_LAYER) continue;
            u16 f = (u16)((o->color >> 4 & 14) << 12 | (o->color >> 12 & 14) << 8 | (o->color >> 20 & 14) << 4);
            for (const gfx_quad *q = gfx_quads + o->first, *z = q + o->n; q < z; q++) if (y >= q->y && y < q->y + q->h)
                for (int i = 0; i < 25; i++) {
                    int x = AT(i) - q->x, u, v; if (x < 0 || x >= q->w) continue;
                    if (o->kind == GFX_FILL) { c[i] = f; continue; }
                    u = (q->u + x) & 511; v = (q->v + y - q->y) & 511;
                    u16 t = gfx_tex[o->tex][((v >> 3) * 64 + (u >> 3)) * 64 + (u & 1) + (u & 2) * 2 + (u & 4) * 4 + (v & 1) * 2 + (v & 2) * 4 + (v & 4) * 8];
                    if ((t & 15) > GFX_ALPHA_LO) c[i] = t;
                }
        }
        for (int i = 0; i < 25; i++) if (AT(i) >= x0 && AT(i) < VDP_W - x0) { u16 h = c[i] >> 4; if (!hist[h]++) hist_used[hist_n++] = h; }
    }
    if (++hist_row < 3) return;
    int b = common_c; for (int i = 0; i < hist_n; i++) if (hist[hist_used[i]] > hist[b]) b = hist_used[i];
    if (hist[b] * 4 > hist[common_c] * 5) common_c = (u16)b;             /* no flicker between two that are equally common */
    vdp_common = (u32)(common_c >> 9) * 255 / 7 | (u32)(common_c >> 5 & 7) * 255 / 7 << 8 | (u32)(common_c >> 1 & 7) * 255 / 7 << 16;
    common_reset(); hist_turn += 3;
}
#ifndef __3DS__
#include "vdp_soft.c"
#endif
void vdp_reset(void) {
    memset(vram, 0, sizeof vram); memset(reg, 0, sizeof reg); memset(cram, 0, sizeof cram); memset(vsram, 0, sizeof vsram);
    vdp_front_begin(); front_latch(); common_reset(); addr = 0; code = pending = fill = 0; ext_map[0] = ext_map[1] = 0; vdp_wide = 0; vdp_box = 1; status_t = 0;
    memset(pat_dirty, 1, sizeof pat_dirty); pat_any = map_dirty[0] = map_dirty[1] = cram_dirty = 1;
}
void vdp_run_frame(void (*hint)(void)) {
    int cnt = reg[10], y0 = 0;
    if (!vdp_skip) { find_text(); plat_gfx_begin(); gfx_nops = gfx_nquads = 0; spr_next = -1; }
#ifndef __3DS__
    soft_begin();
#endif
    for (int y = 0; y < VDP_H; y++) {
#ifndef __3DS__
        soft_line(y);
#endif
        if (--cnt < 0) {
            cnt = reg[10]; if (!(reg[0] & 0x10)) continue;
            if (!vdp_skip) band(y0, y + 1);
            y0 = y + 1; hint();
        }
    }
    if (vdp_skip) return;
    if (y0 < VDP_H) band(y0, VDP_H);
    if (vdp_box) { int q = gfx_nquads; quad(0, 0, NARROW_X, VDP_H, 0, 0, 0); quad(VDP_W - NARROW_X, 0, NARROW_X, VDP_H, 0, 0, 0); op(GFX_FILL, 0, q, 0, 0); }     /* 4:3 */
    common_sample();
}
