/* Headless Linux host.  usage: tw_host FRAMES OUTDIR [shot-every] [script]
   script: "120:s 130: 400:r ..." -> from that frame on hold u d l r b c a s */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "tw68k.h"
#include "game_funcs.h"
/* TW_CHECK=1: compare every visible map tile with the level data. Water, moving stamps etc. legitimately
   differ, so what counts is a whole 32-pixel map column or row that is wrong ("gap"). */
u16 vdp_plane_a(int tx, int ty); int vdp_scroll_a(void); int vdp_vscroll_a(void); int vdp_on(void);
static long chk_frames, chk_cols, chk_gaps, chk_first = -1, chk_rows, chk_firstrow = -1; static int max_spr;
static void check_map(int frame) {
    u32 lv = ram_r32(SYM_CurrentLevel); int n = ram_r16(SYM_next_sprite_index); if (n > max_spr) max_spr = n;
    if (!vdp_wide || !lv || !vdp_on()) return;
    int wx = (s16)ram_r16(SYM_WorldScrollX), wy = (s16)ram_r16(SYM_WorldScrollY), mw = r16(lv + SYM_Level_MapWidthBlocks), mh = r16(lv + SYM_Level_MapHeightBlocks);
    { int d = (vdp_scroll_a() - wx) & 0x1ff; if (d > 255) d -= 512; if (d < -64 || d > 64) return; wx += d;
      d = (vdp_vscroll_a() - wy) & 0x1ff; if (d > 255) d -= 512; if (d < -64 || d > 64) return; wy += d; }     /* what is on screen now; the game may already be a step ahead */
    u32 blocks = r32(lv + SYM_Level_BlocksAddr), offs = r32(lv + SYM_Level_BlockColOffsetsAddr), map = r32(lv + SYM_Level_BlockMapAddr);
    int base = ram_r16(SYM_vram_addr_leveltiles) >> 5; chk_frames++;
    int rg[10] = {0}, ra[10] = {0}, by0 = wy >> 5;
    for (int bx = wx >> 5; bx <= (wx + VDP_W - 1) >> 5; bx++) {
        if (bx < 0 || bx >= mw) { chk_gaps++; continue; }
        static u16 col[512]; int k = 0; u32 p = map + r16(offs + (u32)bx * 2);
        while (k < mh && k < 500) { u16 w = r16(p); p += 2; for (int c = (w >> 13) + 1; c--;) col[k++] = w & 0x1fff; }
        int good = 0, all = 0;
        for (int tx = bx * 4; tx < bx * 4 + 4; tx++) for (int ty = wy >> 3; ty <= (wy + VDP_H - 1) >> 3; ty++) {
            if (tx * 8 + 7 < wx || tx * 8 >= wx + VDP_W || ty < 0 || ty / 4 >= mh) continue;
            int want = r16(blocks + (u32)col[ty >> 2] * 32 + (u32)((ty & 3) * 4 + (tx & 3)) * 2) & 0x7ff;
            int ok = (vdp_plane_a(tx, ty) & 0x7ff) == ((want + base) & 0x7ff); all++; good += ok; ra[ty / 4 - by0]++; rg[ty / 4 - by0] += ok;
        }
        chk_cols++; if (all && good * 4 < all) { chk_gaps++; if (chk_first < 0) chk_first = frame; }
    }
    for (int i = 0; i < 10; i++) if (ra[i] && rg[i] * 4 < ra[i]) { chk_rows++; if (chk_firstrow < 0) chk_firstrow = frame; }
}
/* TW_GPU=1: also draw the rectangles meant for the 3DS's GPU, the way it would, and compare with vdp_frame */
static u16 tex_mem[GFX_TEXTURES][512 * 512]; static u16 gpu[2][VDP_H][VDP_W]; static long cmp_frames, cmp_bad, cmp_px, cmp_first = -1; static int max_quads, max_ops;
void plat_gfx_begin(void) { for (int i = 0; i < GFX_TEXTURES; i++) gfx_tex[i] = tex_mem[i]; }
static void gpu_draw(int eye, int back) {      /* back: only the background */
    static u8 zb[VDP_H][VDP_W]; memset(zb, 0, sizeof zb);
    for (gfx_op *o = gfx_ops; o < gfx_ops + gfx_nops; o++) if (!back || gfx_is_back(o)) for (gfx_quad *q = gfx_quads + o->first, *e = q + o->n; q < e; q++)
        for (int j = 0; j < q->h; j++) for (int i = 0; i < q->w; i++) {
            int x = q->x + i + (back ? 0 : gfx_shift(o->depth, eye)), y = q->y + j; if (x < 0 || y < 0 || x >= VDP_W || y >= VDP_H) continue;
            u16 *p = &gpu[eye][y][x];
            if (o->kind == GFX_FILL) { *p = (u16)((o->color >> 3 & 31) << 11 | (o->color >> 10 & 63) << 5 | (o->color >> 19 & 31)); continue; }
            int u = (q->u + i) & 511, v = (q->v + j) & 511, m = 0; for (int k = 0; k < 3; k++) m |= (u >> k & 1) << (2 * k) | (v >> k & 1) << (2 * k + 1);
            u16 t = tex_mem[o->tex][((v >> 3) * 64 + (u >> 3)) * 64 + m]; 
            if ((t & 15) <= (o->kind == GFX_LAYER_HI ? 0 : o->kind == GFX_SPR_HI ? GFX_ALPHA_HI : GFX_ALPHA_LO)) continue;
            if (o->kind == GFX_SPR) { if (q->z <= zb[y][x]) continue; zb[y][x] = (u8)q->z; }
            if (o->kind == GFX_SPR_HI && q->z < zb[y][x]) continue;
            u32 r = t >> 13, g = t >> 9 & 7, b = t >> 5 & 7; *p = (u16)((r << 2 | r >> 1) << 11 | (g << 3 | g) << 5 | (b << 2 | b >> 1));
        }
}
static void gpu_check(int frame, const char *dir) {
    long n = 0; for (int e = 0; e <= (vdp_depth > 0); e++) { gpu_draw(e, 0); for (int y = 0; y < VDP_H; y++) for (int x = 0; x < VDP_W; x++) n += gpu[e][y][x] != vdp_frame[e][y][x]; }
    cmp_frames++; if (gfx_nquads > max_quads) max_quads = gfx_nquads; if (gfx_nops > max_ops) max_ops = gfx_nops;
    if (n) { cmp_px += n; cmp_bad++; if (cmp_first < 0) { cmp_first = frame; char b[512]; snprintf(b, sizeof b, "%s/gpu.ppm", dir); FILE *f = fopen(b, "wb");
        if (f) { fprintf(f, "P6 %d %d 255\n", VDP_W * 2, VDP_H); for (int y = 0; y < VDP_H; y++) for (int x = 0; x < VDP_W * 2; x++) { u16 p = x < VDP_W ? vdp_frame[0][y][x] : gpu[0][y][x - VDP_W]; fputc((p >> 11) * 8, f); fputc((p >> 5 & 63) * 4, f); fputc((p & 31) * 8, f); } fclose(f); } } }
}
/* TW_PANEL=file: write the bottom screen, with a blur like the one ctr/main.c makes with the GPU */
static void panel_shot(const char *name) {
    static u16 t[512 * 512]; static float a[3][VDP_H][VDP_W], b[VDP_W + VDP_H]; panel_draw(t);
    static u16 keep[VDP_H][VDP_W]; memcpy(keep, gpu[0], sizeof keep); gpu_draw(0, 1);
    int x0 = vdp_box ? 40 : 0, x1 = VDP_W - 1 - x0;
    for (int k = 0; k < 3; k++) {
        for (int y = 0; y < VDP_H; y++) for (int x = 0; x < VDP_W; x++) { u16 p = gpu[0][y][x < x0 ? x0 : x > x1 ? x1 : x]; a[k][y][x] = (float)(k == 0 ? (p >> 11) * 255 / 31 : k == 1 ? (p >> 5 & 63) * 255 / 63 : (p & 31) * 255 / 31); }
        for (int n = 0; n < 6; n++) {           /* three box blurs each way: nearly a Gaussian, about 20 pixels wide */
            int len = n & 1 ? VDP_H : VDP_W, lines = n & 1 ? VDP_W : VDP_H;
            for (int l = 0; l < lines; l++) {
#define P(i) (n & 1 ? &a[k][i][l] : &a[k][l][i])
                for (int i = 0; i < len; i++) { b[i] = 0; for (int d = -20; d <= 20; d++) { int j = i + d < 0 ? 0 : i + d >= len ? len - 1 : i + d; b[i] += *P(j); } }
                for (int i = 0; i < len; i++) *P(i) = b[i] / 41;
            }
        }
    }
    memcpy(gpu[0], keep, sizeof keep);
    FILE *f = fopen(name, "wb"); if (!f) return; fprintf(f, "P6 %d %d 255\n", PANEL_W, PANEL_H);
    for (int y = 0; y < PANEL_H; y++) for (int x = 0; x < PANEL_W; x++) { int m = 0; for (int k = 0; k < 3; k++) m |= (x >> k & 1) << (2 * k) | (y >> k & 1) << (2 * k + 1);
        u16 p = t[((y >> 3) * 64 + (x >> 3)) * 64 + m]; for (int k = 0; k < 3; k++) fputc(p & 15 ? (p >> (12 - 4 * k) & 15) * 255 / 14 : (int)(a[k][y][x + (VDP_W - PANEL_W) / 2] / 2), f); }
    fclose(f);
}
static int frame, maxf, every = 60; static const char *dir, *script; static u8 pad;
static struct timespec t0; static unsigned long long sum = 14695981039346656037ull;     /* TW_SUM=1: checksum of every picture instead of files */
static void shot1(int e) {
    char n[512]; snprintf(n, sizeof n, "%s/f%06d%s.ppm", dir, frame, e ? "r" : ""); FILE *f = fopen(n, "wb"); if (!f) return;
    fprintf(f, "P6 %d %d 255\n", VDP_W, VDP_H);
    for (int y = 0; y < VDP_H; y++) for (int x = 0; x < VDP_W; x++) { u16 p = vdp_frame[e][y][x];
        fputc((p >> 11) * 255 / 31, f); fputc((p >> 5 & 63) * 255 / 63, f); fputc((p & 31) * 255 / 31, f); }
    fclose(f);
}
static void shot(void) { shot1(0); if (vdp_depth) shot1(1); }
static void wav(int end) {  /* 2: start over */          /* TW_WAV=file: write the sound as a WAV */
    static FILE *f; static u32 n; static s16 b[2048]; int c = SND_RATE / 60;
    if (!f) { if (!getenv("TW_WAV") || !(f = fopen(getenv("TW_WAV"), "wb"))) return; fseek(f, 44, SEEK_SET); }
    if (end == 2) { fseek(f, 44, SEEK_SET); n = 0; return; }
    if (!end) { snd_render(b, c); fwrite(b, 4, (size_t)c, f); n += (u32)c * 4; return; }
    u32 h[11] = { 0x46464952, n + 36, 0x45564157, 0x20746d66, 16, 0x00020001, SND_RATE, SND_RATE * 4, 0x00100004, 0x61746164, n };
    rewind(f); fwrite(h, 4, 11, f); fclose(f);
}
const char *plat_save_dir(void) { return getenv("TW_SAVE") ? getenv("TW_SAVE") : dir; }
/* save tests: TW_CP=frame:k activates the k-th checkpoint, TW_SAVEAT=frame saves, TW_DIE=frame kills the player,
   TW_GOTO=frame:x:y carries the player to a world position,
   TW_STATE=frame:address enters a game state (credits, results; address from levels.py),
   TW_DUMP=file writes RAM whenever a level has just been entered (file.0, file.1, ...) */
static void save_test(void) {
    static u32 seen; static int n; const char *e; u32 p = ram_r32(SYM_Player1);
    if (tw_entered != seen && (e = getenv("TW_DUMP"))) { char b[512]; snprintf(b, sizeof b, "%s.%d", e, n++); FILE *f = fopen(b, "wb"); fwrite(tw_ram, 1, 0x10000, f); fclose(f); }
    seen = tw_entered;
    if ((e = getenv("TW_CP"))) { int fr = 0, k = 0; sscanf(e, "%d:%d", &fr, &k);
        if (frame == fr && k < ram_r16(SYM_EntityCount_Checkpoint)) { u32 c = ram_r32(SYM_EntityPoolStart_Checkpoint) + (u32)k * SYM_Checkpoint_Struct_Size;
            ram_w8(c + SYM_Checkpoint_Activated, 1); ram_w32(SYM_LastActivatedCheckpoint, c);
            tw_cpu save = cpu; A(1).l = ram_r32(SYM_CurrentLevel); A(7).l -= 4; tw_call(SYM_SaveGame); cpu = save; } }     /* as CheckpointUpdate does */
    if ((e = getenv("TW_SAVEAT")) && frame == atoi(e)) fprintf(stderr, "%d checkpoints, save %s\n", ram_r16(SYM_EntityCount_Checkpoint), tw_save() ? "ok" : "failed");
    if ((e = getenv("TW_STATE"))) { int fr = 0; u32 st = 0; sscanf(e, "%d:%x", &fr, &st);
        if (frame == fr) { tw_cpu save = cpu; A(0).l = st; A(7).l -= 4; tw_call(SYM_GameStateEnter); cpu = save; } }
    if ((e = getenv("TW_GOTO"))) { int fr = 0, t[2] = {0}; sscanf(e, "%d:%d:%d", &fr, t, t + 1);
        if (frame >= fr) for (int k = 0; k < 2; k++) { u32 a = p + SYM_Entity_WorldPosX + (u32)k * 4; int c = (s16)ram_r16(a), m = t[k] - c; ram_w16(a, (u16)(c + (m > 6 ? 6 : m < -6 ? -6 : m))); } }
    if ((e = getenv("TW_DIE")) && frame == atoi(e)) ram_w8(p + SYM_Character_Dead, 1);
}
void plat_frame(void) {
    save_test();
    wav(0); if (getenv("TW_CHECK")) check_map(frame);
    if (getenv("TW_GPU")) gpu_check(frame, dir);
    if (getenv("TW_SUM")) { for (int e = 0; e <= (vdp_depth > 0); e++) for (const u16 *p = vdp_frame[e][0], *q = p + VDP_W * VDP_H; p < q; p++) sum = (sum ^ *p) * 1099511628211ull; }
    else if (frame % every == 0) shot();
    static int again; if (!again && getenv("TW_RESET") && frame == atoi(getenv("TW_RESET"))) {     /* TW_RESET=frame: reset, and count frames, sound and checksum from there */
        again = 1; frame = 0; pad = 0; sum = 14695981039346656037ull; wav(2); tw_reset(); }
    if (++frame >= maxf) {
        if (getenv("TW_PANEL")) panel_shot(getenv("TW_PANEL"));
        wav(1);
        struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
        double s = (double)(t.tv_sec - t0.tv_sec) + (double)(t.tv_nsec - t0.tv_nsec) / 1e9;
        if (getenv("TW_CHECK")) fprintf(stderr, "checked %ld frames, %ld columns, %ld gaps (first at %ld), %ld row gaps (first at %ld), max sprites %d; ", chk_frames, chk_cols, chk_gaps, chk_first, chk_rows, chk_firstrow, max_spr);
        if (getenv("TW_GPU")) fprintf(stderr, "gpu: %ld frames, %ld differ (first at %ld), %ld pixels, max %d quads %d ops; ", cmp_frames, cmp_bad, cmp_first, cmp_px, max_quads, max_ops);
        if (getenv("TW_SUM")) fprintf(stderr, "sum %016llx ", sum);
        fprintf(stderr, "%d frames in %.2fs (%.3f ms/frame)\n", frame, s, s * 1000 / frame); exit(0);
    }
    for (const char *p = script; p && *p;) {
        char *e; long f = strtol(p, &e, 10); u8 v = 0; if (*e != ':') break;
        for (e++; *e && *e != ' '; e++) { const char *k = "udlrbcas", *q = strchr(k, *e); if (q) v |= (u8)(1 << (q - k)); }
        if (f <= frame) pad = v;
        while (*e == ' ') e++;
        p = e;
    }
}
u8 plat_pad(void) {
    static u32 rng; static u8 held;
    if (!getenv("TW_FUZZ")) return pad;
    if (frame < 1400) return pad;
    if (!rng) rng = (u32)atoi(getenv("TW_FUZZ")) * 2654435761u + 1;
    static int last; if (frame != last && frame % 20 == 0) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        held = (u8)(rng >> 8 & 0x73); if ((rng & 15) < 11) held |= PAD_RIGHT; else held |= PAD_LEFT; }
    last = frame; return held;
}
void plat_fatal(const char *m) { fprintf(stderr, "FATAL at frame %d: %s\n", frame, m); shot(); exit(1); }
int main(int c, char **v) {
    if (c < 3) return 2;
    maxf = atoi(v[1]); dir = v[2]; if (c > 3) every = atoi(v[3]); if (c > 4) script = v[4];
    if (getenv("TW_LEVEL")) tw_start_level = (u32)strtoul(getenv("TW_LEVEL"), 0, 16);
    if (getenv("TW_DEPTH")) vdp_depth = atoi(getenv("TW_DEPTH"));      /* also writes right-eye shots */
    clock_gettime(CLOCK_MONOTONIC, &t0); tw_boot();
}
