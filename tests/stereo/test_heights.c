/* Tests of the heights of the overlay's cells (games/strike_world.c): in the
 * frames in which the game's object list is found cut short, a height is
 * kept, but never for longer than it says; and where an object's depth map ends
 * before its wall does, the wall goes on, but no shadow or paving stands up.
 * The machine is stood in for below. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "strike_engine.h"

/* Not assert(): the checks must run in Release builds too. */
#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c); \
    exit(1); } } while (0)

uint8_t g_rom[0x400000], g_ram[0x10000], g_vram[0x10000], g_vreg[32];
uint16_t g_cram[64], g_vsram[40];
uint32_t g_rom_size;
uint64_t g_frame, g_ws_flight_frame;
int vdp_display_width(void) { return 320; }

/* A small world in RAM, laid out as Desert Strike's: a list of objects, each
 * a block of 2 by 3 cells standing on the ground, all from one tile map. */
#define LEVEL    0xFF1000u
#define OVERLAY  0xFF1500u                         /* layer records */
#define GROUND   0xFF1600u
#define TILEMAP  0xFF2000u
#define OBJ(i)   (0xFF3000u + (uint32_t)(i) * 0x40)
#define BLOCK(i) (0xFF4000u + (uint32_t)(i) * 0x10)
#define PLANE    0xC000u                           /* plane A in VRAM */
#define OBJECTS  4                                 /* in view; one more is not */
#define X0(i)    (4 + 5 * (i))                     /* cells */
#define Y0       10
static const strike_cfg cfg = { 0xFF0100, 0, 0, 0xFF0104, GROUND, OVERLAY, 1, 0xFF0108, 0x01, 0, 0x34 };

static void ram16(uint32_t a, int v) { g_ram[a & 0xFFFF] = (uint8_t)(v >> 8); g_ram[(a + 1) & 0xFFFF] = (uint8_t)v; }
static void ram32(uint32_t a, uint32_t v) { ram16(a, (int)(v >> 16)); ram16(a + 2, (int)(v & 0xFFFF)); }
static void entry(int tx, int ty, int e)
{
    uint32_t a = PLANE + (uint32_t)((ty & 63) << 7 | (tx & 63) << 1);
    g_vram[a] = (uint8_t)(e >> 8);
    g_vram[a + 1] = (uint8_t)e;
}

/* The list holds the first n objects. */
static void list(int n)
{
    ram32(cfg.obj_head, n ? OBJ(0) : 0);
    for (int i = 0; i < n; i++) ram32(OBJ(i), i + 1 < n ? OBJ(i + 1) : 0);
}

static void scroll_to(int x)
{
    ram16(OVERLAY + 0x4A, x);
    g_vram[0] = (uint8_t)(-x >> 8);                /* the scroll table */
    g_vram[1] = (uint8_t)-x;
}

static void setup(void)
{
    memset(g_ram, 0, sizeof g_ram);
    memset(g_vram, 0, sizeof g_vram);
    g_vreg[2] = PLANE >> 10;
    g_vreg[12] = 0x81;
    ram32(cfg.level_ptr, LEVEL);
    ram32(cfg.tileset_ptr, 0xFF1100);
    ram32(0xFF1100, 0xFF1200);
    for (int k = 0; k < 0x20; k += 0x10) { ram16(OVERLAY + k + 4, 60); ram16(OVERLAY + k + 6, 60); }    /* drawn: all */
    ram16(TILEMAP, 2);                             /* stride */
    ram32(TILEMAP + 0x16, 0xFF2100);               /* pattern 0x34 everywhere */
    memset(&g_vram[0x34 * 32], 0x11, 32);
    memset(&g_vram[0x35 * 32], 0x22, 32);
    for (int i = 0; i <= OBJECTS; i++) {
        ram32(OBJ(i) + 0x08, BLOCK(i));
        ram32(OBJ(i) + 0x0C, 0xFF2200);
        ram32(OBJ(i) + 0x10, 0xFF2300);
        ram16(OBJ(i) + 0x18, 1);
        ram32(BLOCK(i), TILEMAP);
        ram16(BLOCK(i) + 4, Y0); ram16(BLOCK(i) + 6, X0(i));
        ram16(BLOCK(i) + 8, Y0 + 3); ram16(BLOCK(i) + 10, X0(i) + 2);
        if (i == OBJECTS) { ram16(BLOCK(i) + 4, 50); ram16(BLOCK(i) + 8, 53); }     /* below the picture */
        else for (int k = 0; k < 6; k++) entry(X0(i) + k % 2, Y0 + k / 2, 0x34);
    }
    ram32(0xFF2200 + 0x0C, 0xFF2400);              /* the depth map: all 0, so the ground line is the position */
    ram16(0xFF2300 + 0x10, (Y0 + 3) * 8);
    list(OBJECTS);
    strike_ws_heights(&cfg, NULL, NULL, NULL);
}

static vdp_world_plane wp[2];
static int16_t z[(VDP_MAX_W / 8 + 2) * (VDP_H / 8 + 2)];
static uint8_t slope[(VDP_MAX_W / 8 + 2) * (VDP_H / 8 + 2)];

static void heights(void)
{
    memset(z, 0x55, sizeof z);
    CHECK(strike_ws_heights(&cfg, &wp[0], z, slope));
}
static void frame(uint64_t n)
{
    g_frame = n;
    CHECK(strike_ws_world(&cfg, wp, 0, 0));
    heights();
}

/* Cells of object i that stand: 6 or 0. Each has the right height or none. */
static int stands(int i)
{
    int n = 0;
    for (int k = 0; k < 6; k++) {
        int c = (Y0 + k / 2 - wp[0].cy0) * wp[0].w + X0(i) + k % 2 - wp[0].cx0;
        CHECK((z[c] == 24 - k / 2 * 8 && slope[c] == 1) || (z[c] == 0 && slope[c] == 0));
        n += z[c] != 0;
    }
    return n;
}
static void check_at(int line, int a, int b, int c, int d)
{
    int want[OBJECTS] = { a, b, c, d }, all = 0, ok = 1;
    for (int i = 0; i < OBJECTS; i++) ok &= stands(i) == want[i];
    for (int k = 0; k < wp[0].w * wp[0].h; k++) all += z[k] != 0;
    if (ok && all == a + b + c + d) return;        /* and nothing anywhere else */
    fprintf(stderr, "line %d: %d %d %d %d cells stand, %d in all\n", line, stands(0), stands(1), stands(2), stands(3), all);
    exit(1);
}
#define check(a, b, c, d) check_at(__LINE__, a, b, c, d)

/* One object alone, WW by WH cells. Its patterns: S = solid, d = dithered (every
 * other pixel), . = empty. Its depth map: the ground line, in rows from its
 * top, or -1 where nothing stands. */
enum { WW = 6, WH = 8 };
static const int covered[WW] = { 7, 7, 7, -1, -1, -1 };
static void wall(const char *const rows[WH], const int line[WW])
{
    static uint32_t n;
    setup();
    ram32(cfg.level_ptr, LEVEL + 0x40 + n++ % 4 * 4);      /* another level: nothing cached */
    for (int i = 0; i < OBJECTS; i++)
        for (int k = 0; k < 6; k++) entry(X0(i) + k % 2, Y0 + k / 2, 0);
    list(1);
    ram16(BLOCK(0) + 8, Y0 + WH);
    ram16(BLOCK(0) + 10, X0(0) + WW);
    ram16(TILEMAP, WW);
    ram16(0xFF2300 + 0x10, Y0 * 8);
    memset(&g_vram[0x34 * 32], 0x48, 32);
    memset(&g_vram[0x35 * 32], 0x20, 32);
    memset(&g_vram[0x36 * 32], 0, 32);
    for (int k = 0; k < WW * WH; k++) {
        int c = rows[k / WW][k % WW], tile = c == 'S' ? 0x34 : c == 'd' ? 0x35 : 0x36;
        ram16(0xFF2100 + (uint32_t)k * 2, tile - 0x34);
        g_ram[0x2400 + k] = (uint8_t)(line[k % WW] < 0 ? 0x80 : line[k % WW] * 8);
        entry(X0(0) + k % WW, Y0 + k / WW, tile);
    }
    frame(100);
}
/* The heights of a column's cells from the top, each a digit: z / 8, or - for a cell that is level. */
static const char *column(int i)
{
    static char t[WH + 1];
    for (int j = 0; j < WH; j++) {
        int k = (Y0 + j - wp[0].cy0) * wp[0].w + X0(0) + i - wp[0].cx0;
        CHECK(z[k] % 8 == 0 && z[k] < 80 && (!slope[k] || z[k]));
        t[j] = (char)(slope[k] ? '0' + z[k] / 8 : z[k] ? '-' : '0');
    }
    return t;
}
#define col(i, want) do { if (strcmp(column(i), want)) { \
    fprintf(stderr, "%s:%d: column %d is %s, want %s\n", __FILE__, __LINE__, i, column(i), want); \
    exit(1); } } while (0)

static void test_walls(void)
{
    /* the map covers half of a wall: the rest has the same height on the same row, but not where it is empty */
    static const char *const half[WH] = { "SSS...", "SSSS..", "SSSSS.", "SSSSSS", "SSSSS.", "SSSSSS", "SSSSSS", "...SSS" };
    static const int none[WW] = { -1, -1, -1, -1, -1, -1 }, right[WW] = { -1, -1, -1, 7, 7, 7 };
    static const int gap[WW] = { 7, 7, -1, 7, 7, 7 }, steps[WW] = { 7, -1, -1, -1, 8, -1 }, two_right[WW] = { -1, -1, 7, -1, -1, 8 };
    wall(half, covered);
    for (int i = 0; i < 3; i++) col(i, "76543210");
    col(3, "06543210");
    col(4, "00543210");
    col(5, "00040210");
    /* no depth map: a tree, or a road */
    wall(half, none);
    for (int i = 0; i < WW; i++) col(i, "00000000");

    /* the same to the left, and in the middle */
    static const char *const full[WH] = { "SSSSSS", "SSSSSS", "SSSSSS", "SSSSSS", "SSSSSS", "SSSSSS", "SSSSSS", "......" };
    wall(full, right);
    for (int i = 0; i < WW; i++) col(i, "76543210");
    wall(full, gap);
    col(2, "76543210");
    /* the nearest one counts, the left one if both are as near */
    static const char *const two[WH] = { "SSSSSS", "SSSSSS", "SSSSSS", "SSSSSS", "SSSSSS", "SSSSSS", "SSSSSS", "SSSSSS" };
    wall(two, steps);
    for (int i = 0; i < WW; i++) col(i, i < 3 ? "-7654321" : "87654321");
    wall(two, two_right);
    for (int i = 0; i < WW; i++) col(i, i < 4 ? "-7654321" : "87654321");

    /* a painted shadow is dithered: it lies on the ground, however far up the picture it goes */
    static const char *const shadow[WH] = { "SSSd..", "SSSdd.", "SSSddd", "SSSddd", "SSSddd", "SSSddd", "SSSddd", "......" };
    wall(shadow, covered);
    col(2, "76543210");
    for (int i = 3; i < WW; i++) col(i, "00000000");
    /* half of the cells solid is a wall with an edge, less is not */
    static const char *const edge[WH] = { "SSSddd", "SSSddd", "SSSddd", "SSSSdS", "SSSSSS", "SSSSSS", "SSS...", "......" };
    wall(edge, covered);
    col(3, "76543200");
    col(4, "00000000");
    col(5, "76543200");

    /* paving is solid, but low: from 32 up it is a wall */
    static const char *const low[WH] = { "SSS...", "SSS...", "SSS...", "SSSS..", "SSSSS.", "SSSSSS", "SSSSSS", "...SSS" };
    wall(low, covered);
    col(3, "00043210");
    col(4, "00000000");
    col(5, "00000000");
    /* and beside something low (16 high, on a long apron) nothing is a wall */
    static const int flat[WW] = { 2, 2, 2, -1, -1, -1 };
    wall(full, flat);
    CHECK(column(2)[0] == '-');
    for (int i = 3; i < WW; i++) col(i, "00000000");

    /* a second wall in front of the first, from the fourth row on: beside it too */
    wall(full, covered);
    for (int j = 3; j < WH; j++) g_ram[0x2400 + j * WW + 2] = 9 * 8;
    ram32(cfg.level_ptr, LEVEL + 0x80);
    frame(101);
    for (int i = 2; i < WW; i++) col(i, "76565430");

    /* the game loads the patterns while the object is already there: heights follow */
    wall(shadow, covered);
    memset(&g_vram[0x35 * 32], 0x11, 32);
    frame(101);
    col(3, "76543210");
    memset(&g_vram[0x35 * 32], 0x20, 32);
    frame(102);
    col(3, "00000000");
    /* solid means all of its rows */
    for (int q = 0; q < 4; q++) {
        memset(&g_vram[0x35 * 32], 0x11, 32);
        memset(&g_vram[0x35 * 32 + q * 8], 0x20, 8);
        frame(103 + (uint64_t)q);
        col(3, "00000000");
    }
}

/* A block pointer to something else can give a rectangle as wide as the tables
 * hold. Looking for the nearest column with data must not stall the game then:
 * the time of the search from each column for itself was over a second. */
static void test_garbage(void)
{
    enum { WIDE = 32767, DEPTH = 0x10000 };
    static const int at[] = { -1, 0, WIDE / 2, WIDE - 1 };     /* the only column with data; -1: none */
    g_rom_size = DEPTH + WIDE;
    for (int t = 0; t < 4; t++) {
        double best = 1e9;
        for (int k = 0; k < 3; k++) {              /* the best of three, in processor time: other programs don't count */
            setup();
            ram32(cfg.level_ptr, LEVEL + 0x40 + (uint32_t)k * 4);
            list(1);
            ram16(BLOCK(0) + 4, Y0); ram16(BLOCK(0) + 6, 0);
            ram16(BLOCK(0) + 8, Y0 + 1); ram16(BLOCK(0) + 10, WIDE);
            ram16(TILEMAP, WIDE);
            ram32(0xFF2200 + 0x0C, DEPTH);
            memset(&g_rom[DEPTH], 0x80, WIDE);
            if (at[t] >= 0) g_rom[DEPTH + at[t]] = 0;
            CHECK(strike_ws_world(&cfg, wp, 0, 0));
            clock_t start = clock();
            heights();
            double ms = 1000.0 * (double)(clock() - start) / CLOCKS_PER_SEC;
            if (ms < best) best = ms;
        }
        if (best > 50) { fprintf(stderr, "a garbage rectangle, column %d: %.0f ms\n", at[t], best); exit(1); }
        for (int k = 0; k < wp[0].w * wp[0].h; k++) CHECK(!z[k] || (at[t] == 0 && k == (Y0 - wp[0].cy0) * wp[0].w));
    }
    g_rom_size = 0;
}

/* A cell without height, then a height in a frame that finds the list cut short. */
static void test_rise(void)
{
    setup();
    memset(&g_vram[0x34 * 32], 0, 32);             /* not loaded yet: empty cells don't stand */
    frame(100); check(0, 0, 0, 0);
    memset(&g_vram[0x34 * 32], 0x11, 32);
    list(3);
    frame(101); check(6, 6, 6, 0);
}

int main(void)
{
    test_walls();
    test_garbage();
    test_rise();

    /* cut short: the heights stay for two frames, not for a third */
    setup();
    frame(100); check(6, 6, 6, 6);
    list(2);
    frame(101); check(6, 6, 6, 6);
    frame(102); check(6, 6, 6, 6);
    frame(103); check(6, 6, 0, 0);
    frame(104); check(6, 6, 0, 0);

    /* shorter and shorter: two frames for each */
    setup();
    frame(100);
    list(3); frame(101); check(6, 6, 6, 6);
    list(2); frame(102); check(6, 6, 6, 6);
    list(1); frame(103); check(6, 6, 6, 0);
    list(0); frame(104); check(6, 6, 0, 0);
    frame(105); check(6, 0, 0, 0);
    frame(106); check(0, 0, 0, 0);

    /* an object out of view left the list just before: that uses nothing up */
    for (uint64_t n = 102; n < 105; n++) {
        setup();
        list(5);
        frame(100);
        list(4);
        for (uint64_t k = 101; k < n; k++) { frame(k); check(6, 6, 6, 6); }
        list(2);
        frame(n); check(6, 6, 6, 6);
        frame(n + 1); check(6, 6, 6, 6);
        frame(n + 2); check(6, 6, 0, 0);
    }

    /* whole again in between: a new start */
    setup();
    frame(100);
    for (int k = 0; k < 3; k++) {
        list(1); frame(101 + 3 * (uint64_t)k); check(6, 6, 6, 6);
        frame(102 + 3 * (uint64_t)k); check(6, 6, 6, 6);
        list(4); frame(103 + 3 * (uint64_t)k); check(6, 6, 6, 6);
    }

    /* the same frame asked for again: the same answer, and no frame used up */
    setup();
    frame(100);
    list(2);
    for (int k = 0; k < 5; k++) { frame(101); check(6, 6, 6, 6); heights(); check(6, 6, 6, 6); }
    frame(102); check(6, 6, 6, 6);
    for (int k = 0; k < 3; k++) { frame(103); check(6, 6, 0, 0); }

    /* a cell that was drawn anew has lost its height at once */
    setup();
    frame(100);
    list(2);
    entry(X0(2), Y0, 0x35);
    entry(X0(3) + 1, Y0 + 2, 0);
    frame(101); check(6, 6, 5, 5);
    entry(X0(2), Y0, 0x34);                        /* and does not get it back */
    frame(102); check(6, 6, 5, 5);

    /* no fewer objects than before: the list is whole, and one is gone */
    setup();
    list(3);
    frame(100); check(6, 6, 6, 0);
    ram32(OBJ(1), OBJ(3));                         /* the fourth for the third */
    ram32(OBJ(3), 0);
    frame(101); check(6, 6, 0, 6);

    /* the same, after the list really got shorter: the old length is forgotten */
    setup();
    list(5);
    frame(100);
    list(4);
    frame(101); check(6, 6, 6, 6);
    ram32(OBJ(1), OBJ(3));
    ram32(OBJ(3), OBJ(4));
    ram32(OBJ(4), 0);
    frame(102); check(6, 6, 0, 6);

    /* kept at its place in the world, not on the screen */
    setup();
    scroll_to(16);
    frame(100);
    list(2);
    scroll_to(27);
    frame(101); check(6, 6, 6, 6);
    scroll_to(9);
    frame(102); check(6, 6, 6, 6);

    /* only from the frame right before: not after a gap, or a step back */
    static const uint64_t then[] = { 102, 99, 98, 5000, 0 };
    for (int k = 0; k < 5; k++) {
        setup();
        frame(100);
        list(2);
        frame(then[k]); check(6, 6, 0, 0);
    }

    /* a state was loaded: nothing of before it, even if the numbers fit */
    for (uint64_t n = 101; n < 103; n++) {
        setup();
        frame(100);
        frame(101);
        CHECK(!strike_ws_heights(&cfg, NULL, NULL, NULL));
        list(2);
        frame(n); check(6, 6, 0, 0);
    }

    /* another level, or a screen without the playfield in between */
    setup();
    frame(100);
    list(2);
    ram32(cfg.level_ptr, LEVEL + 0x80);
    frame(101); check(6, 6, 0, 0);

    puts("heights: ok");
    return 0;
}
