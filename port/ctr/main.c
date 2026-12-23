/* Nintendo 3DS platform layer (libctru): screen, buttons, sound thread, frame pacing. */
#include <3ds.h>
#include <citro3d.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include "tw68k.h"
#include "gfx_shbin.h"
/* libctru has its own u8..s64 typedefs; they are compatible with ours */

u32 __stacksize__ = 256 * 1024;          /* libctru's default of 32 KB is too tight for the game code */

#define DEPTH 6                          /* background shift per eye at full 3D slider, in pixels; leaves, rain etc. get half of it, towards the viewer */
#define SND_FRAMES 1024
#define SND_BUFS 4
static LightEvent snd_event;
static ndspWaveBuf wbuf[SND_BUFS]; static s16 *snd_mem; static Thread snd_thread; static volatile bool quitting;
static bool have_sound; static u8 pad; static int late;

static void snd_cb(void *u) { (void)u; LightEvent_Signal(&snd_event); }
static void snd_main(void *u) {
    (void)u;
    while (!quitting) {
        for (int i = 0; i < SND_BUFS; i++) if (wbuf[i].status == NDSP_WBUF_DONE || wbuf[i].status == NDSP_WBUF_FREE) {
            snd_render(wbuf[i].data_pcm16, SND_FRAMES);
            DSP_FlushDataCache(wbuf[i].data_pcm16, SND_FRAMES * 4); ndspChnWaveBufAdd(0, &wbuf[i]);
        }
        LightEvent_Wait(&snd_event);
    }
}
static void snd_start(void) {
    if (R_FAILED(ndspInit())) return;       /* no DSP firmware dump: play silently */
    snd_mem = linearAlloc(SND_FRAMES * SND_BUFS * 4); if (!snd_mem) { ndspExit(); return; }
    ndspSetOutputMode(NDSP_OUTPUT_STEREO); ndspChnReset(0); ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
    ndspChnSetRate(0, SND_RATE); ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
    float mix[12] = { 1, 1 }; ndspChnSetMix(0, mix);
    for (int i = 0; i < SND_BUFS; i++) { wbuf[i].data_pcm16 = snd_mem + i * SND_FRAMES * 2; wbuf[i].nsamples = SND_FRAMES; }
    ndspSetCallback(snd_cb, 0);
    bool n3 = false; APT_CheckNew3DS(&n3); s32 prio = 0x30; svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    snd_thread = threadCreate(snd_main, 0, 32 * 1024, prio - 1, n3 ? 2 : 1, false);     /* spare core if allowed */
    if (!snd_thread) snd_thread = threadCreate(snd_main, 0, 32 * 1024, prio - 1, -2, false);
    have_sound = snd_thread != 0;
}
static void gpu_stop(void);
static void shutdown_all(void) {
    quitting = true;
    if (have_sound) { LightEvent_Signal(&snd_event); threadJoin(snd_thread, U64_MAX); threadFree(snd_thread); }
    if (snd_mem) { ndspExit(); linearFree(snd_mem); }
    gpu_stop(); gfxExit(); exit(0);
}
/* ---- picture ---- draws the rectangles made by runtime/vdp.c with the GPU */
typedef struct { s16 x, y, z, w, u, v; } vertex;
#define EXTRA 24                         /* rectangles for the bottom screen */
static C3D_RenderTarget *target[2], *bottom; static C3D_Tex tex[GFX_TEXTURES], panel, blur[7]; static C3D_RenderTarget *blur_to[7]; static vertex *vbo; static bool gpu_on, in_frame;
static DVLB_s *dvlb; static shaderProgram_s prog; static int u_proj, u_shift;
static void gpu_start(void) {
    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE); gpu_on = true;
    for (int i = 0; i < 2; i++) { target[i] = C3D_RenderTargetCreate(240, 400, GPU_RB_RGB565, GPU_RB_DEPTH16);
        if (!target[i]) plat_fatal("out of video memory");
        C3D_RenderTargetSetOutput(target[i], GFX_TOP, i ? GFX_RIGHT : GFX_LEFT, GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGB565) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB565)); }
    bottom = C3D_RenderTargetCreate(240, 320, GPU_RB_RGBA8, -1); if (!bottom) plat_fatal("out of video memory");
    C3D_RenderTargetSetOutput(bottom, GFX_BOTTOM, GFX_LEFT, GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8));
    dvlb = DVLB_ParseFile((u32 *)gfx_shbin, gfx_shbin_size); shaderProgramInit(&prog); shaderProgramSetVsh(&prog, &dvlb->DVLE[0]); C3D_BindProgram(&prog);
    u_proj = shaderInstanceGetUniformLocation(prog.vertexShader, "proj"); u_shift = shaderInstanceGetUniformLocation(prog.vertexShader, "shift");
    vbo = linearAlloc((GFX_MAXQUADS + EXTRA) * 6 * sizeof *vbo); if (!vbo) plat_fatal("out of memory");
    for (int i = 0; i < GFX_TEXTURES; i++) { if (!C3D_TexInit(&tex[i], 512, 512, GPU_RGBA4)) plat_fatal("out of memory");
        memset(tex[i].data, 0, tex[i].size); gfx_tex[i] = tex[i].data;
        C3D_TexSetFilter(&tex[i], GPU_NEAREST, GPU_NEAREST); C3D_TexSetWrap(&tex[i], GPU_REPEAT, GPU_REPEAT); }
    if (!C3D_TexInit(&panel, 512, 512, GPU_RGBA4)) plat_fatal("out of memory");
    memset(panel.data, 0, panel.size); panel_draw(panel.data); C3D_TexFlush(&panel); C3D_TexSetFilter(&panel, GPU_NEAREST, GPU_NEAREST);
    for (int i = 0; i < 7; i++) { static const u16 w[7] = { 512, 256, 128, 64, 32, 128, 128 };
        if (!C3D_TexInitVRAM(&blur[i], w[i], w[i] / 2, i ? GPU_RGBA8 : GPU_RGB565) || !(blur_to[i] = C3D_RenderTargetCreateFromTex(&blur[i], GPU_TEXFACE_2D, 0, -1))) plat_fatal("out of video memory");
        C3D_TexSetFilter(&blur[i], GPU_LINEAR, GPU_LINEAR); C3D_TexSetWrap(&blur[i], GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE); }
    C3D_AttrInfo *at = C3D_GetAttrInfo(); AttrInfo_Init(at); AttrInfo_AddLoader(at, 0, GPU_SHORT, 4); AttrInfo_AddLoader(at, 1, GPU_SHORT, 2);
    C3D_BufInfo *bu = C3D_GetBufInfo(); BufInfo_Init(bu); BufInfo_Add(bu, vbo, sizeof *vbo, 2, 0x10);
    C3D_CullFace(GPU_CULL_NONE); C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
}
static void gpu_stop(void) { if (!gpu_on) return; gpu_on = false; if (in_frame) { C3D_FrameEnd(0); in_frame = false; } C3D_Fini(); }
void plat_gfx_begin(void) {
    if (!in_frame) { C3D_FrameBegin(0); in_frame = true; }
}
static void use_fill(u32 color) { C3D_TexEnv *t = C3D_GetTexEnv(0); C3D_TexEnvInit(t); C3D_TexEnvSrc(t, C3D_Both, GPU_CONSTANT, 0, 0); C3D_TexEnvFunc(t, C3D_Both, GPU_REPLACE); C3D_TexEnvColor(t, color | 0xff000000); }
static void use_tex(C3D_Tex *x) {            /* colours are stored as 0..14 of 15: stretch them to the full range */
    C3D_TexEnv *t = C3D_GetTexEnv(0); C3D_TexEnvInit(t); C3D_TexBind(0, x);
    C3D_TexEnvSrc(t, C3D_RGB, GPU_TEXTURE0, GPU_CONSTANT, GPU_TEXTURE0); C3D_TexEnvFunc(t, C3D_RGB, GPU_MULTIPLY_ADD);
    C3D_TexEnvSrc(t, C3D_Alpha, GPU_TEXTURE0, 0, 0); C3D_TexEnvFunc(t, C3D_Alpha, GPU_REPLACE); C3D_TexEnvColor(t, 0xff121212);
}
static vertex *put(vertex *v, const gfx_quad *q) {
    s16 x1 = q->x + q->w, y1 = q->y + q->h, u1 = q->u + q->w, v1 = q->v + q->h;
    v[0] = (vertex){ q->x, q->y, q->z, 1, q->u, q->v }; v[1] = v[3] = (vertex){ x1, q->y, q->z, 1, u1, q->v };
    v[2] = v[4] = (vertex){ q->x, y1, q->z, 1, q->u, v1 }; v[5] = (vertex){ x1, y1, q->z, 1, u1, v1 };
    return v + 6;
}
static void draw_ops(int eye) {              /* eye < 0: only the background */
    for (const gfx_op *o = gfx_ops, *e = o + gfx_nops; o < e; o++) {
        if (eye < 0 && !gfx_is_back(o)) continue;
        int alpha = o->kind == GFX_LAYER_HI ? 0 : o->kind == GFX_SPR_HI ? GFX_ALPHA_HI : GFX_ALPHA_LO;
        C3D_FVUnifSet(GPU_VERTEX_SHADER, u_shift, eye < 0 ? 0 : (float)gfx_shift(o->depth, eye), 0, 0, 0);
        if (o->kind == GFX_FILL) use_fill(o->color); else use_tex(&tex[o->tex]);
        C3D_AlphaTest(o->kind != GFX_FILL, GPU_GREATER, alpha * 17);
        if (o->kind == GFX_SPR) C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
        else if (o->kind == GFX_SPR_HI) C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
        else C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
        C3D_DrawArrays(GPU_TRIANGLES, o->first * 6, o->n * 6);
    }
}
static void draw_eye(int eye) {
    C3D_Mtx m; Mtx_OrthoTilt(&m, 0, VDP_W, VDP_H, 0, 0, 1, true);
    C3D_RenderTargetClear(target[eye], C3D_CLEAR_ALL, 0, 0); C3D_FrameDrawOn(target[eye]);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_proj, &m); draw_ops(eye);
}
/* ---- bottom screen ---- the background of the top screen, strongly blurred, behind the text.
   blur[0]: the background as it is; [1]-[4]: each half the size of the one before; from there back up in two steps, [3] and [5],
   each the average of four shifted copies; [6]: fades from picture to picture. Texture coordinates run from 0 to 512 on all of them. */
static int extra;                           /* rectangles used so far */
static void rect(int x0, int y0, int x1, int y1, int u0, int v0, int u1, int v1) {      /* draws it, too */
    if (extra >= EXTRA) return;
    int n = (GFX_MAXQUADS + extra++) * 6; vertex *v = vbo + n;
#define V(x, y, u, w) (vertex){ (s16)(x), (s16)(y), 0, 1, (s16)(u), (s16)(w) }
    v[0] = V(x0, y0, u0, v0); v[1] = v[3] = V(x1, y0, u1, v0); v[2] = v[4] = V(x0, y1, u0, v1); v[5] = V(x1, y1, u1, v1);
    C3D_DrawArrays(GPU_TRIANGLES, n, 6);
}
static void draw_to(C3D_RenderTarget *t, int w, int h, bool screen) {
    C3D_Mtx m; if (screen) Mtx_OrthoTilt(&m, 0, w, h, 0, 0, 1, true); else Mtx_Ortho(&m, 0, w, h, 0, 0, 1, true);
    C3D_FrameDrawOn(t); C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_proj, &m); C3D_FVUnifSet(GPU_VERTEX_SHADER, u_shift, 0, 0, 0, 0);
}
static void use_plain(C3D_Tex *x, int bright) {
    C3D_TexEnv *t = C3D_GetTexEnv(0); C3D_TexEnvInit(t); C3D_TexBind(0, x);
    C3D_TexEnvSrc(t, C3D_Both, GPU_TEXTURE0, GPU_CONSTANT, 0); C3D_TexEnvFunc(t, C3D_Both, GPU_MODULATE); C3D_TexEnvColor(t, 0xff000000 | (u32)bright * 0x10101);
}
static void blend(int a) {                  /* of 255: how much of the new picture; 255: all of it */
    C3D_BlendingColor((u32)a << 24);
    if (a < 255) C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_CONSTANT_ALPHA, GPU_ONE_MINUS_CONSTANT_ALPHA, GPU_CONSTANT_ALPHA, GPU_ONE_MINUS_CONSTANT_ALPHA);
    else C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
}
static void soften(int from, int to) {      /* blur[from] to blur[to], with four copies shifted by one pixel each way */
    int du = 512 / blur[from].width, dv = 512 / blur[from].height; static const u8 part[4] = { 255, 128, 85, 64 };
    draw_to(blur_to[to], 512, 512, false); use_plain(&blur[from], 255);
    for (int i = 0; i < 4; i++) { int u = i & 1 ? du : -du, v = i & 2 ? dv : -dv; blend(part[i]); rect(0, 0, 512, 512, u, v, 512 + u, 512 + v); }
    blend(255);
}
static void draw_bottom(void) {              /* for every second picture */
    static u8 turn, any; if (turn++ & 1) return;
    extra = 0; draw_to(blur_to[0], 512, 256, false); draw_ops(-1);
    C3D_AlphaTest(false, GPU_GREATER, 0); C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    /* half size, and what lies beyond the picture is filled with its edges */
    const int x0 = vdp_box ? (VDP_W - PANEL_W) / 2 : 0, x1 = VDP_W - x0;
    const int x[4] = { 0, x0, x1, 512 }, u[3][2] = { { x0 + 1, x0 + 1 }, { x0, x1 }, { x1 - 1, x1 - 1 } };
    draw_to(blur_to[1], 512, 256, false); use_plain(&blur[0], 255);
    for (int i = x0 ? 0 : 1; i < 3; i++) { rect(x[i], 0, x[i + 1], VDP_H, u[i][0], 0, u[i][1], VDP_H * 2); rect(x[i], VDP_H, x[i + 1], 256, u[i][0], VDP_H * 2 - 2, u[i][1], VDP_H * 2 - 2); }
    for (int i = 1; i < 4; i++) { draw_to(blur_to[i + 1], 512, 512, false); use_plain(&blur[i], 255); rect(0, 0, 512, 512, 0, 0, 512, 512); }
    soften(4, 3); soften(3, 5);
    draw_to(blur_to[6], 512, 512, false); use_plain(&blur[5], 255); blend(any ? 100 : 255); rect(0, 0, 512, 512, 0, 0, 512, 512); blend(255); any = 1;
    draw_to(bottom, PANEL_W, PANEL_H, true); use_plain(&blur[6], 128);          /* half as bright, for the text */
    rect(0, 0, PANEL_W, PANEL_H, (VDP_W - PANEL_W) / 2, 0, (VDP_W + PANEL_W) / 2, PANEL_H * 2);
    use_tex(&panel); C3D_AlphaTest(true, GPU_GREATER, 0); rect(0, 0, PANEL_W, PANEL_H, 0, 0, PANEL_W, PANEL_H);
}
static void present(void) {
    vertex *v = vbo;
    for (const gfx_quad *q = gfx_quads, *e = q + gfx_nquads; q < e; q++) v = put(v, q);
    draw_eye(0); if (vdp_depth) draw_eye(1);
    draw_bottom();
    C3D_FrameEnd(0); in_frame = false;          /* also writes all textures back from the CPU cache */
}
void plat_frame(void) {
    bool drew = !vdp_skip;
    if (!aptMainLoop()) shutdown_all();
    if (drew && in_frame) present();
    vdp_depth = (int)(osGet3DSliderState() * DEPTH + 0.5f);     /* 0 with the slider down and on a 2DS */
    /* Game speed is tied to frames: if one took too long, skip drawing the next (never two in a row). */
    static u64 due; u64 t = svcGetSystemTick(); const u64 per = SYSCLOCK_ARM11 / 60;
    if (!due || t > due + per * 6) due = t;
    due += per; late = t > due;
    vdp_skip = late && drew;
    if (!late) gspWaitForVBlank();
    hidScanInput(); u32 k = hidKeysHeld(); u8 p = 0;
    if (k & KEY_UP) p |= PAD_UP;
    if (k & KEY_DOWN) p |= PAD_DOWN;
    if (k & KEY_LEFT) p |= PAD_LEFT;
    if (k & KEY_RIGHT) p |= PAD_RIGHT;
    if (k & (KEY_Y | KEY_X)) p |= PAD_A;    /* interact */
    if (k & KEY_B) p |= PAD_C;              /* jump */
    if (k & KEY_A) p |= PAD_B;              /* colour power */
    if (k & KEY_START) p |= PAD_START;
    static bool held; const u32 combo = KEY_L | KEY_R | KEY_START;
    if (held || (k & combo) == combo) p &= (u8)~PAD_START;          /* neither pauses nor skips the logos */
    pad = p;
    if (held && !(k & KEY_START)) held = false;
    if (!held && (k & combo) == combo) { held = true; pad = 0; tw_reset(); }
    if ((k & (KEY_L | KEY_R | KEY_SELECT)) == (KEY_L | KEY_R | KEY_SELECT)) shutdown_all();
}
u8 plat_pad(void) { return pad; }
const char *plat_save_dir(void) { mkdir("sdmc:/3ds", 0777); mkdir("sdmc:/3ds/tanglewood", 0777); return "sdmc:/3ds/tanglewood"; }
void plat_fatal(const char *m) {
    gpu_stop(); consoleInit(GFX_BOTTOM, NULL); printf("\n TANGLEWOOD stopped:\n\n %s\n\n START: exit\n", m);
    while (aptMainLoop()) { hidScanInput(); if (hidKeysDown() & KEY_START) break; gspWaitForVBlank(); }
    shutdown_all(); for (;;);
}
int main(void) {
    osSetSpeedupEnable(true);               /* New 3DS: 804 MHz */
    if (R_FAILED(APT_SetAppCpuTimeLimit(60))) APT_SetAppCpuTimeLimit(30);      /* Old 3DS: lets the sound thread use core 1 */
    gfxInit(GSP_RGB565_OES, GSP_BGR8_OES, false); gfxSetDoubleBuffering(GFX_TOP, true); gfxSetDoubleBuffering(GFX_BOTTOM, true); gfxSet3D(true);
    gpu_start(); LightEvent_Init(&snd_event, RESET_ONESHOT);
    snd_start();
    tw_boot();
}
