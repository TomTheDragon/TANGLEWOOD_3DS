/* Saving. The game itself only has passwords (start of an act) and a checkpoint snapshot in RAM that it
 * reloads when the player dies. A save file holds both, so loading continues at the last checkpoint. */
#include <stdio.h>
#include "tw68k.h"
#include "game_funcs.h"

#define BLOCK SYM_CheckpointSerialiseBlockSize
#define SIZE (24 + BLOCK + 4)
/* big-endian: "TWS1", build id, password, checkpoint (RAM address), save version (0 = no checkpoint yet), 0, block, CRC-32.
 * The snapshot contains RAM addresses, so it is used only by the build that wrote it; the password always works. */

static u32 crc32(const u8 *p, u32 n) { u32 c = ~0u; while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & -(c & 1)); } return ~c; }
static const char *path(const char *ext) { static char b[2][256]; static int i; i ^= 1; snprintf(b[i], sizeof b[i], "%s/save.%s", plat_save_dir(), ext); return b[i]; }
static int read_file(const char *ext, u8 *b) {
    FILE *f = fopen(path(ext), "rb"); if (!f) return 0;
    size_t n = fread(b, 1, SIZE + 1, f); fclose(f);
    return n == SIZE && !memcmp(b, "TWS1", 4) && be32(b + SIZE - 4) == crc32(b, SIZE - 4);
}
static int read_save(u8 *b) { return read_file("dat", b) || read_file("tmp", b) || read_file("bak", b); }
int tw_save(void) {
    static u8 b[SIZE + 1], chk[SIZE + 1]; memset(b, 0, sizeof b);
    memcpy(b, "TWS1", 4); pb32(b + 4, TW_BUILD_ID); pb32(b + 8, ram_r32(SYM_CurrentSavePassword));
    if (ram_r16(SYM_LastSaveVersion)) {
        pb32(b + 12, ram_r32(SYM_LastActivatedCheckpoint)); pb16(b + 16, 1);
        memcpy(b + 24, tw_ram + (SYM_CheckpointSerialiseMemBlock & 0xffff), BLOCK);
    }
    pb32(b + SIZE - 4, crc32(b, SIZE - 4));
    FILE *f = fopen(path("tmp"), "wb"); if (!f) return 0;
    int ok = fwrite(b, 1, SIZE, f) == SIZE; if (fclose(f)) ok = 0;
    if (!ok || !read_file("tmp", chk) || memcmp(b, chk, SIZE)) { remove(path("tmp")); return 0; }
    /* the old save stays as save.bak; at every moment at least one complete file exists */
    if (read_file("dat", chk)) { remove(path("bak")); rename(path("dat"), path("bak")); } else remove(path("dat"));
    return !rename(path("tmp"), path("dat"));
}

/* ---- password screen ---- */
void hook_tw_saveexists(void) { static u8 b[SIZE + 1]; D(0).l = (u32)read_save(b); }
void hook_tw_saveload(void) {
    static u8 b[SIZE + 1]; D(0).l = 0;
    if (!read_save(b)) return;
    int cp = be16(b + 16) && be32(b + 4) == TW_BUILD_ID;
    ram_w32(SYM_CurrentSavePassword, be32(b + 8));
    ram_w32(SYM_LastActivatedCheckpoint, cp ? be32(b + 12) : 0); ram_w16(SYM_LastSaveVersion, cp);
    if (cp) memcpy(tw_ram + (SYM_CheckpointSerialiseMemBlock & 0xffff), b + 24, BLOCK);
    D(0).l = 1;
}

/* ---- pause screen ---- */
static u8 prev; static const char *text;
static void sfx(u32 a) { tw_cpu save = cpu; A(0).l = a; A(7).l -= 4; fn_snd_playsfx(); cpu = save; }
void tw_pause_enter(void) { prev = 0xff; text = "A: Save game"; }
void tw_pause_update(void) {
    u8 p = plat_pad();
    if (p == PAD_B && !(prev & PAD_B)) {                        /* alone: with others it is the reset combination */
        int ok = tw_save(); text = ok ? "Game saved" : "Saving failed!"; sfx(ok ? SYM_SFX_Checkpoint : SYM_SFX_UI_Move);
    }
    prev = p;
}
void tw_pause_draw(void) {                                      /* one line below the password */
    tw_cpu save = cpu; u32 x = 128 + SYM_PauseText_PasswordPosX, y = 128 + SYM_PauseText_PasswordPosY + 8;
    for (const char *s = text; s && *s; s++, x += 8) {
        if (*s == ' ') continue;
        if (ram_r16(SYM_next_sprite_index) >= SYM_vdp_max_sprites - 1) break;
        D(0).l = 0; D(1).l = x << 16 | y; D(2).l = (u32)(ram_r16(SYM_vram_addr_systemfont) >> 5) + (u32)(*s - 0x20);
        D(3).l = SYM_PauseText_FontPaletteId << 13 | 0x8000; A(7).l -= 4; fn_spr_addsubsprite();
    }
    cpu = save;
}
