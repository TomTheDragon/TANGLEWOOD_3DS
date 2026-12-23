/* Memory mapped I/O, interrupts and routines that replace 68k code. */
#include <setjmp.h>
#include "tw68k.h"
#include "game_funcs.h"

tw_cpu cpu; u32 X;
u8 tw_ram[0x10000 + 4];
static u32 hint_handler;        /* what INT_LoadHBlank last installed */
static u8 pad_th;

void tw_call(u32 a) {
    static struct { u32 a; void (*fn)(void); } cache[256];
    a &= 0xffffff;
    unsigned h = (a >> 1 ^ a >> 9) & 255;
    if (cache[h].fn && cache[h].a == a) { cache[h].fn(); return; }
    int lo = 0, hi = tw_num_entries - 1;
    while (lo <= hi) {
        int m = (lo + hi) >> 1;
        if (tw_entries[m].addr == a) { cache[h].a = a; cache[h].fn = tw_entries[m].fn; tw_entries[m].fn(); return; }
        if (tw_entries[m].addr < a) lo = m + 1; else hi = m - 1;
    }
    static char msg[48]; const char *x = "0123456789abcdef"; char *p = msg;
    for (const char *s = "call to unknown address "; *s;) *p++ = *s++;
    for (int i = 20; i >= 0; i -= 4) *p++ = x[a >> i & 15];
    *p = 0; tw_fatal(msg);
}
void tw_fatal(const char *w) { plat_fatal(w); }

static u8 pad_read(void) {      /* active low; TH selects the button group */
    u8 p = plat_pad(), v;
    if (pad_th) v = p & 0x3f;                                   /* C B R L D U */
    else v = (p & 3) | 0x0c | (p & PAD_A ? 0x10 : 0) | (p & PAD_START ? 0x20 : 0);
    return (u8)((~v & 0x3f) | (pad_th ? 0x40 : 0));
}
u32 io_r8(u32 a) {
    a &= 0xffffff;
    if (a >= 0xC00000 && a < 0xC00020) { u16 v = (u16)io_r16(a & ~1u); return a & 1 ? v & 0xff : v >> 8; }
    if (a >= 0xA00000 && a < 0xA10000) return snd_z80_read(a & 0xffff);
    switch (a) {
    case 0xA10001: return 0xA0;         /* overseas, NTSC, no expansion unit, no TMSS */
    case 0xA10003: return pad_read();
    case 0xA10005: return 0x7f;         /* no second pad */
    }
    return 0;                           /* includes 0xA11100: Z80 bus always granted */
}
u32 io_r16(u32 a) {
    a &= 0xffffff;
    if (a >= 0xC00000 && a < 0xC00004) return vdp_read_data();
    if (a >= 0xC00004 && a < 0xC00008) return vdp_read_status();
    if (a >= 0xC00000) return 0;
    return (io_r8(a) << 8 | io_r8(a + 1)) & 0xffff;
}
u32 io_r32(u32 a) { u32 h = io_r16(a); return h << 16 | io_r16(a + 2); }
void io_w8(u32 a, u32 v) {
    a &= 0xffffff; v &= 0xff;
    if (a >= 0xA00000 && a < 0xA10000) snd_z80_write(a & 0xffff, (u8)v);
    else if (a == 0xC00011) snd_psg_write((u8)v);
    else if (a >= 0xC00000 && a < 0xC00008) io_w16(a & ~1u, v * 0x101);
    else if (a == 0xA10003) pad_th = v & 0x40;
}
void io_w16(u32 a, u32 v) {
    a &= 0xffffff;
    if (a >= 0xC00000 && a < 0xC00004) vdp_write_data((u16)v);
    else if (a >= 0xC00004 && a < 0xC00008) vdp_write_ctrl((u16)v);
    else if (a == 0xA11100 && !v) snd_commit();
}
void io_w32(u32 a, u32 v) { io_w16(a, v >> 16); io_w16(a + 2, v & 0xffff); }

/* ---- interrupts ---- */
static void irq(void (*fn)(void), u32 addr) {
    tw_cpu save = cpu; u32 sx = X;
    A(7).l -= 6;
    if (fn) fn(); else tw_call(addr);
    cpu = save; X = sx;
}
static void do_hint(void) { if (hint_handler) irq(0, hint_handler); }
void tw_vsync(void) {
    vdp_run_frame(do_hint);     /* the active display period the 68k would have waited through */
    irq(fn_int_vblank, 0);
    plat_frame();
}

u32 tw_start_level, tw_entered;
void tw_level_override(void) { if (tw_start_level) { ram_w32(SYM_CurrentLevel, tw_start_level); tw_start_level = 0; } }

/* ---- native replacements ---- */
void hook_ram_clear(void) { memset(tw_ram, 0, sizeof tw_ram); }
void hook_int_loadhblank(void) { hint_handler = A(0).l & 0xffffff; }
void hook_sys_detectsystemtype(void) { ram_w8(SYM_system_type, 0); }    /* "genuine hardware" */
void hook_sys_checksum(void) {}
void hook_vdp_writetmss(void) {}

/* The original reuses its loop counter for the terrain flags, so when no dune
 * encloses the player (true at the start of act 7-3) it runs far past the table.
 * in: a1 level, d0 player X:Y   out: d1 left:top, d2 right:bottom */
void hook_wyrmfindsanddune(void) {
    int px = (s16)(D(0).l >> 16), py = (s16)D(0).w, n = r16(A(1).l + SYM_Level_NumTerrainDescs), best = 0x7fffffff;
    u32 t = r32(A(1).l + SYM_Level_TerrainDescAddr);
    D(1).l = D(2).l = 0;
    for (; n > 0; n--, t += 10) {
        if (!(r16(t + 8) & 0x8000)) continue;
        int l = (s16)r16(t) - 16, u = (s16)r16(t + 2) - 16, r = (s16)r16(t + 4) + 16, b = (s16)r16(t + 6) + 16;
        int dx = px < l ? l - px : px > r ? px - r : 0, dy = py < u ? u - py : py > b ? py - b : 0;
        if (dx + dy < best) { best = dx + dy; D(1).l = r32(t); D(2).l = r32(t + 4); }
    }
}

static jmp_buf restart;
void tw_reset(void) { longjmp(restart, 1); }        /* only from plat_frame() */
void tw_boot(void) {
    if (setjmp(restart)) { memset(tw_ram, 0, sizeof tw_ram); hint_handler = 0; pad_th = 0; vdp_reset(); snd_reset(); }     /* as if just started */
    X = 0; memset(&cpu, 0, sizeof cpu);
    A(7).l = rom_r32(0);
    fn_cpu_entrypoint();
    tw_fatal("game loop returned");
}
