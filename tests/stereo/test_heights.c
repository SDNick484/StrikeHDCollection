/* Tests of the heights of the overlay's cells (games/strike_world.c) in the
 * frames in which the game's object list is found cut short: a height is
 * kept, but never for longer than it says. The machine is stood in for below. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

int main(void)
{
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
