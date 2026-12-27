/* Tests of the stereo composition, with the real renderer and a made-up
 * scene. The ordinary frame (or the HD frame) is the reference: each eye
 * must be that picture enlarged, moved, and cropped, and nothing else. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "genesis.h"
#include "vdp_render.h"
#include "stereo_depth.h"
#include "stereo_sprites.h"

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

static vdp_stereo request(const eyes *e, int crop, int scale, const int16_t *disp)
{
    return (vdp_stereo){ .scale = scale, .crop = crop, .line_disp = disp,
                         .fb = { e->fb[0], e->fb[1] }, .pitch = e->pitch };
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

/* With heights: a row table whose rows on screen are the lines' own disparities,
 * as the host's is, and other values around them. */
#define ROW0 (-20)
#define ROWS (VDP_H + 50)
static int rows_on;
static void add_rows(vdp_stereo *st, const int16_t *disp)
{
    static int16_t t[ROWS];
    for (int r = 0; r < ROWS; r++) t[r] = (int16_t)(r % 7);
    memcpy(t - ROW0, disp, VDP_H * sizeof *t);
    st->row_disp = t; st->row0 = ROW0; st->rows = ROWS;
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
    vdp_stereo st = request(&e, crop, scale, disp);
    st.bare = bare;
    if (rows_on) add_rows(&st, disp);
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
    vdp_stereo st = request(&e, 4, 4, disp);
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
    static int16_t z[CW * CH];                          /* all 0: on the ground */
    static uint8_t slope[CW * CH];
    vdp_world_plane a = { .cells = cells[0], .cx0 = 100, .cy0 = 50, .w = CW, .h = CH,
                                .ox = 100 * 8 + WIDE - 11, .oy = 50 * 8 - 13 };
    const vdp_world_plane b = { .cells = cells[1], .cx0 = 100, .cy0 = 50, .w = CW, .h = CH,
                                .ox = 100 * 8 + WIDE + 21, .oy = 50 * 8 + 6 };

    vdp_render_opts o = { 0 };
    o.ext_left = o.ext_right = WIDE;
    vdp_render(from_vram, VDP_MAX_W, &o);
    for (int l = 0; l < VDP_H; l++) disp[l] = (int16_t)(l % 29 - 14);
    worlds[0] = &a; worlds[1] = &b;
    run_plain(WIDE, 0, 4, (const int16_t[VDP_H]){ 0 }, NULL, __LINE__);
    run_plain(WIDE, 4, 4, disp, NULL, __LINE__);
    run_plain(WIDE, 4, 2, disp, split, __LINE__);
    /* a row table without heights, or with nothing above the ground, changes nothing */
    rows_on = 1;
    run_plain(WIDE, 4, 4, disp, NULL, __LINE__);
    a.z = z;
    run_plain(WIDE, 4, 4, disp, NULL, __LINE__);
    memset(slope, 1, sizeof slope);                     /* a wall never goes below the ground */
    a.slope = slope;
    run_plain(WIDE, 4, 2, disp, split, __LINE__);
    g_vreg[12] |= 0x08;                                 /* shadow and highlight */
    run_plain(WIDE, 4, 4, disp, NULL, __LINE__);
    g_vreg[12] &= (uint8_t)~0x08;
    rows_on = 0;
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
        vdp_stereo st = request(&e, crop, scale, disp);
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
        vdp_stereo st = request(&e, 4, 4, disp);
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
            for (int i = 0; i < 5; i++) {          /* the last with a row table, nothing being high */
                int crop = i ? 6 : 0;
                if (i < 3) flat_table(disp, ds[i]);
                else for (int l = 0; l < VDP_H; l++) disp[l] = (int16_t)(l % 21 - 10);
                eyes e = eyes_new(n, crop, S);
                vdp_stereo st = request(&e, crop, S, disp);
                if (i == 4) add_rows(&st, disp);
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
            vdp_stereo st = request(&e, 6, S, disp);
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
    const vdp_stereo good = request(&e, 4, 4, disp);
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
    static const int16_t row = 0;                   /* a row table without rows */
    st = good; st.row_disp = &row;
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

/* ---------------- heights ---------------- */

/* A scene the test can work out by itself: planes A and B in world cells
 * (plane A with heights), a window over the left columns, and 1x1 sprites. */
enum { HW = 46, HH = 30, HN = 320 + 2 * EXT, HWIN = 48, HCROP = 14 };
static struct {
    uint16_t cells[2][HW * HH];
    int16_t z[HW * HH];
    uint8_t slope[HW * HH];
    vdp_world_plane plane[2];
} world;

static void empty_world(void)
{
    memset(world.cells, 0xFF, sizeof world.cells);
    memset(world.z, 0, sizeof world.z);
    memset(world.slope, 0, sizeof world.slope);
    for (int p = 0; p < 2; p++)
        world.plane[p] = (vdp_world_plane){ .cells = world.cells[p], .cx0 = -2, .w = HW, .h = HH };
    world.plane[0].z = world.z;
    world.plane[0].slope = world.slope;
}

/* The layer pixel of entry ent at (px, py) of the cell on screen: bit 7
 * priority, bits 4 to 5 palette, bits 0 to 3 colour; 0 = transparent. */
static int cell_px(int ent, int px, int py)
{
    if (ent & 0x0800) px = 7 - px;
    if (ent & 0x1000) py = 7 - py;
    int b = g_vram[(ent & 0x7FF) * 32 + py * 4 + px / 2], idx = px & 1 ? b & 15 : b >> 4;
    return idx ? (ent & 0x8000) >> 8 | ((ent >> 13) & 3) << 4 | idx : 0;
}

/* The pack in use, NULL without one, and one texel of a layer pixel's art:
 * -1 = the pattern has none, 0 = a hole, 1 = *c. */
static const vdp_hd *art_pack;
static int cell_art(int ent, int px, int py, int sx, int sy, uint32_t *c)
{
    const vdp_hd_tile *t = art_pack ? art_pack->tile[ent & 0x7FF] : NULL;
    if (!t) return -1;
    int S = art_pack->scale, x = px * S + sx, y = py * S + sy;
    if (ent & 0x0800) x = 8 * S - 1 - x;
    if (ent & 0x1000) y = 8 * S - 1 - y;
    *c = t->rgba[y * 8 * S + x] | 0xFF000000u;
    return t->rgba[y * 8 * S + x] >> 24 >= 128;
}

/* One line of the layers S, A, B: which pattern pixel is where, and how deep. */
typedef struct {
    int there, ent, px, py;     /* px, py: in the pattern as it lies on the screen */
    int v;                      /* its colour, as cell_px */
    int shows;                  /* it has a colour or a texel, or changes the colour below it */
    int disp;
    int sprite, order;          /* table entry, and place in the drawing order */
} want_pixel;
static want_pixel want[3][HN];
static int want_near[256];      /* the nearest plane A pixel that each group of sprites shows over */

static int operator_px(int v) { return (g_vreg[12] & 0x08) && (v & 0x3F) >= 0x3E; }
static int in_front(int ent) { return ent >> 15 & 1; }

static void want_set(want_pixel *w, int ent, int px, int py, int disp)
{
    uint32_t c;
    *w = (want_pixel){ .there = 1, .ent = ent, .px = px, .py = py, .v = cell_px(ent, px, py), .disp = disp };
    int S = art_pack ? art_pack->scale : 1, art = cell_art(ent, px, py, 0, 0, &c) >= 0;
    w->shows = !art && w->v;
    for (int i = 0; art && i < S * S; i++) w->shows |= cell_art(ent, px, py, i % S, i / S, &c);
}

/* The ground's disparity on any row. */
static int want_ground(const vdp_stereo *st, int row)
{
    if (!st->row_disp) return st->line_disp[row < 0 ? 0 : row >= VDP_H ? VDP_H - 1 : row];
    row -= st->row0;
    return st->row_disp[row < 0 ? 0 : row >= st->rows ? st->rows - 1 : row];
}

static void want_sprites(int line, const vdp_stereo *st)
{
    int depths = st->spr_disp && st->spr_group;
    for (int n = 0, k = 0; n < 80; n++) {
        const uint8_t *e = g_vram + SPRITES + k * 8;
        int top = (e[0] << 8 | e[1]) - 128, x = (int16_t)(e[6] << 8 | e[7]) - 128 + EXT;
        int w = (e[2] >> 2 & 3) + 1, h = (e[2] & 3) + 1, attr = e[4] << 8 | e[5];
        int d = st->line_disp[line];
        if (depths) {
            int g = st->spr_group[k];
            d = g ? st->spr_disp[k] : want_ground(st, top + h * 8 - 1);
            if (g && want_near[g] < d) d = want_near[g];
        }
        for (int px = 0; px < w * 8 && line >= top && line < top + h * 8; px++) {
            if (x + px < 0 || x + px >= HN) continue;
            int col = px / 8, row = (line - top) / 8;
            if (attr & 0x0800) col = w - 1 - col;
            if (attr & 0x1000) row = h - 1 - row;
            want_pixel p, *at = &want[0][x + px];
            want_set(&p, (attr & 0xF800) | ((attr + col * h + row) & 0x7FF), px % 8, (line - top) % 8, d);
            if (operator_px(p.v)) p.shows = 1;
            p.sprite = k; p.order = n;
            /* the first sprite with a colour of its own, else the first with art */
            uint32_t c;
            if (!at->v && (p.v || (!at->there && cell_art(p.ent, 0, 0, 0, 0, &c) >= 0))) *at = p;
        }
        k = e[3] & 0x7F;
        if (!k) break;
    }
}

static void want_layers(int line, const vdp_stereo *st)
{
    memset(want, 0, sizeof want);
    for (int k = 1; k < 3; k++) {
        const vdp_world_plane *w = &world.plane[k - 1];
        for (int i = 0; i < HN; i++) {
            int wx = i - EXT + w->ox + 8 * 64, wy = line + w->oy + 8 * 64;     /* no negative division */
            int cx = wx / 8 - 64 - w->cx0, cy = wy / 8 - 64 - w->cy0, x = i - EXT;
            if (k == 1 && (g_vreg[17] & 0x1F) && x >= 0 && x < HWIN) {
                uint32_t a = PLANE_A + (uint32_t)(line / 8 * 64 + x / 8) * 2;
                want_set(&want[k][i], g_vram[a] << 8 | g_vram[a + 1], x % 8, line % 8, st->row_disp ? 0 : st->line_disp[line]);
                continue;
            }
            if (cx < 0 || cx >= w->w || cy < 0 || cy >= w->h || w->cells[cy * w->w + cx] == 0xFFFF) continue;
            int c = cy * w->w + cx, zz = 0;
            if (w->z) zz = w->slope && w->slope[c] ? w->z[c] - wy % 8 : w->z[c];
            want_set(&want[k][i], w->cells[c], wx % 8, wy % 8,
                     k == 1 && st->row_disp ? want_ground(st, line + (zz > 0 ? zz : 0)) : st->line_disp[line]);
        }
    }
    want_sprites(line, st);
}

/* 1 if this layer pixel has something in a sub-pixel. */
static int want_solid(const want_pixel *p, int sx, int sy)
{
    uint32_t c;
    int art = p->there ? cell_art(p->ent, p->px, p->py, sx, sy, &c) : 0;
    return art < 0 ? p->v != 0 : art;
}

/* Over the whole frame: how near each group is, by itself and where it shows over plane A. */
static void want_groups(const vdp_stereo *st)
{
    for (int g = 0; g < 256; g++) want_near[g] = 1 << 20;
    for (int line = 0; line < VDP_H && st->spr_disp && st->spr_group; line++) {
        want_layers(line, st);
        for (int i = 0; i < HN; i++) {
            const want_pixel *p = &want[0][i], *a = &want[1][i], *b = &want[2][i];
            int *near = &want_near[st->spr_group[p->sprite]];
            if (p->there && st->spr_disp[p->sprite] < *near) *near = st->spr_disp[p->sprite];
            for (int sub = 0; sub < st->scale * st->scale && p->there && a->there; sub++) {
                int x = sub % st->scale, y = sub / st->scale;
                if (!want_solid(a, x, y)) continue;
                int b_hides = in_front(b->ent) && want_solid(b, x, y), over;
                if (operator_px(p->v)) over = in_front(a->ent) || !b_hides;     /* it changes what lies below it */
                else over = want_solid(p, x, y) && (in_front(p->ent) || (!in_front(a->ent) && !b_hides));
                if (over && (!st->spr_main || st->spr_main[p->sprite]) && a->disp < *near) *near = a->disp;
            }
        }
    }
}

/* The source sub-pixel of layer k at X, or -1. Within plane A and B the nearest pixel, and in plane A a pixel
 * also reaches over a gap of 1 or 2 to a nearer one that it touches in the frame. Within the sprites the
 * first in the drawing order. rest: only pixels that show nothing. */
static int want_source(const vdp_stereo *st, int eye, int X, int k, int rest)
{
    int S = st->scale, inside = X / S + st->crop, best = 1 << 20, found = -1;
    for (int i = inside - HCROP; i <= inside + HCROP; i++) {
        if (i < 0 || i >= HN || !want[k][i].there || want[k][i].shows == rest) continue;
        int key = k ? want[k][i].disp : want[k][i].order;
        int at = (i - st->crop) * S + stereo_eye_shift(want[k][i].disp, eye);
        if (key > best || X < at || X >= at + S) continue;
        best = key;
        found = i * S + X - at;
    }
    for (int i = inside - HCROP; i < inside + HCROP && k == 1 && !rest && st->row_disp; i++) {
        if (i < 0 || i + 1 >= HN || !want[k][i].shows || !want[k][i + 1].shows) continue;
        int da = want[k][i].disp, db = want[k][i + 1].disp, far = da > db ? da : db;
        int end = (i + 1 - st->crop) * S + stereo_eye_shift(da, eye);
        int next = (i + 1 - st->crop) * S + stereo_eye_shift(db, eye);
        if (next - end > 2 || X < end || X >= next || far >= best) continue;
        best = far;
        found = (i + 1) * S - (da > db);
    }
    return found;
}

/* A colour as the console shows it: level -1 shadow, 0 normal, 1 highlight. */
static uint32_t dac(int idx, int level)
{
    static const uint8_t lv[3][8] = { { 0, 29, 52, 70, 87, 101, 116, 130 }, { 0, 52, 87, 116, 144, 172, 206, 255 },
                                      { 130, 144, 158, 172, 187, 206, 228, 255 } };
    int c = g_cram[idx];
    const uint8_t *l = lv[level + 1];
    return 0xFF000000u | (uint32_t)l[c >> 1 & 7] << 16 | (uint32_t)l[c >> 5 & 7] << 8 | l[c >> 9 & 7];
}

/* The colour of three source sub-pixels, on row y of the line's: the game's
 * priority between the layers, then shadow and highlight. */
static uint32_t want_colour(int S, const int m[3], int y)
{
    static const want_pixel none;
    const want_pixel *p[3];
    int sx[3], any = 0, sh = g_vreg[12] & 0x08, idx = BACK, level = 0, top = -1;
    uint32_t c;
    for (int k = 0; k < 3; k++) {
        p[k] = m[k] < 0 ? &none : &want[k][m[k] / S];
        sx[k] = m[k] < 0 ? 0 : m[k] % S;
        any |= p[k]->there && cell_art(p[k]->ent, 0, 0, 0, 0, &c) >= 0;
    }
    int op = operator_px(p[0]->v);
    for (int i = 5; i >= 0; i--)
        if (p[i % 3]->v && in_front(p[i % 3]->ent) == (i < 3) && !(op && i % 3 == 0)) { top = i; idx = p[i % 3]->v & 0x3F; }
    if (sh) {
        level = (p[1]->v | p[2]->v) & 0x80 ? 0 : -1;
        if (top == 0 || (top == 3 && idx == 14)) level = 0;
        if (op) level += (p[0]->v & 0x3F) == 0x3E ? 1 : -1;
        if (level < -1) level = -1;
    }
    if (!any) return dac(idx, level);
    uint32_t have = dac(BACK, 0);
    for (int i = 5; i >= 0; i--) {
        const want_pixel *q = p[i % 3];
        if (!q->there || in_front(q->ent) != (i < 3) || (op && i % 3 == 0) || !want_solid(q, sx[i % 3], y)) continue;
        have = cell_art(q->ent, q->px, q->py, sx[i % 3], y, &c) >= 0 ? c : dac(q->v & 0x3F, 0);
    }
    if (level) have = 0xFF000000u | ((have >> 1 & 0x7F7F7F) + (level > 0 ? 0x808080 : 0));
    return have;
}

/* Render the world with stereo, on several threads' pieces at the even scales;
 * the ordinary frame must not notice. */
static eyes render_world(vdp_stereo *st, int scale, const vdp_hd *hd)
{
    static uint32_t ref[VDP_MAX_W * VDP_H];
    vdp_render_opts o = { .ext_left = EXT, .ext_right = EXT, .wide_sprites = 1, .hd = hd,
                          .world = { &world.plane[0], &world.plane[1] } };
    vdp_render(ref, VDP_MAX_W, &o);
    vdp_stereo ask = *st;
    eyes e = eyes_new(HN, HCROP, scale);
    *st = request(&e, HCROP, scale, ask.line_disp);
    st->row_disp = ask.row_disp; st->row0 = ask.row0; st->rows = ask.rows; st->bare = ask.bare;
    st->spr_disp = ask.spr_disp; st->spr_group = ask.spr_group; st->spr_main = ask.spr_main;
    o.stereo = st;
    if (scale % 2 == 0) o.parallel = split;
    art_pack = hd;
    pieces = 0;
    vdp_render(low, VDP_MAX_W, &o);
    CHECK((pieces > 0) == (scale % 2 == 0));
    for (int y = 0; y < VDP_H; y++) CHECK(!memcmp(low + y * VDP_MAX_W, ref + y * VDP_MAX_W, HN * sizeof *low));
    return e;
}

static uint32_t eye_at(const eyes *e, int eye, int X, int Y) { return e->fb[eye][(size_t)Y * (size_t)e->pitch + (size_t)X]; }

static void check_world(const eyes *e, const vdp_stereo *st, int at)
{
    want_groups(st);
    for (int line = 0; line < VDP_H; line++) {
        want_layers(line, st);
        for (int eye = 0; eye < 2; eye++)
            for (int X = 0; X < e->w; X++) {
                int m[3];
                for (int k = 0; k < 3; k++) {
                    m[k] = want_source(st, eye, X, k, 0);
                    /* with art, a pixel that shows nothing still counts for the shadows */
                    if (m[k] < 0 && g_vreg[12] & 0x08 && art_pack) m[k] = want_source(st, eye, X, k, 1);
                }
                for (int y = 0; y < st->scale; y++) {
                    uint32_t want = want_colour(st->scale, m, y);
                    uint32_t have = eye_at(e, eye, X, line * st->scale + y);
                    if (have == want) continue;
                    fprintf(stderr, "line %d: eye %d at (%d, %d) is %08x, want %08x (scale %d)\n",
                            at, eye, X, line * st->scale + y, (unsigned)have, (unsigned)want, st->scale);
                    exit(1);
                }
            }
    }
}

/* The host's tables, for a picture where the shifts stay within HCROP. */
static int16_t ground[STEREO_LINES], rows[STEREO_ROWS];
static vdp_stereo tilted(int scale, int converge)
{
    stereo_params p = { 320, scale, STEREO_STRENGTH_MAX, converge };
    stereo_line_table(&p, ground);
    stereo_row_table(&p, rows);
    CHECK(stereo_margin_px(&p) <= HCROP);
    return (vdp_stereo){ .line_disp = ground, .row_disp = rows, .row0 = STEREO_ROW_MIN, .rows = STEREO_ROWS };
}

/* Noise in every cell: levels, walls, wrong heights, and all kinds of overlap. */
static void busy_world(int window)
{
    static const int odd[] = { 1, 7, 224, 230, 32767, -1, -32768 };
    busy_scene(0);
    empty_world();
    world.plane[0].ox = 5; world.plane[0].oy = 3;
    world.plane[1].ox = -9; world.plane[1].oy = 6;
    for (int c = 0; c < HW * HH; c++) {
        if (rnd(3)) world.cells[0][c] = (uint16_t)entry(1 + rnd(TILES), rnd(4), rnd(2), rnd(4));
        if (rnd(8)) world.cells[1][c] = (uint16_t)entry(1 + rnd(TILES), rnd(4), rnd(3) == 0, rnd(4));
        world.z[c] = (int16_t)(rnd(3) ? rnd(120) : rnd(3) ? 0 : odd[rnd(7)]);
        world.slope[c] = (uint8_t)rnd(2);
    }
    for (int k = 0; k < 80; k++) {          /* sizes and shapes, and a drawing order that is not the table's */
        int big = rnd(4) == 0;
        put_sprite(k, rnd(350) - 20, rnd(230) - 8, big ? 1 + rnd(4) : 1, big ? 1 + rnd(4) : 1,
                   entry(1 + rnd(TILES - 15), rnd(4), rnd(2), rnd(4)), (k + 7) % 80);
    }
    if (window) { g_vreg[3] = PLANE_A >> 10; g_vreg[17] = HWIN / 16; }
}

static void test_heights(void)
{
    static const int16_t few[] = { 9, -4, 17, 2, -11 };
    for (int S = 1; S <= 4; S++)
        for (int converge = 0; converge <= 100; converge += 50) {
            busy_world(S & 1);
            vdp_stereo st = tilted(S, converge);
            eyes e = render_world(&st, S, NULL);
            check_world(&e, &st, __LINE__);
            eyes_free(&e);
        }
    /* a table that ends inside the picture: the nearest row counts */
    busy_world(1);
    vdp_stereo st = tilted(4, 0);
    st.row_disp = few; st.row0 = 100; st.rows = 5;
    eyes e = render_world(&st, 4, NULL);
    check_world(&e, &st, __LINE__);
    eyes_free(&e);
    /* no heights, or no slopes */
    world.plane[0].slope = NULL;
    st = tilted(4, 50);
    e = render_world(&st, 4, NULL);
    check_world(&e, &st, __LINE__);
    eyes_free(&e);
    world.plane[0].z = NULL;
    e = render_world(&st, 4, NULL);
    check_world(&e, &st, __LINE__);
    eyes_free(&e);
    /* no row table: everything on the ground, as if there were no heights */
    busy_world(0);
    st = tilted(4, 50);
    st.row_disp = NULL;
    e = render_world(&st, 4, NULL);
    check_world(&e, &st, __LINE__);
    eyes_free(&e);
}

/* Where the run of colour c starts and ends on a line of an eye; -1, -1 = nowhere. */
static void run_of(const eyes *e, int eye, int Y, uint32_t c, int *x0, int *x1)
{
    *x0 = *x1 = -1;
    for (int X = 0; X < e->w; X++)
        if (eye_at(e, eye, X, Y) == c) { if (*x0 < 0) *x0 = X; *x1 = X + 1; }
}

/* A building of three columns of cells: a roof 40 above the ground, over a
 * wall of three cells. Absolute positions, worked out by hand. */
static void test_building(void)
{
    enum { S = 4, X0 = 160, TOP = 80 };
    clear_scene();
    empty_world();
    solid_tile(1, 5); solid_tile(2, 6); solid_tile(3, 7);
    for (int c = 0; c < HW * HH; c++) world.cells[1][c] = (uint16_t)entry(3, 0, 0, 0);
    for (int j = 0; j < 5; j++)
        for (int i = 0; i < 3; i++) {
            int c = (TOP / 8 + j) * HW + X0 / 8 + 2 + i;
            world.cells[0][c] = (uint16_t)entry(j < 2 ? 1 : 2, 0, 0, 0);
            world.z[c] = (int16_t)(j < 2 ? 24 : 24 - (j - 2) * 8);
            world.slope[c] = j >= 2;
        }
    /* the sprite table is empty: one sprite of pattern 0, off the screen */
    vdp_stereo st = tilted(S, 0);
    eyes e = render_world(&st, S, NULL);
    uint32_t roof = vdp_color(g_cram[5]), wall = vdp_color(g_cram[6]), floor = vdp_color(g_cram[7]);
    const stereo_params p = { 320, S, STEREO_STRENGTH_MAX, 0 };
    int moved = 0;
    for (int Y = 0; Y < e.h; Y++) {
        int line = Y / S, row = line < TOP + 16 ? line + 24 : TOP + 40;     /* the wall stands on row 120 */
        int d = stereo_row_disp(&p, row), at[2][2];
        for (int eye = 0; eye < 2; eye++) {
            run_of(&e, eye, Y, line < TOP + 16 ? roof : wall, &at[eye][0], &at[eye][1]);
            if (line < TOP || line >= TOP + 40) { CHECK(at[eye][0] < 0); continue; }
            CHECK(at[eye][0] == (X0 + EXT - HCROP) * S + stereo_eye_shift(d, eye));
            CHECK(at[eye][1] == at[eye][0] + 24 * S);
            CHECK(eye_at(&e, eye, at[eye][0] - 1, Y) == floor && eye_at(&e, eye, at[eye][1], Y) == floor);
        }
        if (line >= TOP && line < TOP + 40) {
            CHECK(at[1][0] - at[0][0] == d);
            moved += d != stereo_ground_disp(&p, line);
        }
    }
    CHECK(moved > 30 * S);              /* off the ground nearly down to its foot */
    eyes_free(&e);
}

/* Within plane A the nearer pixel wins, and one that shows nothing hides nothing. */
static void test_holes(void)
{
    enum { S = 4, CX = 20, LINE = 104 };
    for (int hole = 0; hole < 2; hole++) {
        clear_scene();
        empty_world();
        solid_tile(1, 5);
        solid_tile(2, 6);
        if (hole) for (int y = 0; y < 8; y++) g_vram[2 * 32 + y * 4] = 0;    /* its left two pixels are empty */
        int c = LINE / 8 * HW + CX + 2;
        world.cells[0][c] = (uint16_t)entry(1, 0, 0, 0);        /* on the ground */
        world.cells[0][c + 1] = (uint16_t)entry(2, 0, 0, 0);    /* high, so nearer: moves left in the right eye */
        world.z[c + 1] = 60;
        vdp_stereo st = tilted(S, 0);
        eyes e = render_world(&st, S, NULL);
        const stereo_params p = { 320, S, STEREO_STRENGTH_MAX, 0 };
        int far = stereo_eye_shift(stereo_row_disp(&p, LINE), 1), near = stereo_eye_shift(stereo_row_disp(&p, LINE + 60), 1);
        int start = (CX * 8 + EXT - HCROP) * S, x0, x1;
        CHECK(far - near >= 4);
        run_of(&e, 1, LINE * S, vdp_color(g_cram[5]), &x0, &x1);
        CHECK(x0 == start + far && x1 == start + 32 + (hole ? far : near));
        run_of(&e, 1, LINE * S, vdp_color(g_cram[6]), &x0, &x1);
        CHECK(x0 == start + 32 + near + (hole ? 8 : 0) && x1 == start + 64 + near);
        eyes_free(&e);
    }
}

/* Nothing stands: plane A has no gap to close, and the eyes are those of a
 * frame without heights, byte for byte. At depth 0 both are the ordinary frame. */
static void test_flat(void)
{
    for (int S = 1; S <= 4; S++)
        for (int depth = 0; depth < 2; depth++) {
            busy_world(0);
            memset(world.z, 0, sizeof world.z);
            vdp_stereo st = tilted(S, 50);
            if (!depth) { memset(ground, 0, sizeof ground); memset(rows, 0, sizeof rows); }
            eyes e = render_world(&st, S, NULL);
            vdp_stereo without = st;
            without.row_disp = NULL;
            eyes f = render_world(&without, S, NULL);
            for (int eye = 0; eye < 2; eye++)
                for (int y = 0; y < e.h; y++) {
                    const uint32_t *p = e.fb[eye] + (size_t)y * (size_t)e.pitch;
                    CHECK(!memcmp(p, f.fb[eye] + (size_t)y * (size_t)f.pitch, (size_t)e.w * sizeof *p));
                    for (int X = 0; X < e.w && !depth; X++) CHECK(p[X] == low[y / S * VDP_MAX_W + HCROP + X / S]);
                }
            eyes_free(&e);
            eyes_free(&f);
        }
}

/* Two touching cells at different depths: up to 2 sub-pixels between them are
 * closed with the farther one's colour, more is an edge with the ground in it. */
static void test_seam(void)
{
    enum { S = 4, CX = 20, LINE = 104 };
    static int16_t t[STEREO_ROWS];
    const uint32_t col[2] = { vdp_color(g_cram[5]), vdp_color(g_cram[6]) }, floor = vdp_color(g_cram[7]);
    for (int gap = 1; gap <= 3; gap++)
        for (int far = 0; far < 2; far++)           /* which of the two cells */
            for (int hole = 0; hole < 2; hole++) {  /* 1: the high cell's touching column is empty */
                clear_scene();
                empty_world();
                solid_tile(1, 5); solid_tile(2, 6); solid_tile(3, 7);
                int c = LINE / 8 * HW + CX + 2, high = far ? 0 : 1;
                for (int k = 0; k < HW * HH; k++) world.cells[1][k] = (uint16_t)entry(3, 0, 0, 0);
                for (int k = 0; k < 2; k++) world.cells[0][c + k] = (uint16_t)entry(1 + k, 0, 0, 0);
                world.z[c + high] = 100;
                if (hole)
                    for (int y = 0; y < 8; y++) g_vram[(1 + high) * 32 + y * 4 + (high ? 0 : 3)] &= high ? 0x0F : 0xF0;
                vdp_stereo st = tilted(S, 0);
                /* rows above 150 are 2 * gap nearer: gap sub-pixels for each eye */
                for (int r = 0; r < STEREO_ROWS; r++) t[r] = (int16_t)(r + STEREO_ROW_MIN < 150 ? 2 * gap : 0);
                st.row_disp = t;
                eyes e = render_world(&st, S, NULL);
                int eye = far, a0, a1, b0, b1;      /* the eye in which they part */
                run_of(&e, eye, LINE * S, col[0], &a0, &a1);
                run_of(&e, eye, LINE * S, col[1], &b0, &b1);
                CHECK(a0 >= 0 && b0 >= 0);
                int left = gap > 2 ? gap : 0, holes = hole ? S + gap : left;
                CHECK(b0 - a1 == holes);
                for (int X = a1; X < b0; X++) CHECK(eye_at(&e, eye, X, LINE * S) == floor);
                /* the farther cell grew, not the nearer one */
                CHECK((far ? b1 - b0 : a1 - a0) == 8 * S + (hole ? 0 : gap - left));
                eyes_free(&e);
            }
}

/* Disparity never decides between layers: a high plane A that is nearer than
 * the ground stays under a high-priority plane B and a high-priority sprite. */
static void test_near_but_below(void)
{
    enum { S = 4, CX = 20, LINE = 104 };
    clear_scene();
    empty_world();
    for (int t = 1; t <= 3; t++) solid_tile(t, 4 + t);
    int c = LINE / 8 * HW + CX + 2;
    for (int i = -3; i < 12; i++) { world.cells[0][c + i] = (uint16_t)entry(1, 0, 0, 0); world.z[c + i] = 60; }
    world.cells[1][c] = (uint16_t)entry(2, 0, 1, 0);
    put_sprite(0, (CX + 6) * 8, LINE, 1, 1, entry(3, 0, 1, 0), 0);
    vdp_stereo st = tilted(S, 0);
    CHECK(rows[LINE + 60 - STEREO_ROW_MIN] < ground[LINE]);
    eyes e = render_world(&st, S, NULL);
    for (int eye = 0; eye < 2; eye++)
        for (int k = 0; k < 2; k++) {           /* the plane B cell, then the sprite: whole, at the ground's depth */
            int x0, x1, at = ((CX + k * 6) * 8 + EXT - HCROP) * S + stereo_eye_shift(ground[LINE], eye);
            run_of(&e, eye, LINE * S, vdp_color(g_cram[6 + k]), &x0, &x1);
            CHECK(x0 == at && x1 == at + 32);
        }
    eyes_free(&e);
}

/* The window covers the screen's left columns at screen depth, and its
 * neighbours go with the buildings and the ground. */
static void test_window(void)
{
    enum { S = 4 };
    clear_scene();
    empty_world();
    solid_tile(1, 5); solid_tile(2, 6);
    g_vreg[3] = PLANE_A >> 10; g_vreg[17] = HWIN / 16;
    for (int c = 0; c < 64 * 32; c++) put16(PLANE_A + (uint32_t)c * 2, entry(1, 0, 0, 0));
    for (int c = 0; c < HW * HH; c++) { world.cells[1][c] = (uint16_t)entry(2, 0, 0, 0); world.z[c] = 50; }
    vdp_stereo st = tilted(S, 0);
    CHECK(ground[0] > 8);
    eyes e = render_world(&st, S, NULL);
    for (int eye = 0; eye < 2; eye++)
        for (int Y = 0; Y < e.h; Y++) {
            int x0, x1;
            run_of(&e, eye, Y, vdp_color(g_cram[5]), &x0, &x1);
            CHECK(x0 == (EXT - HCROP) * S && x1 == x0 + HWIN * S);
        }
    eyes_free(&e);
}

/* The test aid marks what lies beyond the rendered columns. Where both planes
 * are empty the backdrop shows, also in a gap beside a building. */
static void test_bare(void)
{
    enum { S = 4, CX = 20, LINE = 104 };
    const uint32_t mark = 0xFFFF01FEu, back = vdp_color(g_cram[BACK]);
    clear_scene();
    empty_world();
    solid_tile(1, 5);
    int c = LINE / 8 * HW + CX + 2;
    world.cells[0][c] = world.cells[0][c + 1] = (uint16_t)entry(1, 0, 0, 0);
    world.z[c + 1] = 60;
    vdp_stereo st = tilted(S, 0);
    st.bare = mark;
    eyes e = render_world(&st, S, NULL);
    int gap = 0;
    for (int eye = 0; eye < 2; eye++)
        for (int Y = 0; Y < e.h; Y++) {
            int x0, x1;
            for (int X = 0; X < e.w; X++) CHECK(eye_at(&e, eye, X, Y) != mark);
            run_of(&e, eye, Y, vdp_color(g_cram[5]), &x0, &x1);
            for (int X = x0; X < x1; X++) gap += eye_at(&e, eye, X, Y) == back;
        }
    CHECK(gap > 0);
    eyes_free(&e);

    /* the same empty world without a margin: marked where the columns end, and only there */
    static int16_t d[VDP_H];
    static uint32_t fb[2][320 * S * VDP_H * S];
    flat_table(d, 30);
    st = (vdp_stereo){ .scale = S, .line_disp = d, .fb = { fb[0], fb[1] }, .pitch = 320 * S, .bare = mark };
    empty_world();
    vdp_render_opts o = { .world = { &world.plane[0], &world.plane[1] }, .stereo = &st };
    vdp_render(low, VDP_MAX_W, &o);
    for (int eye = 0; eye < 2; eye++)
        for (int i = 0; i < 320 * S * VDP_H * S; i++) {
            int X = i % (320 * S);
            CHECK(fb[eye][i] == ((eye ? X < 15 : X >= 320 * S - 15) ? mark : back));
        }
}

/* Replacement art stands up like the original: art that is another pattern
 * enlarged gives the picture of a scene drawn with that pattern. Its holes
 * then differ from those of the pattern it replaces, both ways. */
static void test_heights_pack(void)
{
    static uint32_t texels[TILES + 1][32 * 32], frame[VDP_MAX_W * 4 * VDP_H * 4];
    static vdp_hd_tile t[TILES + 1];
    static vdp_hd p;
    static uint8_t vram[TILES + 1][32];
    for (int S = 1; S <= 4; S++) {
        busy_world(1);
        /* one palette for each pattern, as its art has fixed colours */
        for (int pl = 0; pl < 2; pl++)
            for (int c = 0; c < HW * HH; c++) {
                uint16_t *w = &world.cells[pl][c];
                if (*w != 0xFFFF) *w = (uint16_t)((*w & ~0x6000) | (*w & 3) << 13);
            }
        for (int c = 0; c < 64 * 32; c++) {
            uint32_t a = PLANE_A + (uint32_t)c * 2;
            put16(a, ((g_vram[a] << 8 | g_vram[a + 1]) & ~0x6000) | (g_vram[a + 1] & 3) << 13);
        }
        for (int k = 0; k < 80; k++) {          /* apart: which sprite covers which depends on the original pixels */
            int tile = 1 + rnd(TILES);
            put_sprite(k, k % 10 * 33 + rnd(20), k / 10 * 27 + rnd(16), 1, 1,
                       entry(tile, tile & 3, rnd(2), rnd(4)), k < 79 ? k + 1 : 0);
        }
        memcpy(vram, g_vram, sizeof vram);
        memset(&p, 0, sizeof p);
        p.scale = S; p.fb = frame; p.pitch = VDP_MAX_W * S;
        for (int k = 1; k <= TILES; k++) {
            for (int y = 0; y < 8 * S; y++)
                for (int x = 0; x < 8 * S; x++) {
                    int v = cell_px((k + 8 > TILES ? k + 8 - TILES : k + 8), x / S, y / S);
                    texels[k][y * 8 * S + x] = v ? vdp_color(g_cram[(k & 3) * 16 + v]) : 0;
                }
            t[k].rgba = texels[k];
            p.tile[k] = &t[k];
        }
        vdp_stereo st = tilted(S, 50);
        eyes hd = render_world(&st, S, &p);
        /* the same scene with the patterns themselves exchanged */
        for (int k = 1; k <= TILES; k++) memcpy(g_vram + k * 32, vram[k + 8 > TILES ? k + 8 - TILES : k + 8], 32);
        eyes plain = render_world(&st, S, NULL);
        check_world(&plain, &st, __LINE__);
        for (int k = 0; k < 2; k++) CHECK(!memcmp(hd.fb[k], plain.fb[k], hd.total * sizeof(uint32_t)));
        eyes_free(&hd);
        eyes_free(&plain);
    }
}

/* ---------------- sprites ---------------- */

static int16_t spr_disp[80];
static uint8_t spr_group[80], spr_main[80];

/* Every sprite with a depth, or none: groups of several entries, each somewhere on the ground. */
static void random_groups(vdp_stereo *st)
{
    int16_t at[12];
    for (int g = 0; g < 12; g++) at[g] = rows[rnd(STEREO_ROWS)];
    for (int k = 0; k < 80; k++) {
        spr_group[k] = (uint8_t)rnd(12);
        spr_main[k] = (uint8_t)rnd(2);
        spr_disp[k] = (int16_t)(spr_group[k] ? at[spr_group[k]] + rnd(3) : 77);     /* group 0: not to be used */
    }
    st->spr_disp = spr_disp; st->spr_group = spr_group; st->spr_main = spr_main;
}

/* Noise, with and without shadow mode, a pack, and depths for the sprites. */
static void test_everything(void)
{
    for (int S = 1; S <= 4; S++)
        for (int kind = 0; kind < 8; kind++) {
            int shadow = kind & 1, hd = kind & 2, sprites = kind & 4;
            busy_world(S >> 1 & 1);
            if (shadow) g_vreg[12] |= 0x08;
            if (hd) {
                make_pack(S);
                for (int t = 1; t <= TILES; t++) art[t].has_ref = 0;    /* the art's own colours */
            }
            vdp_stereo st = tilted(S, 50);
            if (sprites) random_groups(&st);
            eyes e = render_world(&st, S, hd ? &pack : NULL);
            check_world(&e, &st, __LINE__);
            eyes_free(&e);
        }
    /* no row table: the ground's depth is that of the lines */
    busy_world(1);
    vdp_stereo st = tilted(4, 50);
    random_groups(&st);
    st.row_disp = NULL;
    eyes e = render_world(&st, 4, NULL);
    check_world(&e, &st, __LINE__);
    eyes_free(&e);
    /* only one of the two tables: no depth data at all */
    for (int k = 0; k < 2; k++) {
        st = tilted(4, 50);
        eyes plain = render_world(&st, 4, NULL);
        if (k) st.spr_disp = spr_disp; else st.spr_group = spr_group;
        e = render_world(&st, 4, NULL);
        for (int eye = 0; eye < 2; eye++) CHECK(!memcmp(e.fb[eye], plain.fb[eye], e.total * sizeof(uint32_t)));
        eyes_free(&e);
        eyes_free(&plain);
    }
}

/* An empty world with plain patterns 1 to 9 in colours 1 to 9, and no sprite depths yet. */
static vdp_stereo sprite_scene(void)
{
    clear_scene();
    empty_world();
    for (int t = 1; t <= 9; t++) solid_tile(t, t);
    memset(spr_group, 0, sizeof spr_group);
    memset(spr_disp, 0, sizeof spr_disp);
    vdp_stereo st = tilted(4, 0);
    st.spr_disp = spr_disp; st.spr_group = spr_group;
    return st;
}

/* Plane A cells (or plane B's) from screen cell x, y on. */
static void block(int plane, int x, int y, int w, int h, int ent, int z)
{
    for (int c = 0; c < w * h; c++) {
        int at = (y + c / w) * HW + x + c % w + 2;
        world.cells[plane][at] = (uint16_t)ent;
        if (!plane) world.z[at] = (int16_t)z;
    }
}

/* On screen line `line`, colour c runs from game pixel x for w pixels, moved by disparity d, in both eyes. */
static void check_run(const eyes *e, int line, int c, int x, int w, int d, int at)
{
    for (int eye = 0; eye < 2; eye++) {
        int x0, x1, from = (x + EXT - HCROP) * 4 + stereo_eye_shift(d, eye);
        run_of(e, eye, line * 4, vdp_color(g_cram[c]), &x0, &x1);
        if (x0 == from && x1 == from + w * 4) continue;
        fprintf(stderr, "line %d: eye %d has colour %d at %d to %d, want %d to %d\n", at, eye, c, x0, x1, from, from + w * 4);
        exit(1);
    }
}

/* Two entries of one group on different rows move as one; an entry without a
 * group goes with the ground at its bottom edge, over its whole height. */
static void test_sprite_groups(void)
{
    vdp_stereo st = sprite_scene();
    /* drawn in the order 0, 5, 2: the tables go by entry, not by that order */
    put_sprite(0, 40, 30, 1, 1, entry(1, 0, 0, 0), 5);
    put_sprite(5, 60, 150, 1, 1, entry(2, 0, 0, 0), 2);
    memset(g_vram + 4 * 32, 0x33, 32 * 3);          /* patterns 3 to 6 in one colour */
    put_sprite(2, 80, 100, 1, 4, entry(3, 0, 0, 0), 0);
    spr_group[0] = spr_group[5] = 200;
    spr_disp[0] = spr_disp[5] = 13;
    spr_disp[2] = 21;                               /* no group: means nothing */
    eyes e = render_world(&st, 4, NULL);
    for (int l = 0; l < 8; l++) {
        check_run(&e, 30 + l, 1, 40, 8, 13, __LINE__);
        check_run(&e, 150 + l, 2, 60, 8, 13, __LINE__);
    }
    CHECK(ground[131] != ground[100] && ground[131] != 21);
    for (int l = 100; l < 132; l++) check_run(&e, l, 3, 80, 8, ground[131], __LINE__);
    eyes_free(&e);
    /* the bottom edge below the screen: the ground goes on there */
    st = sprite_scene();
    memset(g_vram + 4 * 32, 0x33, 32 * 3);
    put_sprite(0, 80, 210, 1, 4, entry(3, 0, 0, 0), 0);
    e = render_world(&st, 4, NULL);
    CHECK(rows[241 - STEREO_ROW_MIN] < 0);
    for (int l = 210; l < VDP_H; l++) check_run(&e, l, 3, 80, 8, rows[241 - STEREO_ROW_MIN], __LINE__);
    eyes_free(&e);
}

/* A far sprite of two entries, one of them over a plane A block. */
static void test_sprite_over_building(void)
{
    enum { LINE = 104, X = 160, FAR = 30, OTHER = 29 };
    static const struct { int z, spr, a, b, tile, near; } c[] = {
        { 100, 0, 0, -1, 1, 1 },        /* the sprite wins: it comes to the block's depth */
        { 100, 1, 1, -1, 1, 1 },
        { 100, 1, 0, -1, 1, 1 },
        { 0, 0, 0, -1, 1, 1 },          /* so it does over something flat that is nearer */
        { 100, 0, 1, -1, 1, 0 },        /* the block wins */
        { 100, 0, 0, 1, 1, 0 },         /* a high plane B hides both */
        { 100, 0, 0, 0, 1, 1 },         /* a low one does not */
        { 100, 0, 0, -1, 10, 0 },       /* over the block the sprite is empty */
    };
    for (int i = 0; i < (int)(sizeof c / sizeof *c); i++) {
        vdp_stereo st = sprite_scene();
        block(0, X / 8, LINE / 8, 1, 1, entry(4, 0, c[i].a, 0), c[i].z);
        if (c[i].b >= 0) block(1, X / 8, LINE / 8, 1, 1, entry(5, 0, c[i].b, 0), 0);
        solid_tile(11, 1);                          /* 10 is empty: a sprite of 10 and 11 */
        put_sprite(0, X, LINE, 1, 1, entry(c[i].tile, 0, c[i].spr, 0), 1);
        put_sprite(1, X + 40, LINE - 30, 1, 1, entry(2, 0, 0, 0), 2);
        put_sprite(2, X, LINE + 16, 1, 1, entry(3, 0, 0, 0), 0);
        spr_group[0] = spr_group[1] = 1; spr_disp[0] = spr_disp[1] = FAR;
        spr_group[2] = 2; spr_disp[2] = OTHER;
        /* the block is level, so its lowest line is the nearest */
        int wall = rows[LINE + 7 + c[i].z - STEREO_ROW_MIN], d = c[i].near ? wall : FAR;
        CHECK(wall < OTHER - 4);
        eyes e = render_world(&st, 4, NULL);
        check_run(&e, LINE - 30, 2, X + 40, 8, d, __LINE__);        /* the part beside the block goes with it */
        check_run(&e, LINE + 16, 3, X, 8, OTHER, __LINE__);         /* another group does not */
        if (c[i].near) check_run(&e, LINE, 1, X, 8, wall, __LINE__);
        eyes_free(&e);
    }
    /* already nearer than the block: it stays where it is */
    vdp_stereo st = sprite_scene();
    block(0, X / 8, LINE / 8, 1, 1, entry(4, 0, 0, 0), 20);
    put_sprite(0, X, LINE, 1, 1, entry(1, 0, 0, 0), 0);
    spr_group[0] = 1; spr_disp[0] = -3;
    eyes e = render_world(&st, 4, NULL);
    check_run(&e, LINE, 1, X, 8, -3, __LINE__);
    eyes_free(&e);
    /* over the window: screen depth */
    st = sprite_scene();
    g_vreg[3] = PLANE_A >> 10; g_vreg[17] = HWIN / 16;
    for (int k = 0; k < 64 * 32; k++) put16(PLANE_A + (uint32_t)k * 2, entry(4, 0, 0, 0));
    put_sprite(0, 16, LINE, 1, 1, entry(1, 0, 1, 0), 0);
    spr_group[0] = 1; spr_disp[0] = FAR;
    e = render_world(&st, 4, NULL);
    check_run(&e, LINE, 1, 16, 8, 0, __LINE__);
    eyes_free(&e);
}

/* From the tags to the picture: an object whose body is over a building comes nearer as a whole, and
 * neither its shadow nor another object comes with it. Its rotor over the building moves nothing. */
static void test_objects(void)
{
    enum { LINE = 104, X = 160, GROUND = 60, ROTOR = 0xFF2000, BODY = 0xFF2100, SHADOW = 0xFF2200, SHADOW_2 = 0xFF2300 };
    enum { THIS = 0xFF1000, OTHER = 0xFF1100, N = 9 };
    static const struct { int part, colour, x, y; } drawn[] = {     /* one table entry each */
        { ROTOR, 1, X, LINE }, { BODY, 2, X - 24, LINE }, { SHADOW, 3, X, LINE + 24 }, { SHADOW_2, 5, X - 24, LINE + 24 },
    };
    for (int over = -1; over < 4; over++) {         /* which of them is over the block */
        vdp_stereo st = sprite_scene();
        st.spr_main = spr_main;
        const int own = rows[GROUND - STEREO_ROW_MIN], wall = rows[LINE + 107 - STEREO_ROW_MIN];
        spr_tag t[N];
        uint8_t set[N];
        memset(t, 0, sizeof t);
        memset(set, 1, sizeof set);
        set[6] = 0;
        for (int i = 0; i < 4; i++) {
            put_sprite(i, drawn[i].x, drawn[i].y, 1, 1, entry(drawn[i].colour, 0, 0, 0), i + 1);
            t[i] = (spr_tag){ .gx = X, .gy = GROUND, .h = i < 2 ? 40 : 0, .shadow = i >= 2, .obj = THIS, .part = (uint32_t)drawn[i].part };
        }
        /* another object beside them; its tag even names the same part */
        put_sprite(4, X - 48, LINE, 1, 1, entry(6, 0, 0, 0), 5);
        t[4] = t[1];
        t[4].obj = OTHER;
        /* a second hardware sprite of the body, last in the table */
        put_sprite(5, X - 32, LINE + 48, 1, 1, entry(7, 0, 0, 0), 0);
        t[5] = t[1];
        t[7] = t[3];                                /* and of a shadow, not drawn */
        /* a part that stands farther away than the rest, and one left over from an earlier frame, not drawn */
        t[0].gy = GROUND - 30;
        t[8] = t[1];
        t[8].gy = LINE + 90;
        if (over >= 0) {
            int y = drawn[over].y;
            block(0, drawn[over].x / 8, y / 8, 1, 1, entry(4, 0, 0, 0), LINE + 100 - y);
        }
        stereo_sprites(t, set, N, rows, spr_disp, spr_group, spr_main);
        eyes e = render_world(&st, 4, NULL);
        int object = over == 1 ? wall : own;         /* the rotor alone moves nothing */
        CHECK(wall < own - 4);
        check_run(&e, LINE, 1, X, 8, object, __LINE__);
        check_run(&e, LINE, 2, X - 24, 8, object, __LINE__);
        check_run(&e, LINE + 48, 7, X - 32, 8, object, __LINE__);
        check_run(&e, LINE + 24, 3, X, 8, over == 2 ? wall : own, __LINE__);
        check_run(&e, LINE + 24, 5, X - 24, 8, over == 3 ? wall : own, __LINE__);
        check_run(&e, LINE, 6, X - 48, 8, own, __LINE__);
        eyes_free(&e);
        CHECK(!spr_group[6] && spr_group[7] && spr_group[7] == spr_group[3] && spr_group[8] == spr_group[1]);
    }
}

/* The rotor turns, and the body is cut off by the picture's edge: the body stays the main part, however
 * many sprites each has, and wherever they are in the table. */
static void test_main_part(void)
{
    enum { N = 12 };
    for (int rotor = 0; rotor <= 6; rotor++)
        for (int body = 0; body <= 3; body++)
            for (int turned = 0; turned < 2; turned++) {
                spr_tag t[N];
                uint8_t set[N];
                memset(set, 0, sizeof set);
                memset(t, 0, sizeof t);
                for (int i = 0; i < rotor + body; i++) {
                    int at = turned ? N - 1 - i : i;
                    set[at] = 1;
                    t[at].obj = 0xFF1000;
                    t[at].part = i < rotor ? 0xFF10C0 : 0xFF1120;
                }
                /* a shadow has a higher number still */
                int s = turned ? 0 : N - 1;
                set[s] = 1;
                t[s] = (spr_tag){ .shadow = 1, .obj = 0xFF1000, .part = 0xFF1180 };
                stereo_sprites(t, set, N, rows, spr_disp, spr_group, spr_main);
                for (int i = 0; i < N; i++)
                    CHECK(spr_main[i] == (set[i] && (t[i].shadow || !body || t[i].part == 0xFF1120)));
            }
}

/* What the tags give without anything in the way. */
static void test_object_depths(void)
{
    enum { N = 7 };
    sprite_scene();                                 /* fills rows */
    spr_tag t[N];
    static const uint8_t set[N] = { 1, 1, 1, 1, 1, 0, 1 };
    memset(t, 0, sizeof t);
    for (int i = 0; i < N; i++) t[i].obj = t[i].part = 0xFF1000u + 16 * (uint32_t)i;
    t[0].gy = STEREO_ROW_MIN - 500;                 /* beyond both ends of the table */
    t[1].gy = STEREO_ROW_MAX + 500;
    t[2].gy = 10; t[2].screen = 1;
    t[3].gy = 40;                                   /* two parts on different rows: the renderer takes the nearer one */
    t[4].gy = 90; t[4].obj = t[3].obj;
    t[5] = t[3];                                    /* not a tag */
    t[6].gy = 200; t[6].obj = t[3].obj; t[6].shadow = 1;
    stereo_sprites(t, set, N, rows, spr_disp, spr_group, spr_main);
    CHECK(spr_disp[0] == rows[0] && spr_disp[1] == rows[STEREO_ROWS - 1] && rows[0] > rows[STEREO_ROWS - 1]);
    CHECK(spr_disp[2] == 0 && rows[10 - STEREO_ROW_MIN] != 0);
    CHECK(rows[90 - STEREO_ROW_MIN] < rows[40 - STEREO_ROW_MIN]);
    CHECK(spr_group[3] == spr_group[4] && spr_disp[3] == rows[40 - STEREO_ROW_MIN] && spr_disp[4] == rows[90 - STEREO_ROW_MIN]);
    CHECK(!spr_group[5]);
    CHECK(spr_group[6] != spr_group[3] && spr_disp[6] == rows[200 - STEREO_ROW_MIN]);
    for (int i = 0; i < 4; i++)
        for (int k = 0; k < i; k++) CHECK(spr_group[i] && spr_group[i] != spr_group[k]);
}

/* The game's order decides between the layers and between two sprites, whatever is nearer. */
static void test_sprite_order(void)
{
    enum { LINE = 104, X = 160, FAR = 30, NEAR = -8 };
    /* a low sprite, near, under a high plane A and a high plane B on the ground */
    vdp_stereo st = sprite_scene();
    block(0, X / 8, LINE / 8, 1, 1, entry(4, 0, 1, 0), 0);
    block(1, X / 8 + 1, LINE / 8, 1, 1, entry(5, 0, 1, 0), 0);
    put_sprite(0, X - 8, LINE, 4, 1, entry(20, 0, 0, 0), 0);
    memset(g_vram + 20 * 32, 0x11, 32 * 4);
    spr_group[0] = 1; spr_disp[0] = NEAR;
    eyes e = render_world(&st, 4, NULL);
    check_run(&e, LINE, 4, X, 8, ground[LINE], __LINE__);
    check_run(&e, LINE, 5, X + 8, 8, ground[LINE], __LINE__);
    eyes_free(&e);
    /* a far sprite drawn over a near one stays whole */
    st = sprite_scene();
    put_sprite(3, X - 8, LINE, 4, 1, entry(20, 0, 1, 0), 0);
    put_sprite(0, X, LINE, 1, 1, entry(2, 0, 0, 0), 3);
    memset(g_vram + 20 * 32, 0x11, 32 * 4);
    spr_group[0] = 1; spr_disp[0] = FAR;
    spr_group[3] = 2; spr_disp[3] = NEAR;
    e = render_world(&st, 4, NULL);
    check_run(&e, LINE, 2, X, 8, FAR, __LINE__);
    eyes_free(&e);
}

/* A shadow operator darkens what lies under the sprite's own place, and comes
 * as near as a block that it darkens, also a high one. */
static void test_sprite_shadow(void)
{
    enum { LINE = 104, X = 160, FAR = 30 };
    for (int on_block = 0; on_block < 2; on_block++) {
        vdp_stereo st = sprite_scene();
        g_vreg[12] |= 0x08;
        block(1, 0, 0, HW - 2, HH, entry(5, 0, 1, 0), 0);           /* high: not in shadow by itself */
        if (on_block) block(0, X / 8 + 1, LINE / 8, 1, 1, entry(4, 0, 1, 0), 100);
        solid_tile(12, 15);
        put_sprite(0, X, LINE, 1, 1, entry(12, 3, 0, 0), 1);
        put_sprite(1, X + 8, LINE, 1, 1, entry(12, 3, 0, 0), 0);
        spr_group[0] = spr_group[1] = 1; spr_disp[0] = spr_disp[1] = FAR;
        int d = on_block ? rows[LINE + 107 - STEREO_ROW_MIN] : FAR;
        eyes e = render_world(&st, 4, NULL);
        for (int eye = 0; eye < 2; eye++) {
            int x0, x1, from = (X + EXT - HCROP) * 4 + stereo_eye_shift(d, eye);
            run_of(&e, eye, (LINE + 7) * 4, dac(5, -1), &x0, &x1);
            CHECK(x0 == from && x1 == from + (on_block ? 32 : 64));
            if (on_block) {
                run_of(&e, eye, (LINE + 7) * 4, dac(4, -1), &x0, &x1);
                CHECK(x0 == from + 32 && x1 == from + 64);
            }
        }
        eyes_free(&e);
    }
}

/* Replacement art for one pattern: columns from..to - 1 of every pixel's four are there. */
static void art_columns(int tile, int from, int to)
{
    static uint32_t texels[TILES + 1][32 * 32];
    for (int i = 0; i < 32 * 32; i++) texels[tile][i] = i % 4 >= from && i % 4 < to ? 0xFF102030u + (uint32_t)tile : 0;
    art[tile] = (vdp_hd_tile){ .rgba = texels[tile] };
    pack.tile[tile] = &art[tile];
}

/* With art, a sprite is over a block only where texels of both are there, and
 * a high plane B hides only what its own texels cover. */
static void test_sprite_art(void)
{
    enum { LINE = 104, X = 160, FAR = 30 };
    static const struct { int spr[2], a[2], b[2], op, high, near; } c[] = {
        { { 0, 2 }, { 0, 4 }, { 0, 0 }, 0, 0, 1 },
        { { 0, 2 }, { 2, 4 }, { 0, 0 }, 0, 0, 0 },
        { { 0, 2 }, { 1, 4 }, { 0, 0 }, 0, 0, 1 },
        { { 0, 2 }, { 0, 4 }, { 0, 2 }, 0, 0, 0 },
        { { 0, 2 }, { 0, 4 }, { 1, 4 }, 0, 0, 1 },
        { { 0, 0 }, { 0, 4 }, { 0, 0 }, 0, 0, 0 },
        { { 0, 0 }, { 0, 4 }, { 0, 0 }, 1, 0, 1 },      /* an operator needs no texels */
        { { 0, 0 }, { 0, 4 }, { 0, 4 }, 1, 1, 0 },      /* and its own priority does not matter */
        { { 0, 0 }, { 0, 4 }, { 0, 3 }, 1, 0, 1 },
    };
    for (int i = 0; i < (int)(sizeof c / sizeof *c); i++) {
        vdp_stereo st = sprite_scene();
        g_vreg[12] |= 0x08;
        make_pack(4);
        memset(pack.tile, 0, sizeof pack.tile);
        solid_tile(12, 15);
        block(0, X / 8, LINE / 8, 1, 1, entry(4, 0, 0, 0), 100);
        block(1, X / 8, LINE / 8, 1, 1, entry(5, 0, 1, 0), 0);
        art_columns(c[i].op ? 12 : 1, c[i].spr[0], c[i].spr[1]);
        art_columns(4, c[i].a[0], c[i].a[1]);
        art_columns(5, c[i].b[0], c[i].b[1]);
        put_sprite(0, X, LINE, 1, 1, c[i].op ? entry(12, 3, c[i].high, 0) : entry(1, 0, 0, 0), 1);
        put_sprite(1, X + 40, LINE, 1, 1, entry(2, 0, 1, 0), 0);
        spr_group[0] = spr_group[1] = 1; spr_disp[0] = spr_disp[1] = FAR;
        eyes e = render_world(&st, 4, &pack);
        check_run(&e, LINE, 2, X + 40, 8, c[i].near ? rows[LINE + 107 - STEREO_ROW_MIN] : FAR, __LINE__);
        check_world(&e, &st, __LINE__);
        eyes_free(&e);
    }
    /* an operator without texels is still drawn before the sprite after it */
    vdp_stereo st = sprite_scene();
    g_vreg[12] |= 0x08;
    memset(pack.tile, 0, sizeof pack.tile);
    solid_tile(12, 15);
    art_columns(12, 0, 0);
    put_sprite(0, X, LINE, 1, 1, entry(12, 3, 0, 0), 1);
    put_sprite(1, X + 8, LINE, 1, 1, entry(2, 0, 1, 0), 0);
    spr_group[0] = 1; spr_disp[0] = FAR;
    spr_group[1] = 2; spr_disp[1] = 0;
    eyes e = render_world(&st, 4, &pack);
    int x0, x1;
    run_of(&e, 1, LINE * 4, vdp_color(g_cram[2]), &x0, &x1);
    CHECK(x1 - x0 == 32 - FAR / 2);
    eyes_free(&e);
}

/* Sprites that leave a picture as wide as the renderer goes, on both sides. */
static void test_sprite_edges(void)
{
    static uint32_t fb[2][VDP_MAX_W * 4 * VDP_H * 4];
    int16_t none[VDP_H] = { 0 };
    clear_scene();
    solid_tile(1, 1);
    put_sprite(0, -352, 50, 1, 1, entry(1, 0, 0, 0), 1);
    put_sprite(1, 320 + 352 - 8, 50, 1, 1, entry(1, 0, 0, 0), 0);
    for (int d = -30; d <= 30; d += 60) {
        spr_group[0] = 1; spr_group[1] = 2;
        spr_disp[0] = spr_disp[1] = (int16_t)d;
        vdp_stereo st = { .scale = 4, .line_disp = none, .spr_disp = spr_disp, .spr_group = spr_group,
                          .fb = { fb[0], fb[1] }, .pitch = VDP_MAX_W * 4 };
        vdp_render_opts o = { .ext_left = 352, .ext_right = 352, .wide_sprites = 1, .stereo = &st };
        vdp_render(low, VDP_MAX_W, &o);
        for (int eye = 0; eye < 2; eye++) {
            int shift = stereo_eye_shift(d, eye);
            for (int X = 0; X < VDP_MAX_W * 4; X++) {
                int in = (X >= shift && X < shift + 32) || (X >= VDP_MAX_W * 4 - 32 + shift && X < VDP_MAX_W * 4 + shift);
                CHECK(fb[eye][50 * 4 * VDP_MAX_W * 4 + X] == vdp_color(g_cram[in ? 1 : BACK]));
            }
        }
    }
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
    test_heights();
    test_building();
    test_holes();
    test_flat();
    test_seam();
    test_near_but_below();
    test_window();
    test_bare();
    test_heights_pack();
    test_everything();
    test_sprite_groups();
    test_sprite_over_building();
    test_objects();
    test_main_part();
    test_object_depths();
    test_sprite_order();
    test_sprite_shadow();
    test_sprite_art();
    test_sprite_edges();
    puts("stereo render: all checks passed");
    return 0;
}
