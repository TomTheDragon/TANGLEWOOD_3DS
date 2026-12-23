/* Runtime for the recompiled TANGLEWOOD code. Game data stays big-endian. */
#pragma once
#include <stdint.h>
#include <string.h>
#ifdef __3DS__
#include <3ds/types.h>
#else
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;
#endif

typedef union { u32 l; u16 w; u8 b; } tw_reg;          /* little-endian hosts only */
typedef struct { tw_reg r[16]; } tw_cpu;
extern tw_cpu cpu;
extern u32 X;
#define D(n) cpu.r[n]
#define A(n) cpu.r[8 + (n)]

#define ROM_SIZE 0x400000u
extern const u8 tw_rom[];
extern u8 tw_ram[0x10000 + 4];

static inline u16 be16(const u8 *p) { u16 v; memcpy(&v, p, 2); return __builtin_bswap16(v); }
static inline u32 be32(const u8 *p) { u32 v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline void pb16(u8 *p, u16 v) { v = __builtin_bswap16(v); memcpy(p, &v, 2); }
static inline void pb32(u8 *p, u32 v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }

u32 io_r8(u32 a); u32 io_r16(u32 a); u32 io_r32(u32 a);
void io_w8(u32 a, u32 v); void io_w16(u32 a, u32 v); void io_w32(u32 a, u32 v);

#define ram_r8(a)  (tw_ram[(a) & 0xffff])
#define ram_r16(a) be16(tw_ram + ((a) & 0xffff))
#define ram_r32(a) be32(tw_ram + ((a) & 0xffff))
#define ram_w8(a, v)  (tw_ram[(a) & 0xffff] = (u8)(v))
#define ram_w16(a, v) pb16(tw_ram + ((a) & 0xffff), (u16)(v))
#define ram_w32(a, v) pb32(tw_ram + ((a) & 0xffff), (v))
#define rom_r8(a)  (tw_rom[a])
#define rom_r16(a) be16(tw_rom + (a))
#define rom_r32(a) be32(tw_rom + (a))

#define TW_READ(n, t) static inline t r##n(u32 a) { a &= 0xffffff; \
    if (a >= 0xE00000) return ram_r##n(a); if (a < ROM_SIZE) return rom_r##n(a); return (t)io_r##n(a); }
TW_READ(8, u8) TW_READ(16, u16) TW_READ(32, u32)
#define TW_WRITE(n) static inline void w##n(u32 a, u32 v) { a &= 0xffffff; \
    if (a >= 0xE00000) ram_w##n(a, v); else io_w##n(a, v); }
TW_WRITE(8) TW_WRITE(16) TW_WRITE(32)

static inline u32 tw_divu(u32 d, u16 s) {
    u32 q; if (!s) return d; q = d / s; return q > 0xffff ? d : (d - q * s) << 16 | q; }
static inline u32 tw_divs(u32 d, u16 s_) {
    s32 s = (s16)s_, q; if (!s || (d == 0x80000000u && s == -1)) return d;
    q = (s32)d / s; if (q != (s16)q) return d;
    return (u32)((s32)d - q * s) << 16 | (u16)q; }

typedef struct { u32 addr; void (*fn)(void); } tw_entry;
extern const tw_entry tw_entries[]; extern const int tw_num_entries;
void tw_call(u32 addr);
void tw_fatal(const char *where) __attribute__((noreturn));
void tw_vsync(void);
extern u32 tw_start_level;       /* testing: level descriptor to start instead */
extern u32 tw_entered;           /* testing: counts level starts */
void tw_level_override(void);
int tw_save(void);                   /* nonzero: saved */
void tw_pause_enter(void); void tw_pause_update(void); void tw_pause_draw(void);     /* save.c */

/* ---- platform side (host/ or ctr/) ---- */
enum { PAD_UP = 1, PAD_DOWN = 2, PAD_LEFT = 4, PAD_RIGHT = 8, PAD_B = 0x10, PAD_C = 0x20, PAD_A = 0x40, PAD_START = 0x80 };
void plat_frame(void);          /* present the finished frame, wait for vblank, poll input */
u8 plat_pad(void);
const char *plat_save_dir(void);
void plat_fatal(const char *msg) __attribute__((noreturn));
void tw_boot(void);             /* never returns */
void tw_reset(void) __attribute__((noreturn));   /* start over, from plat_frame() */

/* ---- vdp ---- */
#define VDP_W 400
#define VDP_H 240
extern u16 vdp_frame[2][VDP_H][VDP_W];  /* Linux host only: RGB565; [1] is the right eye, drawn only if vdp_depth > 0 */
extern int vdp_depth;                   /* pixels plane B is pushed behind the screen, per eye (0..VDP_MAXDEPTH) */
#define VDP_MAXDEPTH 8
extern int vdp_wide;                    /* a level runs, at 400 pixels; otherwise a 320-pixel screen is centred */
extern int vdp_box;                     /* show only the middle 320 pixels (screens before the title) */
/* 3D: a few objects move out of the screen (see vdp.c). Called around the drawing of every object. */
void vdp_front_begin(void); void vdp_front_entity(u32 entity);
void vdp_clear_a(void); void vdp_map_loaded(int plane_b, u32 map);
extern u32 vdp_common;                  /* the most common colour on screen, 0xBBGGRR */
/* bottom screen (panel.c): the text, for a 512x512 texture in the format of gfx_tex, and the colour behind it */
#define PANEL_W 320
#define PANEL_H 240
void panel_draw(u16 *tex); u32 panel_color(void);
extern int vdp_skip;                    /* nonzero: run raster interrupts but do not draw */
void vdp_reset(void); void snd_reset(void);
void vdp_run_frame(void (*hint)(void));
/* the picture, for a GPU: gfx_ops in order, each drawing rectangles from one 512x512 texture (see vdp.c) */
enum { GFX_PLANE_A, GFX_PLANE_B, GFX_EXT_A, GFX_EXT_B, GFX_SPRITES, GFX_TEXTURES };
enum { GFX_FILL, GFX_LAYER, GFX_LAYER_HI, GFX_SPR, GFX_SPR_HI };        /* Sprites: largest z wins */
enum { GFX_ALPHA_LO = 6, GFX_ALPHA_HI = 11 };                           /* of 15. LAYER, SPR: draw above LO; SPR_HI: above HI; LAYER_HI: above 0 */
#define GFX_MAXQUADS 1024
#define GFX_MAXOPS 128
typedef struct { s16 x, y, w, h, u, v, z; } gfx_quad;                   /* textures repeat */
enum { GFX_SCREEN, GFX_BEHIND, GFX_FRONT };                             /* depth */
typedef struct { u8 kind, tex, depth; u16 first, n; u32 color; } gfx_op; /* color: 0xBBGGRR for GFX_FILL */
int gfx_shift(int depth, int eye);      /* how far this moves to the right for the left (0) or right (1) eye */
extern u16 *gfx_tex[GFX_TEXTURES]; extern gfx_quad gfx_quads[]; extern gfx_op gfx_ops[]; extern int gfx_nquads, gfx_nops;
void plat_gfx_begin(void);              /* called before the textures are changed: wait until the GPU no longer reads them */
u16 vdp_read_data(void); u16 vdp_read_status(void);
void vdp_write_data(u16 v); void vdp_write_ctrl(u16 v);

/* ---- sound ---- */
u8 snd_z80_read(u32 a); void snd_z80_write(u32 a, u8 v);
void snd_psg_write(u8 v);
void snd_commit(void);
#define SND_RATE 53267
void snd_render(s16 *stereo, int frames);
