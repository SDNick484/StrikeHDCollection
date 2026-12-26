/* Tests of the stereo composition, with the real renderer and a made-up
 * scene. The ordinary frame (or the HD frame) is the reference: each eye
 * must be that picture enlarged, moved, and cropped, and nothing else. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "genesis.h"
#include "vdp_render.h"
#include "stereo_depth.h"

/* Not assert(): the checks must run in Release builds too. */
#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c); \
    exit(1); } } while (0)

/* The VDP state the renderer reads; genesis.c defines it in the game. */
uint8_t  g_vram[0x10000];
uint16_t g_cram[64];
uint16_t g_vsram[40];
uint8_t  g_vreg[32];

#define PLANE_A 0xC000
#define PLANE_B 0xE000
#define SPRITES 0xB800
#define HSCROLL 0xBC00
#define BACK    16              /* backdrop: colour 0 of palette 1, which no layer can draw */
#define TILES   24              /* made-up patterns 1..TILES */
#define EXT     16
#define UNSET   0x12345678u     /* never a rendered colour (alpha is 0xFF there) */

static uint32_t seed;
static int rnd(int n)
{
    seed = seed * 1103515245u + 12345u;
    return (int)((seed >> 16) % (uint32_t)n);
}

static void put16(uint32_t a, int v) { g_vram[a] = (uint8_t)(v >> 8); g_vram[a + 1] = (uint8_t)v; }

static int entry(int tile, int pal, int pri, int flips) { return tile | flips << 11 | pal << 13 | pri << 15; }

static void put_sprite(int k, int x, int y, int w, int h, int ent, int link)
{
    uint32_t e = SPRITES + (uint32_t)k * 8;
    put16(e, y + 128);
    put16(e + 2, (w - 1) << 10 | (h - 1) << 8 | link);
    put16(e + 4, ent);
    put16(e + 6, x + 128);
}

static void solid_tile(int tile, int idx) { memset(g_vram + tile * 32, idx * 0x11, 32); }

/* H40, display on, empty planes, no sprites, 64 different colours. */
static void clear_scene(void)
{
    memset(g_vram, 0, sizeof g_vram);
    memset(g_vsram, 0, sizeof g_vsram);
    memset(g_vreg, 0, sizeof g_vreg);
    g_vreg[1] = 0x40;
    g_vreg[2] = PLANE_A >> 10;
    g_vreg[4] = PLANE_B >> 13;
    g_vreg[5] = SPRITES >> 9;
    g_vreg[7] = BACK;
    g_vreg[11] = 3;             /* scroll each line by itself */
    g_vreg[12] = 0x81;
    g_vreg[13] = HSCROLL >> 10;
    g_vreg[16] = 0x01;          /* 64x32 cells */
    for (int i = 0; i < 64; i++)
        g_cram[i] = (uint16_t)((i & 7) << 1 | (i >> 3) << 5 | ((i * 5 + 3) & 7) << 9);
}

/* Every kind of overlap: noisy patterns with holes, flips, all palettes, both
 * priorities, a different scroll on each line, and 80 sprites. */
static void busy_scene(int shadow)
{
    clear_scene();
    seed = 1;
    if (shadow) g_vreg[12] |= 0x08;
    for (int t = 1; t <= TILES; t++)
        for (int i = 0; i < 64; i++) {
            int idx = rnd(4) ? 1 + rnd(15) : 0;
            g_vram[t * 32 + i / 2] |= (uint8_t)(i & 1 ? idx : idx << 4);
        }
    for (int c = 0; c < 64 * 32; c++) {
        put16(PLANE_A + (uint32_t)c * 2, rnd(3) ? 0 : entry(1 + rnd(TILES), rnd(4), rnd(2), rnd(4)));
        put16(PLANE_B + (uint32_t)c * 2, rnd(8) ? entry(1 + rnd(TILES), rnd(4), rnd(3) == 0, rnd(4)) : 0);
    }
    for (int l = 0; l < VDP_H; l++) {
        put16(HSCROLL + (uint32_t)l * 4, rnd(512));
        put16(HSCROLL + (uint32_t)l * 4 + 2, rnd(512));
    }
    g_vsram[0] = 13; g_vsram[1] = 5;
    for (int k = 0; k < 80; k++)
        put_sprite(k, rnd(350) - 20, rnd(230) - 8, 1 + rnd(4), 1 + rnd(4),
                   entry(1 + rnd(TILES - 15), rnd(4), rnd(2), rnd(4)), k < 79 ? k + 1 : 0);
}

static uint32_t low[VDP_MAX_W * VDP_H];     /* the ordinary frame */

/* Both eyes, allocated to the exact size so that a memory checker sees any
 * write past the end. The pitch is wider than the picture by GAP pixels. */
#define GAP 5
typedef struct { uint32_t *fb[2]; int w, h, pitch; size_t total; } eyes;

static eyes eyes_new(int n, int crop, int scale)
{
    eyes e;
    e.w = (n - 2 * crop) * scale;
    e.h = VDP_H * scale;
    e.pitch = e.w + GAP;
    e.total = (size_t)e.pitch * (size_t)(e.h - 1) + (size_t)e.w;
    for (int k = 0; k < 2; k++) {
        e.fb[k] = malloc(e.total * sizeof(uint32_t));
        CHECK(e.fb[k]);
        for (size_t i = 0; i < e.total; i++) e.fb[k][i] = UNSET;
    }
    return e;
}

static void eyes_free(eyes *e) { free(e->fb[0]); free(e->fb[1]); }

static int eyes_untouched(const eyes *e)
{
    for (int k = 0; k < 2; k++)
        for (size_t i = 0; i < e->total; i++)
            if (e->fb[k][i] != UNSET) return 0;
    return 1;
}

/* The picture both eyes start from: the ordinary frame enlarged, or the HD frame. */
typedef struct { const uint32_t *px; int pitch, div, n, scale; } source;

/* What is wanted where the source runs out: 0 = the backdrop (vdp_stereo.bare). */
static uint32_t bare;

static uint32_t source_at(const source *s, int X, int Y)
{
    if (X < 0 || X >= s->n * s->scale) return bare ? bare : vdp_color(g_cram[BACK]);
    return s->px[(size_t)(Y / s->div) * (size_t)s->pitch + (size_t)(X / s->div)];
}

/* Each eye is the source moved by its share of the line's disparity, minus the crop. */
static void check_eyes(const eyes *e, const source *s, int crop, const int16_t *disp, int at)
{
    for (int eye = 0; eye < 2; eye++)
        for (int Y = 0; Y < e->h; Y++) {
            const uint32_t *row = e->fb[eye] + (size_t)Y * (size_t)e->pitch;
            int shift = stereo_eye_shift(disp[Y / s->scale], eye);
            for (int X = 0; X < e->w; X++) {
                uint32_t want = source_at(s, X + crop * s->scale - shift, Y);
                if (row[X] == want) continue;
                fprintf(stderr, "line %d: eye %d at (%d, %d) is %08x, want %08x (scale %d, crop %d, disparity %d)\n",
                        at, eye, X, Y, (unsigned)row[X], (unsigned)want, s->scale, crop, disp[Y / s->scale]);
                exit(1);
            }
            if (Y < e->h - 1)
                for (int X = e->w; X < e->pitch; X++) CHECK(row[X] == UNSET);
        }
}

static void flat_table(int16_t *t, int d) { for (int l = 0; l < VDP_H; l++) t[l] = (int16_t)d; }

/* Uneven pieces, last lines first: no line may depend on another. */
static int pieces;
static void split(void (*fn)(void *ctx, int l0, int l1), void *ctx, int n)
{
    for (int l1 = n; l1 > 0; l1 -= 37) {
        fn(ctx, l1 > 37 ? l1 - 37 : 0, l1);
        pieces++;
    }
}

/* Planes in world coordinates for run_plain, as the host's wide views use; NULL = from VRAM. */
static const vdp_world_plane *worlds[2];

/* Render with stereo and no HD pack, and check both eyes and the ordinary frame. */
static void run_plain(int ext, int crop, int scale, const int16_t *disp,
                      void (*parallel)(void (*)(void *, int, int), void *, int), int at)
{
    static uint32_t ref[VDP_MAX_W * VDP_H];
    vdp_render_opts o = { 0 };
    o.ext_left = o.ext_right = ext;
    o.world[0] = worlds[0]; o.world[1] = worlds[1];
    o.wide_sprites = worlds[0] != NULL;
    int n = 320 + 2 * ext;
    if (n > VDP_MAX_W) n = VDP_MAX_W;
    memset(ref, 0, sizeof ref);
    vdp_render(ref, VDP_MAX_W, &o);

    eyes e = eyes_new(n, crop, scale);
    vdp_stereo st = { scale, crop, disp, { e.fb[0], e.fb[1] }, e.pitch, bare };
    o.stereo = &st;
    o.parallel = parallel;
    memset(low, 0, sizeof low);
    vdp_render(low, VDP_MAX_W, &o);
    CHECK(!memcmp(low, ref, sizeof low));
    source s = { ref, VDP_MAX_W, scale, n, scale };
    check_eyes(&e, &s, crop, disp, at);
    eyes_free(&e);
}

/* The frame is the same before any stereo code has run, with it, and after it. */
static void test_ordinary_frame(void)
{
    static uint32_t first[VDP_MAX_W * VDP_H];
    vdp_render_opts o = { 0 };
    o.ext_left = o.ext_right = EXT;
    busy_scene(0);
    vdp_render(first, VDP_MAX_W, &o);

    /* the scene must be worth testing with: many colours, few repeats */
    int same = 0;
    for (int y = 0; y < VDP_H; y++)
        for (int x = 1; x < 320 + 2 * EXT; x++)
            same += first[y * VDP_MAX_W + x] == first[y * VDP_MAX_W + x - 1];
    CHECK(same < VDP_H * 320 / 4);

    int16_t disp[VDP_H];
    flat_table(disp, 9);
    eyes e = eyes_new(320 + 2 * EXT, 4, 4);
    vdp_stereo st = { 4, 4, disp, { e.fb[0], e.fb[1] }, e.pitch, 0 };
    o.stereo = &st;
    vdp_render(low, VDP_MAX_W, &o);
    CHECK(!memcmp(low, first, sizeof low));
    CHECK(!eyes_untouched(&e));
    o.stereo = NULL;
    memset(low, 0, sizeof low);
    vdp_render(low, VDP_MAX_W, &o);
    CHECK(!memcmp(low, first, sizeof low));
    eyes_free(&e);
}

static void test_shifts(void)
{
    static const int ds[] = { 0, 1, 6, 7, -7, 16, -20 };
    int16_t disp[VDP_H];
    for (int shadow = 0; shadow < 2; shadow++)
        for (int S = 1; S <= 4; S++) {
            const int crop = 10 / S + 1;    /* covers the largest shift below */
            busy_scene(shadow);
            flat_table(disp, 0);
            run_plain(EXT, 0, S, disp, NULL, __LINE__);
            for (int i = 0; i < (int)(sizeof ds / sizeof *ds); i++) {
                flat_table(disp, ds[i]);
                run_plain(EXT, crop, S, disp, NULL, __LINE__);
            }
            /* a tilted ground, from behind the screen to in front of it */
            stereo_params p = { 320, S, STEREO_STRENGTH_MAX, 50 };
            stereo_line_table(&p, disp);
            CHECK(disp[0] > 0 && disp[VDP_H - 1] < 0);
            run_plain(EXT, stereo_margin_px(&p), S, disp, NULL, __LINE__);
            /* neighbouring lines that move in opposite directions */
            for (int l = 0; l < VDP_H; l++) disp[l] = (int16_t)(l & 1 ? 11 : -6);
            run_plain(EXT, crop, S, disp, NULL, __LINE__);
        }
}

/* With no margin the picture runs out, and what is missing is backdrop. */
static void test_no_margin(void)
{
    int16_t disp[VDP_H];
    busy_scene(0);
    flat_table(disp, 30);
    run_plain(0, 0, 4, disp, NULL, __LINE__);
    flat_table(disp, -31);
    run_plain(0, 0, 2, disp, NULL, __LINE__);
    flat_table(disp, 5000);                 /* moved out altogether */
    run_plain(0, 0, 4, disp, NULL, __LINE__);
    /* the test aid: what is missing, and nothing else, in a colour of its own */
    bare = 0xFFFF01FEu;
    flat_table(disp, 30);
    run_plain(0, 3, 4, disp, NULL, __LINE__);
    run_plain(0, 0, 4, disp, NULL, __LINE__);
    bare = 0;
}

/* As wide as the renderer goes, and a request for more. */
static void test_widest(void)
{
    int16_t disp[VDP_H];
    busy_scene(0);
    flat_table(disp, 13);
    run_plain(352, 8, 4, disp, NULL, __LINE__);
    run_plain(400, 8, 4, disp, NULL, __LINE__);
}

/* Wider than the VRAM planes allow: the planes come from world buffers, with
 * empty cells and with parts of the view outside the buffer. */
static void test_world_planes(void)
{
    enum { CW = 64, CH = 24, WIDE = 120 };
    static uint16_t cells[2][CW * CH];
    static uint32_t from_vram[VDP_MAX_W * VDP_H];
    const int n = 320 + 2 * WIDE;
    int16_t disp[VDP_H];
    busy_scene(0);
    for (int p = 0; p < 2; p++)
        for (int c = 0; c < CW * CH; c++)
            cells[p][c] = (uint16_t)(rnd(p ? 8 : 3) ? entry(1 + rnd(TILES), rnd(4), rnd(2), rnd(4)) : 0xFFFF);
    /* sprites beyond the reach of 9-bit positions, both sides */
    put_sprite(0, -115, 40, 4, 4, entry(1, 1, 1, 0), 1);
    put_sprite(1, 400, 60, 4, 4, entry(2, 2, 1, 0), 2);
    /* the view is 70 cells wide and 28 high, so the buffers end inside it */
    const vdp_world_plane a = { cells[0], 100, 50, CW, CH, 100 * 8 + WIDE - 11, 50 * 8 - 13 };
    const vdp_world_plane b = { cells[1], 100, 50, CW, CH, 100 * 8 + WIDE + 21, 50 * 8 + 6 };

    vdp_render_opts o = { 0 };
    o.ext_left = o.ext_right = WIDE;
    vdp_render(from_vram, VDP_MAX_W, &o);
    for (int l = 0; l < VDP_H; l++) disp[l] = (int16_t)(l % 29 - 14);
    worlds[0] = &a; worlds[1] = &b;
    run_plain(WIDE, 0, 4, (const int16_t[VDP_H]){ 0 }, NULL, __LINE__);
    run_plain(WIDE, 4, 4, disp, NULL, __LINE__);
    run_plain(WIDE, 4, 2, disp, split, __LINE__);
    worlds[0] = worlds[1] = NULL;
    /* near both edges it was the world buffers (or their end) that showed, not VRAM */
    int left = 0, right = 0;
    for (int y = 0; y < VDP_H; y++) {
        left += low[y * VDP_MAX_W + 20] != from_vram[y * VDP_MAX_W + 20];
        right += low[y * VDP_MAX_W + n - 20] != from_vram[y * VDP_MAX_W + n - 20];
    }
    CHECK(left > VDP_H / 2 && right > VDP_H / 2);
}

static void test_parallel(void)
{
    int16_t disp[VDP_H];
    busy_scene(1);
    for (int l = 0; l < VDP_H; l++) disp[l] = (int16_t)(l / 10 - 8);
    pieces = 0;
    run_plain(EXT, 5, 4, disp, split, __LINE__);
    CHECK(pieces == 7);
}

/* One cell of each layer in the same place: absolute positions and colours,
 * not taken from the ordinary frame. */
static void test_priority(void)
{
    enum { S, A, B };
    /* winner by the priority bits of the sprite, plane A, and plane B */
    static const int winner[2][2][2] = { { { S, B }, { A, A } }, { { S, S }, { S, S } } };
    static const int idx[3] = { 5, 38, 55 };           /* palette * 16 + colour */
    const int cell = 12, x0 = cell * 8, y0 = cell * 8, scale = 4, crop = 3;
    int16_t disp[VDP_H];
    flat_table(disp, 0);
    for (int l = 100; l < VDP_H; l++) disp[l] = 13;    /* the lower half of the cell moves */
    for (int bits = 0; bits < 8; bits++) {
        int ps = bits >> 2, pa = (bits >> 1) & 1, pb = bits & 1;
        clear_scene();
        for (int k = 0; k < 3; k++) solid_tile(1 + k, idx[k] & 15);
        put_sprite(0, x0, y0, 1, 1, entry(1, idx[S] >> 4, ps, 0), 0);
        put16(PLANE_A + (uint32_t)(cell * 64 + cell) * 2, entry(2, idx[A] >> 4, pa, 0));
        /* plane B goes on one cell to the right */
        put16(PLANE_B + (uint32_t)(cell * 64 + cell) * 2, entry(3, idx[B] >> 4, pb, 0));
        put16(PLANE_B + (uint32_t)(cell * 64 + cell + 1) * 2, entry(3, idx[B] >> 4, pb, 0));

        eyes e = eyes_new(320, crop, scale);
        vdp_stereo st = { scale, crop, disp, { e.fb[0], e.fb[1] }, e.pitch, 0 };
        vdp_render_opts o = { 0 };
        o.stereo = &st;
        vdp_render(low, VDP_MAX_W, &o);
        uint32_t top = vdp_color(g_cram[idx[winner[ps][pa][pb]]]);
        uint32_t b = vdp_color(g_cram[idx[B]]), back = vdp_color(g_cram[BACK]);
        for (int eye = 0; eye < 2; eye++)
            for (int Y = 0; Y < e.h; Y++) {
                int line = Y / scale, in = line >= y0 && line < y0 + 8;
                /* a disparity of 13 is -6 for the left eye and +7 for the right */
                int left = (x0 - crop) * scale + (line < 100 ? 0 : eye ? 7 : -6);
                for (int X = 0; X < e.w; X++) {
                    uint32_t want = !in || X < left || X >= left + 64 ? back : X < left + 32 ? top : b;
                    CHECK(e.fb[eye][(size_t)Y * (size_t)e.pitch + (size_t)X] == want);
                }
            }
        eyes_free(&e);
    }
}

static void test_display_off(void)
{
    int16_t disp[VDP_H];
    flat_table(disp, 9);
    for (int shadow = 0; shadow < 2; shadow++) {
        busy_scene(shadow);
        g_vreg[1] = 0;
        eyes e = eyes_new(320, 4, 4);
        vdp_stereo st = { 4, 4, disp, { e.fb[0], e.fb[1] }, e.pitch, 0 };
        vdp_render_opts o = { 0 };
        o.stereo = &st;
        vdp_render(low, VDP_MAX_W, &o);
        for (int eye = 0; eye < 2; eye++)
            for (int Y = 0; Y < e.h; Y++)
                for (int X = 0; X < e.w; X++)
                    CHECK(e.fb[eye][(size_t)Y * (size_t)e.pitch + (size_t)X] == vdp_color(g_cram[BACK]));
        eyes_free(&e);
    }
}

/* Replacement art for two patterns in three, with holes of its own, some of
 * it drawn for other colours than the current ones. */
static vdp_hd_tile art[TILES + 1];
static vdp_hd pack;

static void make_pack(int scale)
{
    static uint32_t texels[TILES + 1][32 * 32], frame[VDP_MAX_W * 4 * VDP_H * 4];
    memset(&pack, 0, sizeof pack);
    pack.scale = scale;
    pack.fb = frame;
    pack.pitch = VDP_MAX_W * scale;
    for (int t = 1; t <= TILES; t++) {
        if (t % 3 == 0) continue;
        for (int i = 0; i < 64 * scale * scale; i++)
            texels[t][i] = (rnd(4) ? 0xFF000000u : 0) | (uint32_t)rnd(256) << 16 | (uint32_t)rnd(256) << 8 | (uint32_t)rnd(256);
        art[t].rgba = texels[t];
        art[t].has_ref = t % 2;
        for (int i = 0; i < 16; i++) art[t].ref[i] = vdp_color(g_cram[rnd(64)]);
        pack.tile[t] = &art[t];
    }
}

static void test_hd_pack(void)
{
    static const int ds[] = { 0, 7, -10 };
    static uint32_t ref[VDP_MAX_W * VDP_H], ref_hd[VDP_MAX_W * 4 * VDP_H * 4];
    const int n = 320 + 2 * EXT;
    int16_t disp[VDP_H];
    for (int shadow = 0; shadow < 2; shadow++)
        for (int S = 1; S <= 4; S++) {
            busy_scene(shadow);
            make_pack(S);
            size_t hd_bytes = (size_t)pack.pitch * (size_t)(VDP_H * S) * sizeof(uint32_t);
            vdp_render_opts o = { 0 };
            o.ext_left = o.ext_right = EXT;
            o.hd = &pack;
            memset(ref, 0, sizeof ref);
            vdp_render(ref, VDP_MAX_W, &o);
            memcpy(ref_hd, pack.fb, hd_bytes);
            for (int i = 0; i < 4; i++) {
                int crop = i ? 6 : 0;
                if (i < 3) flat_table(disp, ds[i]);
                else for (int l = 0; l < VDP_H; l++) disp[l] = (int16_t)(l % 21 - 10);
                eyes e = eyes_new(n, crop, S);
                vdp_stereo st = { S, crop, disp, { e.fb[0], e.fb[1] }, e.pitch, 0 };
                o.stereo = &st;
                memset(low, 0, sizeof low);
                vdp_render(low, VDP_MAX_W, &o);
                CHECK(!memcmp(low, ref, sizeof low));
                CHECK(!memcmp(pack.fb, ref_hd, hd_bytes));
                source src = { ref_hd, pack.pitch, 1, n, S };
                check_eyes(&e, &src, crop, disp, __LINE__);
                eyes_free(&e);
            }
            /* a pack that is not in use (no output) changes nothing */
            uint32_t *keep = pack.fb;
            pack.fb = NULL;
            eyes e = eyes_new(n, 6, S);
            vdp_stereo st = { S, 6, disp, { e.fb[0], e.fb[1] }, e.pitch, 0 };
            o.stereo = &st;
            vdp_render(low, VDP_MAX_W, &o);
            source src = { low, VDP_MAX_W, S, n, S };
            check_eyes(&e, &src, 6, disp, __LINE__);
            eyes_free(&e);
            pack.fb = keep;
        }
}

/* Requests that cannot be met leave the eye pictures alone. */
static void test_refused(void)
{
    int16_t disp[VDP_H];
    flat_table(disp, 6);
    busy_scene(0);
    make_pack(2);
    eyes e = eyes_new(320, 4, 4);
    const vdp_stereo good = { 4, 4, disp, { e.fb[0], e.fb[1] }, e.pitch, 0 };
    vdp_stereo st = good;
    vdp_render_opts o = { 0 };
    o.stereo = &st;
    o.hd = &pack;                                   /* scale 2, not 4 */
    vdp_render(low, VDP_MAX_W, &o);
    CHECK(eyes_untouched(&e));
    o.hd = NULL;
    st.crop = 160;                                  /* nothing left */
    vdp_render(low, VDP_MAX_W, &o);
    CHECK(eyes_untouched(&e));
    st.crop = -1;
    vdp_render(low, VDP_MAX_W, &o);
    CHECK(eyes_untouched(&e));
    st = good; st.scale = 0;
    vdp_render(low, VDP_MAX_W, &o);
    CHECK(eyes_untouched(&e));
    st = good; st.scale = 5;                        /* more than any pack has */
    vdp_render(low, VDP_MAX_W, &o);
    CHECK(eyes_untouched(&e));
    st = good; st.pitch = e.w - 1;                  /* rows would overlap */
    vdp_render(low, VDP_MAX_W, &o);
    CHECK(eyes_untouched(&e));
    st = good; st.line_disp = NULL;
    vdp_render(low, VDP_MAX_W, &o);
    CHECK(eyes_untouched(&e));
    for (int k = 0; k < 2; k++) {                   /* one eye alone */
        st = good; st.fb[k] = NULL;
        vdp_render(low, VDP_MAX_W, &o);
        CHECK(eyes_untouched(&e));
    }
    st = good;
    vdp_render(low, VDP_MAX_W, &o);
    CHECK(!eyes_untouched(&e));
    eyes_free(&e);
}

int main(void)
{
    test_ordinary_frame();      /* first: its reference predates any stereo code */
    test_shifts();
    test_no_margin();
    test_widest();
    test_world_planes();
    test_parallel();
    test_priority();
    test_display_off();
    test_hd_pack();
    test_refused();
    puts("stereo render: all checks passed");
    return 0;
}
