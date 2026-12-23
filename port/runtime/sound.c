/* Native replacement for the Echo sound driver and the chips it drives.
 * The game talks to it through the same mailbox in "Z80 RAM"; commands are picked
 * up when the 68k side releases the bus. snd_render() may run on another thread. */
#include <math.h>
#include "tw68k.h"

#define RATE 53267              /* YM2612 sample rate: 7.67 MHz / 144 */
static u8 z80ram[0x2000];
u8 snd_z80_read(u32 a);

/* ================================================================ FM ===== */
enum { ATT, DEC, SUS, REL };
typedef struct { u32 phase, inc; u16 lvl, tl, sl; u8 st, ar, d1, d2, rr, mul, dt, ks, am, ssg, key, inv, r[4]; s32 out; } Op;
typedef struct { Op op[4]; u16 fnum; u8 blk, kc, alg, fb, l, r, ams, fms, dirty; s32 fb0, fb1; } Ch;
static Ch ch[6];
static u32 eg_cnt, eg_div, lfo_cnt; static u8 lfo_on, lfo_rate, lfo_pos;
static s16 exptab[6400]; static u16 sintab[512];      /* exptab: large enough for any attenuation */
static const u8 dt_tab[4][32] = { { 0 },
 {0,0,0,0,1,1,1,1,1,1,1,1,2,2,2,2,2,3,3,3,4,4,4,5,5,6,6,7,8,8,8,8},
 {1,1,1,1,2,2,2,2,2,3,3,3,4,4,4,5,5,6,6,7,8,8,9,10,11,12,13,14,16,16,16,16},
 {2,2,2,2,2,3,3,3,4,4,4,5,5,6,6,7,8,8,9,10,11,12,13,14,16,17,19,20,22,22,22,22} };
static const u8 eg_pat[8][8] = { {0,1,0,1,0,1,0,1},{0,1,0,1,1,1,0,1},{0,1,1,1,0,1,1,1},{0,1,1,1,1,1,1,1},
                                 {1,1,1,1,1,1,1,1},{1,1,1,2,1,1,1,2},{1,2,1,2,1,2,1,2},{1,2,2,2,1,2,2,2} };

static int eg_rate(const Ch *c, const Op *o, int r) { int q; if (!r) return 0; q = 2 * r + (c->kc >> (3 - o->ks)); return q > 63 ? 63 : q; }
static void ch_update(Ch *c, int pm) {
    int f = c->fnum + pm, n = c->fnum >> 7;
    static const u8 kn[16] = { 0,0,0,0,0,0,0,1,2,3,3,3,3,3,3,3 };
    c->kc = (u8)(c->blk << 2 | kn[n & 15]);
    for (int i = 0; i < 4; i++) { Op *o = &c->op[i];
        int d = dt_tab[o->dt & 3][c->kc]; u32 b = ((u32)f << c->blk) >> 1;
        b = (b + (u32)(o->dt & 4 ? -d : d)) & 0x1ffff; o->inc = o->mul ? b * o->mul : b >> 1;
        o->r[ATT] = (u8)eg_rate(c, o, o->ar); o->r[DEC] = (u8)eg_rate(c, o, o->d1);
        o->r[SUS] = (u8)eg_rate(c, o, o->d2); o->r[REL] = (u8)eg_rate(c, o, o->rr * 2 + 1); }
    c->dirty = 0;
}
static void key(Ch *c, int on) {
    if (c->dirty) ch_update(c, 0);
    for (int i = 0; i < 4; i++) { Op *o = &c->op[i];
        if (on && !o->key) { o->phase = 0; o->st = ATT; o->inv = o->ssg & 4 && o->ssg & 8; if (o->r[ATT] >= 62) { o->lvl = 0; o->st = DEC; } }
        else if (!on && o->key) { if (o->ssg & 8 && o->inv) o->lvl = (512 - o->lvl) & 1023; o->st = REL; }
        o->key = (u8)on; }
}
static inline void eg_step(Op *o, u32 eg_cnt) {
    int r = o->r[o->st], sh, inc;
    if (r < 2) return;
    sh = 11 - (r >> 2); if (sh < 0) sh = 0;
    if (eg_cnt & ((1u << sh) - 1)) return;
    inc = r >= 60 ? 8 : r >= 48 ? eg_pat[4 + (r & 3)][eg_cnt >> sh & 7] << ((r >> 2) - 12) : eg_pat[r & 3][eg_cnt >> sh & 7];
    if (o->st == ATT) {
        int l = o->lvl; l += (~l * inc) >> 4; if (l <= 0) { l = 0; o->st = DEC; } o->lvl = (u16)l; return;
    }
    if (o->ssg & 8) { if (o->lvl < 512) o->lvl = (u16)(o->lvl + 4 * inc); } else o->lvl = (u16)(o->lvl + inc);
    if (o->lvl > 1023) o->lvl = 1023;
    if (o->st == DEC && o->lvl >= o->sl) o->st = SUS;
    if (o->ssg & 8 && o->lvl >= 512 && o->st != REL) {
        if (o->ssg & 1) { if (o->ssg & 2) o->inv ^= !(o->ssg & 0x40), o->ssg |= 0x40; }          /* hold */
        else { if (o->ssg & 2) o->inv ^= 1; else o->phase = 0; o->st = ATT; if (o->r[ATT] >= 62) { o->lvl = 0; o->st = DEC; } }
    }
}
static inline u32 op_vol(const Op *o, int am) {
    int l = o->lvl; if (o->ssg & 8 && o->inv && o->st != REL) l = (512 - l) & 1023;
    l += o->tl + (o->am ? am : 0); return (u32)(l > 1023 ? 1023 : l) << 2;
}
/* Runs of samples during which no envelope changes, one operator at a time: that keeps everything in registers on ARM.
   mod: what modulates this operator, or 0.  add: add to out instead of replacing it. */
#define SILENT 3328                     /* from this attenuation on exptab is 0 */
static inline __attribute__((always_inline)) void op_loop(Op *o, u32 vol, const s32 *mod, s32 *out, int add, int n) {
    u32 p = o->phase; const u32 inc = o->inc; const s16 *ex = exptab + vol;
    for (int i = 0; i < n; i++, p += inc) {             /* only the low 20 bits of the phase matter */
        u32 q = (p >> 10) + (mod ? (u32)(mod[i] >> 1) : 0); s32 v = ex[sintab[q & 511]]; if (q & 512) v = -v;
        if (add) out[i] += v; else out[i] = v;
    }
    o->phase = p;
}
static void op_run(Op *o, u32 vol, const s32 *mod, s32 *out, int add, int n) {
    if (vol >= SILENT) { o->phase += o->inc * (u32)n; if (!add) memset(out, 0, (size_t)n * 4); return; }
    if (mod) { if (add) op_loop(o, vol, mod, out, 1, n); else op_loop(o, vol, mod, out, 0, n); }
    else if (add) op_loop(o, vol, 0, out, 1, n); else op_loop(o, vol, 0, out, 0, n);
}
static void op_first(Ch *c, u32 vol, s32 *out, int n) { /* S1 modulates itself */
    if (!c->fb) { op_run(&c->op[0], vol, 0, out, 0, n); c->fb1 = n > 1 ? out[n - 2] : c->fb0; c->fb0 = out[n - 1]; return; }
    u32 p = c->op[0].phase; const u32 inc = c->op[0].inc; s32 f0 = c->fb0, f1 = c->fb1; const int sh = 10 - c->fb; const s16 *ex = exptab + vol;
    for (int i = 0; i < n; i++, p += inc) {
        u32 q = (p >> 10) + (u32)((f0 + f1) >> sh); s32 v = ex[sintab[q & 511]]; if (q & 512) v = -v;
        f1 = f0; f0 = v; out[i] = v;
    }
    c->op[0].phase = p; c->fb0 = f0; c->fb1 = f1;
}
static void plus(s32 *d, const s32 *s, int n) { for (int i = 0; i < n; i++) d[i] += s[i]; }
static void ch_run(Ch *c, const u32 *v, s32 *l, s32 *r, int n) {        /* o[] is in S1 S2 S3 S4 order */
    static s32 a[256], b[256]; Op *o = c->op; s32 *e = b;
    op_first(c, v[0], a, n);
    switch (c->alg) {
    case 0: op_run(o + 1, v[1], a, b, 0, n); op_run(o + 2, v[2], b, b, 0, n); op_run(o + 3, v[3], b, b, 0, n); break;
    case 1: op_run(o + 1, v[1], 0, a, 1, n); op_run(o + 2, v[2], a, b, 0, n); op_run(o + 3, v[3], b, b, 0, n); break;
    case 2: op_run(o + 1, v[1], 0, b, 0, n); op_run(o + 2, v[2], b, a, 1, n); op_run(o + 3, v[3], a, b, 0, n); break;
    case 3: op_run(o + 1, v[1], a, b, 0, n); op_run(o + 2, v[2], 0, b, 1, n); op_run(o + 3, v[3], b, b, 0, n); break;
    case 4: op_run(o + 1, v[1], a, b, 0, n); op_run(o + 2, v[2], 0, a, 0, n); op_run(o + 3, v[3], a, b, 1, n); break;
    case 5: op_run(o + 1, v[1], a, b, 0, n); op_run(o + 2, v[2], a, b, 1, n); op_run(o + 3, v[3], a, b, 1, n); break;
    case 6: op_run(o + 1, v[1], a, b, 0, n); op_run(o + 2, v[2], 0, b, 1, n); op_run(o + 3, v[3], 0, b, 1, n); break;
    default: op_run(o + 1, v[1], 0, a, 1, n); op_run(o + 2, v[2], 0, a, 1, n); op_run(o + 3, v[3], 0, a, 1, n); e = a;
    }
    const s32 ml = -(s32)c->l, mr = -(s32)c->r;
    for (int i = 0; i < n; i++) { s32 x = e[i]; x = x > 8191 ? 8191 : x < -8192 ? -8192 : x; l[i] += x & ml; r[i] += x & mr; }
}
/* envelope steps until an operator next changes: its rate only acts on every (1 << shift)-th step */
static inline u32 eg_idle(const Op *o, u32 cnt) {
    int r = o->r[o->st], sh = 11 - (r >> 2);
    if (r < 2 || (o->lvl == 1023 && o->st != ATT && !(o->ssg & 8))) return 1u << 20;
    return sh <= 0 ? 1 : (1u << sh) - (cnt & ((1u << sh) - 1));
}
/* samples i..n-1 of a block; div and cnt are the envelope clock at the start of the block */
static void ch_block(Ch *c, int am, s32 *l, s32 *r, int i, int n, u32 div, u32 cnt) {
    if (i >= n) return;
    if (c->dirty) ch_update(c, 0);
    Op *o = c->op; u32 vol[4], t = div + (u32)i; int left = 2 - (int)(t % 3); cnt += t / 3;     /* samples before the next envelope step */
    for (;;) {
        u32 idle = 1u << 20; for (int k = 0; k < 4; k++) { u32 e = eg_idle(&o[k], cnt); if (e < idle) idle = e; }
        int m = n - i; if (idle < 1000 && left + 3 * ((int)idle - 1) < m) m = left + 3 * ((int)idle - 1);    /* constant volume for m samples */
        if (m > 0 && o[0].lvl + o[1].lvl + o[2].lvl + o[3].lvl != 4092) {
            for (int k = 0; k < 4; k++) vol[k] = op_vol(&o[k], am);
            ch_run(c, vol, l + i, r + i, m);
        }
        i += m; if (i >= n) return;
        cnt += idle; left = 3;
        for (int k = 0; k < 4; k++) eg_step(&o[k], cnt);
    }
}

/* ================================================================ PSG ==== */
static struct { u16 per[3]; u8 vol[4], noise; s32 cnt[4]; u8 out[4]; u16 lfsr; } psg;
static s16 psgvol[16];
static void psg_block(s32 *out, int n) {        /* 223721 Hz / 53267 Hz = 4.2, in 1/1024 steps */
    for (int i = 0; i < 3; i++) {
        s32 p = psg.per[i] << 10, c = psg.cnt[i], v = psgvol[psg.vol[i]]; u8 o = psg.out[i];
        if (psg.per[i] < 5) { psg.out[i] = 1; if (v) for (int k = 0; k < n; k++) out[k] += v; continue; }
        if (!v) { c -= 4301 * n; while (c <= 0) { c += p; o ^= 1; } }
        else { if (!o) v = -v; for (int k = 0; k < n; k++) { if ((c -= 4301) <= 0) { c += p; o ^= 1; v = -v; } out[k] += v; } }
        psg.cnt[i] = c; psg.out[i] = o;
    }
    int m = psg.noise & 3; s32 p = m == 3 ? psg.per[2] : 16 << m, v = psgvol[psg.vol[3]]; if (p < 5) p = 5;
    p <<= 10;
    for (int k = 0; k < n; ) {
        int run = (psg.cnt[3] - 1) / 4301; if (psg.cnt[3] <= 0) run = 0;            /* samples before the next flip */
        if (run > n - k) run = n - k;
        if (v && run) { s32 w = psg.lfsr & 1 ? v : -v; for (int q = 0; q < run; q++) out[k + q] += w; }
        k += run; psg.cnt[3] -= 4301 * run;
        if (k < n) {
            psg.cnt[3] += (p) - 4301; psg.out[3] ^= 1;
            if (psg.out[3]) { u16 l = psg.lfsr; int b = psg.noise & 4 ? (l ^ l >> 3) & 1 : l & 1; psg.lfsr = (u16)(l >> 1 | b << 15); }
            out[k++] += psg.lfsr & 1 ? v : -v;
        }
    }
}

/* ========================================================== sequencer ==== */
/* channels: 0-2, 4-6 FM   8-10 PSG tone   11 PSG noise   12 PCM */
typedef struct { u32 ins; u16 freq; u8 vol, pan, on; u32 env, loop; } Voice;
typedef struct { u32 pos, loop, wait; u8 play; } Stream;
static Stream st[2];                    /* 0 = music, 1 = effect */
static Voice vo[2][16];
static u16 locked; static u32 ins_list, tick_cnt, tick_len, pcm_pos, pcm_acc; static u16 pcm_n; static u8 flags;
#define FMIDX(c) ((c) > 3 ? (c) - 1 : (c))

static void fm_vol(int c, const Voice *v) {
    static const u8 carr[8] = { 8, 8, 8, 8, 10, 14, 14, 15 };
    if (!v->ins) return;
    Ch *k = &ch[FMIDX(c)]; const u8 *d = tw_rom + v->ins; int add = v->vol + z80ram[0x1fe0 + c];
    static const u8 ord[4] = { 0, 2, 1, 3 };
    for (int i = 0; i < 4; i++) { int s = ord[i], t = d[5 + i] & 127; if (carr[d[0] & 7] >> s & 1) { t += add; if (t > 127) t = 127; }
        k->op[s].tl = (u16)(t << 3); }
}
static void fm_ins(int c, const Voice *v) {
    static const u8 ord[4] = { 0, 2, 1, 3 };
    if (!v->ins) return;
    Ch *k = &ch[FMIDX(c)]; const u8 *d = tw_rom + v->ins;
    k->alg = d[0] & 7; k->fb = d[0] >> 3 & 7;
    for (int i = 0; i < 4; i++) { Op *o = &k->op[ord[i]];
        o->mul = d[1 + i] & 15; o->dt = d[1 + i] >> 4 & 7; o->ar = d[9 + i] & 31; o->ks = d[9 + i] >> 6;
        o->d1 = d[13 + i] & 31; o->am = d[13 + i] >> 7; o->d2 = d[17 + i] & 31; o->rr = d[21 + i] & 15;
        o->sl = (u16)((d[21 + i] >> 4) == 15 ? 992 : (d[21 + i] >> 4) << 5); o->ssg = z80ram[0x1ff7] ? 0 : d[25 + i] & 15; }
    k->dirty = 1; fm_vol(c, v);
}
static void fm_pan(int c, const Voice *v) { Ch *k = &ch[FMIDX(c)]; k->l = v->pan >> 7; k->r = v->pan >> 6 & 1; k->ams = v->pan >> 4 & 3; k->fms = v->pan & 7; }
static void fm_freq(int c, const Voice *v) { Ch *k = &ch[FMIDX(c)]; k->fnum = v->freq & 0x7ff; k->blk = v->freq >> 11 & 7; k->dirty = 1; }
static u32 ins_addr(int n) {
    const u8 *e = tw_rom + ins_list + n * 3;
    return ((u32)(e[2] & 0x7f) << 15 | (u32)(e[0] & 0x7f) << 8 | e[1]) & (ROM_SIZE - 1);
}
static void event(int s, int c, int kind, const u8 *a) {
    Voice *v = &vo[s][c]; int hw = s || !(locked >> c & 1);     /* a locked channel belongs to the effect */
    static const u16 fmf[16] = { 644,681,722,765,810,858,910,964,1021,1081,1146,1214,1214,1214,1214,1214 };
    static const u16 psgf[12] = { 851,803,758,715,675,637,601,568,536,506,477,450 };
    switch (kind) {
    case 0:                                                     /* note on */
        if (c == 12) { if (hw) { pcm_pos = ins_addr(a[0]); pcm_acc = 0; } break; }
        v->on = 1;
        if (c < 8) { v->freq = (u16)(fmf[a[0] >> 1 & 15] | (a[0] >> 5) << 11); if (hw) { Ch *k = &ch[FMIDX(c)]; key(k, 0); fm_freq(c, v); key(k, 1); } }
        else { v->env = v->loop = v->ins; if (c < 11) v->freq = psgf[(a[0] % 24) >> 1] >> (a[0] / 24); else v->freq = a[0] & 7; }
        break;
    case 1: v->on = 0; if (c < 8) { if (hw) key(&ch[FMIDX(c)], 0); } else if (c == 12 && hw) pcm_pos = 0; break;
    case 2: v->vol = a[0]; if (c < 8 && hw) fm_vol(c, v); break;
    case 3: if (c < 8) { v->freq = (u16)(a[0] << 8 | a[1]); if (hw) fm_freq(c, v); }
        else v->freq = c < 11 ? (u16)((a[0] & 15) | (a[1] & 63) << 4) : a[0] & 7; break;
    case 4: v->ins = ins_addr(a[0]); v->env = v->loop = v->ins; if (c < 8 && hw) fm_ins(c, v); break;
    case 5: v->pan = a[0]; if (c < 8 && hw) fm_pan(c, v); break;
    }
}
static void unlock_all(void) {                                  /* effect over: hand channels back to the music */
    for (int c = 0; c < 13; c++) if (locked >> c & 1) {
        if (c < 8) { Voice *v = &vo[0][c]; key(&ch[FMIDX(c)], 0); fm_ins(c, v); fm_pan(c, v); fm_freq(c, v); }
        else if (c == 12) pcm_pos = 0;
        vo[1][c].on = 0; }
    locked = 0;
}
static void stop(int s) {
    st[s].play = 0;
    if (s) { unlock_all(); return; }
    for (int c = 0; c < 13; c++) if (c != 3 && c != 7) event(0, c, 1, 0);
}
static void start(int s, u32 addr) {
    if (s) unlock_all(); else stop(0);
    for (int c = 0; c < 16; c++) { Voice z = { 0 }; z.pan = 0xc0; if (c > 7) z.vol = 0; vo[s][c] = z; }
    if (!s) for (int c = 0; c < 7; c++) if (c != 3 && !(locked >> c & 1)) fm_pan(c, &vo[0][c]);
    st[s].pos = st[s].loop = addr; st[s].wait = 0; st[s].play = 1;
}
static void fm_reg(int r, int v) {
    if (r == 0x22) { lfo_on = v >> 3 & 1; lfo_rate = v & 7; if (!lfo_on) lfo_pos = 0; }
    else if (r == 0x24) pcm_n = (u16)((pcm_n & 3) | v << 2);
    else if (r == 0x25) pcm_n = (u16)((pcm_n & ~3) | (v & 3));
    else if (r == 0x26) tick_len = 16u * (256 - (u32)v);
}
static void run_stream(int s) {
    Stream *t = &st[s]; int guard = 4096;
    if (!t->play) return;
    if (t->wait && --t->wait) return;
    while (guard--) {
        const u8 *p = tw_rom + (t->pos & (ROM_SIZE - 1)); int e = p[0], c = e & 15;
        if (e < 0x50) {
            static const u8 len[5] = { 2, 1, 2, 3, 2 }; int n = len[e >> 4]; if (e >> 4 == 3 && c == 11) n = 2;
            t->pos += (u32)n; if (c < 13 && c != 3 && c != 7) event(s, c, e >> 4, p + 1);
        } else if (e >= 0xd0 && e < 0xe0) { t->pos++; t->wait = (u32)c + 1; return; }
        else if (e >= 0xe0 && e < 0xf0) { t->pos++;
            if (s && c < 13 && !(locked >> c & 1)) { locked |= (u16)(1 << c); if (c < 8) { key(&ch[FMIDX(c)], 0); fm_pan(c, &vo[1][c]); } else if (c == 12) pcm_pos = 0; } }
        else if (e >= 0xf0 && e < 0xf7) { t->pos += 2; if (c != 3) event(s, c, 5, p + 1); }
        else if (e == 0xf8 || e == 0xf9) { t->pos += 3; if (e == 0xf8) fm_reg(p[1], p[2]); }
        else if (e == 0xfa) { t->pos += 2; flags |= p[1]; }
        else if (e == 0xfb) { t->pos += 2; flags &= p[1]; }
        else if (e == 0xfc) t->pos = t->loop;
        else if (e == 0xfd) { t->pos++; t->loop = t->pos; }
        else if (e == 0xfe) { t->pos += 2; t->wait = p[1] ? p[1] : 256; return; }
        else { stop(s); return; }
    }
}
static void psg_tick(void) {
    for (int c = 8; c < 12; c++) {
        Voice *v = &vo[locked >> c & 1][c]; int a = 15, i = c - 8;
        if (v->on && v->env) {
            const u8 *r = tw_rom; int g = 4;
            while (g-- && r[v->env] >= 0xfe) { if (r[v->env] == 0xfe) v->loop = ++v->env; else v->env = v->loop; }
            a = (r[v->env] & 15) + v->vol + z80ram[0x1fe8 + i]; if (a > 15) a = 15;
            if (r[v->env] < 0xfe) v->env++;
        }
        psg.vol[i] = (u8)a;
        if (i < 3) psg.per[i] = v->freq & 0x3ff; else if (psg.noise != (v->freq & 7)) { psg.noise = v->freq & 7; psg.lfsr = 0x8000; }
    }
}
static void power_on(void);
static void command(int c, u32 a) {
    switch (c) {
    case 0x101: power_on(); break;
    case 1: ins_list = a; break;
    case 2: start(1, a); break;
    case 3: if (st[1].play) stop(1); break;
    case 4: start(0, a); break;
    case 5: stop(0); break;
    case 6: if (st[0].pos) st[0].play = 1; break;
    case 8: st[0].play = 0; for (int i = 0; i < 13; i++) if (i != 3 && i != 7) event(0, i, 1, 0); break;
    case 0x100: for (int i = 0; i < 7; i++) if (i != 3) fm_vol(i, &vo[locked >> i & 1][i]); break;       /* volumes changed */
    }
}
/* Commands travel from the game to the sound thread through a ring, so the game never waits for synthesis. */
#define RING 256
static struct { u16 cmd; u32 addr; } ring[RING]; static u32 ring_w, ring_r;
static u8 play_want;                    /* what 0x1ff0 will read once everything queued has been carried out */
static void push(int c, u32 a) {
    u32 w = ring_w; if (w - __atomic_load_n(&ring_r, __ATOMIC_ACQUIRE) >= RING) return;
    ring[w % RING].cmd = (u16)c; ring[w % RING].addr = a; __atomic_store_n(&ring_w, w + 1, __ATOMIC_RELEASE);
}
static void post(int base) {                                    /* base = address of the command byte */
    u32 a = (u32)(z80ram[base - 3] & 0x7f) << 15 | (u32)(z80ram[base - 1] & 0x7f) << 8 | z80ram[base - 2];
    int c = z80ram[base], p = snd_z80_read(0x1ff0);
    play_want = (u8)(c == 2 ? p | 1 : c == 3 ? p & 2 : c == 4 || c == 6 ? p | 2 : c == 5 || c == 8 ? p & 1 : p);
    push(c, a & (ROM_SIZE - 1)); z80ram[base] = 0;
}
static void power_on(void) {
    memset(ch, 0, sizeof ch); memset(&psg, 0, sizeof psg); memset(st, 0, sizeof st); memset(vo, 0, sizeof vo);
    eg_cnt = eg_div = lfo_cnt = ins_list = tick_cnt = pcm_pos = pcm_acc = 0; lfo_on = lfo_rate = lfo_pos = flags = 0; locked = 0;
    for (int c = 0; c < 6; c++) for (int o = 0; o < 4; o++) { ch[c].op[o].lvl = 1023; ch[c].op[o].st = REL; }
    for (int i = 0; i < 4; i++) psg.vol[i] = 15;
    psg.lfsr = 0x8000; tick_len = 16 * (256 - 0xc9); pcm_n = 0x3ff ^ 4;
}
/* the sound thread does the rest when it gets there */
void snd_reset(void) { memset(z80ram, 0, sizeof z80ram); play_want = 0; push(0x101, 0); }
static void init(void) {
    static int done; if (done) return; done = 1;
    for (int i = 0; i < 512; i++) sintab[i] = (u16)lrint(-log2(sin(((i & 256 ? 511 - i : i) + .5) * M_PI / 512)) * 256);
    for (int i = 0; i < 13 * 256; i++) exptab[i] = (s16)lrint(8168 * pow(2, -i / 256.0));
    for (int i = 0; i < 15; i++) psgvol[i] = (s16)lrint(2600 * pow(10, -i / 10.0));
    power_on();
}

/* ======================================================== public side ==== */
u8 snd_z80_read(u32 a) {
    if (a >= 0x4000) return 0;
    a &= 0x1fff;
    if (a == 0x1ff0) return __atomic_load_n(&ring_r, __ATOMIC_ACQUIRE) != ring_w ? play_want : (u8)(st[1].play | st[0].play << 1);
    if (a == 0x1ff2) return flags;
    if (a == 0x1f00) return 0xff;
    return z80ram[a];
}
void snd_z80_write(u32 a, u8 v) { if (a < 0x4000) z80ram[a & 0x1fff] = v; }
void snd_commit(void) {                                         /* 68k released the Z80 bus */
    if (!z80ram[0x1fff] && !z80ram[0x1ffb] && !z80ram[0x1ff1]) { z80ram[0x1ff6] = 0; return; }
    if (z80ram[0x1fff]) post(0x1fff);
    if (z80ram[0x1ffb]) post(0x1ffb);
    if (z80ram[0x1ff1]) { z80ram[0x1ff1] = 0; play_want = snd_z80_read(0x1ff0); push(0x100, 0); }
    z80ram[0x1ff6] = 0;                                         /* queue lock */
}
void snd_psg_write(u8 v) { (void)v; }                           /* only used to silence the chip at boot */
void snd_render(s16 *out, int n) {                              /* interleaved stereo at RATE */
    static const u8 lfo_len[8] = { 108, 77, 71, 67, 62, 44, 8, 5 }, ams_sh[4] = { 8, 3, 1, 0 };
    static const u8 fms_c[8] = { 0, 2, 4, 6, 8, 12, 24, 48 };   /* peak deviation, 1/1024 of the frequency */
    init();
    for (u32 w; ring_r != (w = __atomic_load_n(&ring_w, __ATOMIC_ACQUIRE)); ) {
        command(ring[ring_r % RING].cmd, ring[ring_r % RING].addr); __atomic_store_n(&ring_r, ring_r + 1, __ATOMIC_RELEASE); }
    while (n > 0) {                                             /* one block: until the sequencer or LFO next does something */
        static s32 bl[256], br[256], bp[256]; int m = n < 256 ? n : 256;
        if (++tick_cnt >= tick_len) { tick_cnt = 0; run_stream(0); run_stream(1); psg_tick(); }
        if (lfo_on && ++lfo_cnt >= lfo_len[lfo_rate]) { lfo_cnt = 0; lfo_pos = (lfo_pos + 1) & 127;
            if (!(lfo_pos & 3)) for (int c = 0; c < 6; c++) if (ch[c].fms) {
                int t = lfo_pos & 63, q = t < 32 ? t : 63 - t; if (lfo_pos & 64) q = -q;
                ch_update(&ch[c], ch[c].fnum * fms_c[ch[c].fms] * q / (31 * 1024)); ch[c].dirty = 0; } }
        int k = (int)tick_len - (int)tick_cnt; if (k < 1) k = 1;
        if (m > k) m = k;
        if (lfo_on) { k = lfo_len[lfo_rate] - (int)lfo_cnt; if (k < 1) k = 1; if (m > k) m = k; }
        tick_cnt += (u32)(m - 1); if (lfo_on) lfo_cnt += (u32)(m - 1);
        int tri = lfo_on ? (lfo_pos & 64 ? (lfo_pos & 63) * 2 : (63 - (lfo_pos & 63)) * 2) : 0;
        memset(bl, 0, (size_t)m * 4); memset(br, 0, (size_t)m * 4); memset(bp, 0, (size_t)m * 4);
        for (int c = 0; c < 6; c++) { Ch *h = &ch[c]; int i = 0;
            if (c == 5) for (; i < m && pcm_pos; i++) {
                u8 b = tw_rom[pcm_pos & (ROM_SIZE - 1)]; s32 v = 0;
                if (b == 0xff) pcm_pos = 0;
                else { v = z80ram[0x1fec] ? (b - 128) << 6 : 0; if (++pcm_acc >= 1024u - pcm_n) { pcm_acc = 0; pcm_pos++; } }
                if (h->l) bl[i] += v;
                if (h->r) br[i] += v; }
            ch_block(h, tri >> ams_sh[h->ams], bl, br, i, m, eg_div, eg_cnt); }
        eg_cnt += (eg_div + (u32)m) / 3; eg_div = (eg_div + (u32)m) % 3;
        psg_block(bp, m);
        for (int i = 0; i < m; i++) { s32 l = (bl[i] + bp[i]) * 5 >> 3, r = (br[i] + bp[i]) * 5 >> 3;
            *out++ = (s16)(l > 32767 ? 32767 : l < -32768 ? -32768 : l); *out++ = (s16)(r > 32767 ? 32767 : r < -32768 ? -32768 : r); }
        n -= m;
    }
}
