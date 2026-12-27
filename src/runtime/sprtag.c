/*
 * Sprite tags (see sprtag.h). Desert and Jungle Strike write the sprite table
 * straight to the VDP during vblank, so an entry is tagged right after its
 * last word. Urban Strike builds the table in RAM in its main loop and copies
 * it to VRAM during vblank, so its tags wait until that copy.
 *
 * Tests, without a host:
 *   DS_SPRTAG=1          tag sprites whatever g_sprtag_on says
 *   DS_SPRTAG_LOG=file   each frame, the sprites the renderer draws and their
 *                        tags (read by tools/stereo_tags_check.py), and
 *                        last its opaque pixels, one hex digit for four,
 *                        row by row (read by tools/stereo_check.py)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cpu.h"
#include "game.h"
#include "sprtag.h"

#define SPR_MAX      80
#define URBAN_BUFFER 0xFF4A00u      /* the table Urban Strike builds in RAM */

typedef struct {
    spr_tag t;
    uint16_t w[4];                  /* the entry the tag was made for: y, size/link, tile, x */
    uint64_t frame;
    uint8_t set;
} tag_slot;

int g_sprtag_on;
static int force_on = -1;           /* DS_SPRTAG; -1: the environment is not read yet */
static int missed;                  /* the game emitted sprites while tagging was off */
static tag_slot live[SPR_MAX];      /* the table in VRAM */
static tag_slot pending[SPR_MAX];   /* Urban Strike's table in RAM */

static void log_open(const char *path);

static int read_env(void)
{
    const char *e = getenv("DS_SPRTAG");
    force_on = e && atoi(e) != 0;
    if ((e = getenv("DS_SPRTAG_LOG")) != NULL) log_open(e);
    return g_sprtag_on | force_on;
}

/* One test while tagging is off (after the first call, which reads the
 * environment). Turned on again, it starts from a clean table: Urban Strike's
 * first copy would otherwise bring back tags from before the gap. */
static inline int tagging(void)
{
    if (!(g_sprtag_on | force_on) || (force_on < 0 && !read_env())) {
        missed = 1;
        return 0;
    }
    if (missed) sprtag_reset();
    return 1;
}

/* Only ROM and RAM: reading an I/O address could change the machine's state. */
static uint32_t rd16(uint32_t a)
{
    a &= 0xFFFFFF;
    return a < 0x400000 || a >= 0xE00000 ? R16(a) : 0;
}
static uint32_t rd8(uint32_t a) { return (rd16(a & ~1u) >> (a & 1 ? 0 : 8)) & 0xFF; }
static uint32_t rd32(uint32_t a) { return rd16(a) << 16 | rd16(a + 2); }

static uint16_t vram16(uint32_t a) { return (uint16_t)(g_vram[a & 0xFFFF] << 8 | g_vram[(a + 1) & 0xFFFF]); }

/* The sprite table as the renderer finds it (draw_sprites in vdp_render.c). */
static int wide_mode(void) { return (g_vreg[12] & 0x81) != 0; }
static uint32_t table_base(void) { return (uint32_t)(g_vreg[5] & (wide_mode() ? 0x7E : 0x7F)) << 9; }

static void fill(tag_slot *s, int game, uint32_t obj, uint32_t part)
{
    uint32_t pos = rd32(obj + (game == 0 ? 0x28 : 0x22));   /* world x, y, height at +0, +4, +8 */
    spr_tag *t = &s->t;
    t->shadow = (rd8(part + 0x22) & 4) != 0;
    t->screen = game == 0 && (rd8(obj + 0x26) & 0x80);
    if (!t->shadow) t->h = (int16_t)(rd16(pos + 8) + rd16(part + 0x20));
    else t->h = game == 2 ? (int8_t)rd8(obj + 0x2F) : 0;    /* Urban: what the shadow falls on */
    t->gx = (int16_t)rd16(part + 0x1C);
    t->gy = (int16_t)(rd16(part + 0x1E) + (uint32_t)t->h);
    t->obj = obj & 0xFFFFFF;
    t->part = part & 0xFFFFFF;
    s->frame = g_frame;
    s->set = 1;
}

void spr_tag_direct(int game, uint32_t count, uint32_t a0, uint32_t a1)
{
    if (!tagging()) return;
    int i = (int)(count & 0xFFFF) - 1;
    if (i < 0 || i >= SPR_MAX) return;
    for (int k = 0; k < 4; k++) live[i].w[k] = vram16(table_base() + (uint32_t)(i * 8 + k * 2));
    fill(&live[i], game, a0, a1);
}

void spr_tag_buffered(uint32_t a0, uint32_t a1, uint32_t a3)
{
    if (!tagging()) return;
    int i = ((int)(a3 & 0xFFFF) - (int)(URBAN_BUFFER & 0xFFFF)) / 8 - 1;   /* a3 is past the entry */
    if (i < 0 || i >= SPR_MAX) return;
    for (int k = 0; k < 4; k++) pending[i].w[k] = (uint16_t)rd16(URBAN_BUFFER + (uint32_t)(i * 8 + k * 2));
    fill(&pending[i], 2, a0, a1);
}

void spr_tag_commit(void)
{
    if (!tagging()) return;
    memcpy(live, pending, sizeof live);
}

int sprtag_get(int index, spr_tag *out)
{
    if (!tagging() || index < 0 || index >= SPR_MAX) return 0;
    const tag_slot *s = &live[index];
    /* A tag from a later frame was left behind by a state load or a rewind. */
    if (!s->set || s->frame > g_frame) return 0;
    uint32_t e = table_base() + (uint32_t)index * 8;
    /* Not the link byte: Urban Strike clears the last one after the entry is made. */
    if (vram16(e) != s->w[0] || (vram16(e + 2) ^ s->w[1]) >> 8
        || vram16(e + 4) != s->w[2] || vram16(e + 6) != s->w[3]) return 0;
    *out = s->t;
    return 1;
}

void sprtag_drawn(spr_tag t[SPR_MAX], uint8_t set[SPR_MAX])
{
    memset(set, 0, SPR_MAX);
    int max = wide_mode() ? SPR_MAX : 64, index = 0;
    for (int k = 0; k < max; k++) {         /* as in draw_sprites: a list that never ends stops here */
        set[index] = (uint8_t)sprtag_get(index, &t[index]);
        index = g_vram[(table_base() + (uint32_t)index * 8 + 3) & 0xFFFF] & 0x7F;
        if (index == 0 || index >= max) break;
    }
}

void sprtag_reset(void)
{
    memset(live, 0, sizeof live);
    memset(pending, 0, sizeof pending);
    missed = 0;
}

size_t sprtag_size(void) { return sizeof live + sizeof pending; }

void sprtag_save(uint8_t *out)
{
    if (!tagging()) { memset(out, 0, sprtag_size()); return; }
    memcpy(out, live, sizeof live);
    memcpy(out + sizeof live, pending, sizeof pending);
}

void sprtag_load(const uint8_t *in)
{
    memcpy(live, in, sizeof live);
    memcpy(pending, in + sizeof live, sizeof pending);
    missed = 0;
}

/* ---- log for tools/stereo_tags_check.py ---- */

static FILE *log_out;
static void (*next_vblank_cb)(void);

static void log_shape(uint16_t tile, int w, int h)
{
    for (int y = 0; y < h; y++)
        for (int x = 0, bits = 0; x < w; x++) {
            int px = tile & 0x0800 ? w - 1 - x : x, py = tile & 0x1000 ? h - 1 - y : y;
            uint8_t b = g_vram[(((tile + px / 8 * (h / 8) + py / 8) & 0x7FF) * 32 + py % 8 * 4 + px % 8 / 2) & 0xFFFF];
            bits = bits << 1 | ((px & 1 ? b & 15 : b >> 4) != 0);
            if (x % 4 == 3) fputc("0123456789ABCDEF"[bits & 15], log_out);
        }
    fputc('\n', log_out);
}

/* At the start of vblank, when the host renders: the table and the tags are
 * the ones the picture is made from. Installed when the game first emits a
 * sprite, so the log starts with the frame after that. */
static void log_frame(void)
{
    static const game_module *game;
    static vdp_world_plane planes[2];
    if (!game) game = game_identify_rom();
    int play = game && game->ws_active() && game->ws_world(planes, 0, 0);
    int max = wide_mode() ? 80 : 64, width = wide_mode() ? 320 : 256, index = 0;
    fprintf(log_out, "frame %llu play %d table %04X %s\n", (unsigned long long)g_frame, play, (unsigned)table_base(),
            game ? game->id : "?");
    for (int k = 0; k < max; k++) {
        uint32_t e = table_base() + (uint32_t)index * 8;
        uint16_t s = vram16(e + 2), xw = vram16(e + 6);
        int y = (vram16(e) & 0x3FF) - 128, x = (g_ws_ext ? (int16_t)xw : xw & 0x1FF) - 128;
        int w = (((s >> 10) & 3) + 1) * 8, h = (((s >> 8) & 3) + 1) * 8;
        int vis = x + w > -g_ws_ext && x < width + g_ws_ext && y + h > 0 && y < 224;
        spr_tag t;
        fprintf(log_out, "spr %d %d %d %d %d %04X %d ", index, x, y, w, h, vram16(e + 4), vis);
        if (sprtag_get(index, &t))
            fprintf(log_out, "%06X %06X %d %d %d %d %d ", (unsigned)t.obj, (unsigned)t.part, t.gx, t.gy, t.h, t.shadow, t.screen);
        else
            fprintf(log_out, "none ");
        log_shape(vram16(e + 4), w, h);
        index = s & 0x7F;
        if (index == 0 || index >= max) break;
    }
    if (next_vblank_cb) next_vblank_cb();
}

static void log_open(const char *path)
{
    log_out = fopen(path, "w");
    if (!log_out) { perror(path); return; }
    next_vblank_cb = gen_vblank_cb;
    gen_vblank_cb = log_frame;
}
