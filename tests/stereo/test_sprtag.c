/* Tests of the sprite tags (src/runtime/sprtag.c), above all of when a tag
 * is no longer given out. The machine is stood in for below. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cpu.h"
#include "game.h"

/* Not assert(): the checks must run in Release builds too. */
#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c); \
    exit(1); } } while (0)

uint8_t g_vram[0x10000], g_vreg[32];
uint64_t g_frame;
int32_t g_ws_ext;
void (*gen_vblank_cb)(void);
static uint8_t ram[0x10000];

uint32_t gen_read16(uint32_t a)
{
    a &= 0xFFFFFF;
    if (a < 0x400000) return 0;                    /* an empty ROM */
    CHECK(a >= 0xE00000);                          /* reading an I/O port has side effects */
    return (uint32_t)(ram[a & 0xFFFE] << 8 | ram[(a & 0xFFFE) + 1]);
}
const game_module *game_identify_rom(void) { return NULL; }

#define TABLE  0x0400u                             /* the sprite table in VRAM */
#define BUFFER 0xFF4A00u                           /* Urban Strike's table in RAM */
#define OBJ    0xFF1000u
#define PART   0xFF2000u
#define POS    0xFF3000u

static void put16(uint8_t *mem, uint32_t a, int v)
{
    mem[a & 0xFFFF] = (uint8_t)(v >> 8);
    mem[(a & 0xFFFF) + 1] = (uint8_t)v;
}
static void ram16(uint32_t a, int v) { put16(ram, a, v); }

/* A part placed at 100, 50, 16 above an object that is 20 above the ground. */
static void setup(void)
{
    memset(g_vram, 0, sizeof g_vram);
    memset(ram, 0, sizeof ram);
    memset(g_vreg, 0, sizeof g_vreg);
    g_vreg[5] = TABLE >> 9;
    g_vreg[12] = 0x81;
    g_frame = 100;
    static const uint32_t pos_off[2] = { 0x28, 0x22 };   /* Desert; Jungle and Urban */
    for (int i = 0; i < 2; i++) {
        ram16(OBJ + pos_off[i], POS >> 16);
        ram16(OBJ + pos_off[i] + 2, POS & 0xFFFF);
    }
    ram16(POS + 8, 20);
    ram16(PART + 0x1C, 100);
    ram16(PART + 0x1E, 50);
    ram16(PART + 0x20, 16);
    g_sprtag_on = 1;
    sprtag_reset();
}

/* Entry i of a table: words that differ from entry to entry. */
static void entry(uint8_t *mem, uint32_t table, int i)
{
    put16(mem, table + (uint32_t)i * 8, 178 + i);
    put16(mem, table + (uint32_t)i * 8 + 2, 0x0500 | (i + 1));
    put16(mem, table + (uint32_t)i * 8 + 4, 0x2300 + i);
    put16(mem, table + (uint32_t)i * 8 + 6, 228 + i);
}

static int has(int i) { spr_tag t; return sprtag_get(i, &t); }

static void test_contents(void)
{
    spr_tag t;
    setup();
    CHECK(!has(0) && !has(79));                    /* nothing tagged yet */
    entry(g_vram, TABLE, 3);
    spr_tag_direct(0, 4, OBJ, PART);               /* the count includes the entry just written */
    CHECK(!has(2) && !has(4));
    CHECK(sprtag_get(3, &t));
    CHECK(t.gx == 100 && t.gy == 86 && t.h == 36 && !t.shadow && !t.screen);
    CHECK(t.obj == OBJ && t.part == PART);

    ram[(PART + 0x22) & 0xFFFF] = 4;               /* a shadow */
    ram[(OBJ + 0x26) & 0xFFFF] = 0x80;             /* and, in Desert Strike, screen space */
    ram[(OBJ + 0x2F) & 0xFFFF] = 0xF8;             /* in Urban Strike, on a surface at -8 */
    spr_tag_direct(0, 4, OBJ, PART);
    CHECK(sprtag_get(3, &t) && t.shadow && t.screen && t.h == 0 && t.gy == 50);
    spr_tag_direct(1, 4, OBJ, PART);
    CHECK(sprtag_get(3, &t) && t.shadow && !t.screen && t.h == 0 && t.gy == 50);
    entry(ram, BUFFER, 3);
    spr_tag_buffered(OBJ, PART, BUFFER + 4 * 8);
    spr_tag_commit();
    CHECK(sprtag_get(3, &t) && t.shadow && !t.screen && t.h == -8 && t.gy == 42);
}

static void test_changed_entry(void)
{
    static const struct { int byte, kept; } c[8] = {
        { 0, 0 }, { 1, 0 }, { 2, 0 }, { 3, 1 /* link */ }, { 4, 0 }, { 5, 0 }, { 6, 0 }, { 7, 0 } };
    setup();
    entry(g_vram, TABLE, 0);
    spr_tag_direct(1, 1, OBJ, PART);
    CHECK(has(0));
    for (int i = 0; i < 8; i++) {
        g_vram[TABLE + (uint32_t)c[i].byte] ^= 1;
        if (has(0) != c[i].kept) {
            fprintf(stderr, "entry byte %d changed: tag %s\n", c[i].byte, c[i].kept ? "lost" : "kept");
            exit(1);
        }
        g_vram[TABLE + (uint32_t)c[i].byte] ^= 1;
        CHECK(has(0));
    }
}

static void test_later_frame(void)
{
    setup();
    entry(g_vram, TABLE, 0);
    spr_tag_direct(1, 1, OBJ, PART);
    g_frame = 101;
    CHECK(has(0));
    g_frame = 99;                                  /* a state load or rewind went back */
    CHECK(!has(0));
    spr_tag_direct(1, 1, OBJ, PART);               /* the game writes the entry again */
    CHECK(has(0));
}

static void test_bounds(void)
{
    setup();
    for (int i = 0; i < 82; i++) entry(g_vram, TABLE, i);
    spr_tag_direct(1, 0, OBJ, PART);
    spr_tag_direct(1, 81, OBJ, PART);
    spr_tag_buffered(OBJ, PART, BUFFER);
    spr_tag_buffered(OBJ, PART, BUFFER + 81 * 8);
    spr_tag_commit();
    for (int i = 0; i < 80; i++) CHECK(!has(i));
    spr_tag_direct(1, 1, OBJ, PART);
    spr_tag_direct(1, 80, OBJ, PART);
    CHECK(has(0) && has(79));
    CHECK(!has(-1) && !has(80) && !has(1000));
}

static void test_pending(void)
{
    setup();
    entry(ram, BUFFER, 0);
    entry(g_vram, TABLE, 0);                       /* the copy itself is the game's */
    spr_tag_buffered(OBJ, PART, BUFFER + 8);
    CHECK(!has(0));
    spr_tag_commit();
    CHECK(has(0));
}

static void test_reset(void)
{
    setup();
    entry(ram, BUFFER, 0);
    entry(g_vram, TABLE, 0);
    spr_tag_direct(1, 1, OBJ, PART);
    CHECK(has(0));
    sprtag_reset();
    CHECK(!has(0));
    spr_tag_buffered(OBJ, PART, BUFFER + 8);
    sprtag_reset();
    spr_tag_commit();                              /* nothing waits any more */
    CHECK(!has(0));
}

static void test_off(void)
{
    setup();
    entry(ram, BUFFER, 0);
    entry(g_vram, TABLE, 0);
    g_sprtag_on = 0;
    spr_tag_direct(1, 1, OBJ, PART);
    spr_tag_buffered(OBJ, PART, BUFFER + 8);
    spr_tag_commit();
    CHECK(!has(0));
    g_sprtag_on = 1;
    CHECK(!has(0));
    spr_tag_commit();
    CHECK(!has(0));

    /* Tags from before a gap do not come back: not the current ones, */
    spr_tag_direct(1, 1, OBJ, PART);
    CHECK(has(0));
    g_sprtag_on = 0;
    CHECK(!has(0));
    spr_tag_direct(1, 1, OBJ, PART);
    g_sprtag_on = 1;
    CHECK(!has(0));
    /* and not those that wait for the copy. */
    spr_tag_buffered(OBJ, PART, BUFFER + 8);
    g_sprtag_on = 0;
    spr_tag_commit();
    g_sprtag_on = 1;
    spr_tag_commit();
    CHECK(!has(0));
    /* Off and on again with nothing emitted in between (a menu over the halted game): they still hold. */
    spr_tag_direct(1, 1, OBJ, PART);
    g_sprtag_on = 0;
    g_sprtag_on = 1;
    CHECK(has(0));
}

/* The tags kept beside a state come back with it, those that wait for the copy too. */
static void test_keep(void)
{
    static uint8_t kept[16384], none[16384];
    CHECK(sprtag_size() > 0 && sprtag_size() <= sizeof kept);
    setup();
    entry(ram, BUFFER, 1);
    entry(g_vram, TABLE, 0);
    entry(g_vram, TABLE, 1);
    spr_tag_direct(1, 1, OBJ, PART);
    spr_tag_buffered(OBJ, PART, BUFFER + 2 * 8);
    CHECK(has(0) && !has(1));
    sprtag_save(kept);
    CHECK(has(0) && !has(1));                      /* keeping changes nothing */
    sprtag_reset();
    sprtag_save(none);
    CHECK(!has(0));
    sprtag_load(kept);
    CHECK(has(0) && !has(1));
    spr_tag_commit();
    CHECK(!has(0) && has(1));
    sprtag_load(none);                             /* replaces, does not add */
    CHECK(!has(0) && !has(1));
    spr_tag_commit();
    CHECK(!has(0) && !has(1));

    /* a state from while tagging was off has none, not those from before */
    sprtag_load(kept);
    g_sprtag_on = 0;
    sprtag_save(none);
    g_sprtag_on = 1;
    sprtag_load(none);
    CHECK(!has(0));
    /* and loading ends the gap: the tags are not thrown away as if from before it */
    g_sprtag_on = 0;
    CHECK(!has(0));
    g_sprtag_on = 1;
    sprtag_load(kept);
    CHECK(has(0));
}

/* Only what the list of the table reaches is drawn. */
static void test_drawn(void)
{
    spr_tag t[80];
    uint8_t set[80];
    setup();
    static const int link[5] = { 3, 0, 1, 2, 0 };   /* 0, 3, 2, 1; not 4 */
    for (int i = 0; i < 5; i++) {
        entry(g_vram, TABLE, i);
        g_vram[TABLE + i * 8 + 3] = (uint8_t)link[i];
        spr_tag_direct(1, (uint32_t)i + 1, OBJ, PART);
        CHECK(has(i));
    }
    sprtag_drawn(t, set);
    for (int i = 0; i < 80; i++) CHECK(set[i] == (i < 4));
    CHECK(t[1].obj == OBJ && t[1].part == PART && t[1].gy == t[3].gy);
    g_vram[TABLE + 3 * 8 + 3] = 100;                /* a link out of the table ends the list */
    sprtag_drawn(t, set);
    for (int i = 0; i < 80; i++) CHECK(set[i] == (i == 0 || i == 3));
    g_vram[TABLE + 3] = 70;                         /* an entry without a tag does not end it */
    g_vram[TABLE + 70 * 8 + 3] = 1;
    sprtag_drawn(t, set);
    for (int i = 0; i < 80; i++) CHECK(set[i] == (i == 0 || i == 1));
    g_vreg[12] = 0;                                 /* the narrow mode's table has 64 entries */
    sprtag_drawn(t, set);
    for (int i = 0; i < 80; i++) CHECK(set[i] == (i == 0));
    g_vreg[12] = 0x81;
    g_vram[TABLE + 1 * 8 + 3] = 1;                  /* a list that never ends */
    sprtag_drawn(t, set);
    CHECK(set[0] && set[1] && !set[2]);
    g_sprtag_on = 0;
    sprtag_drawn(t, set);
    for (int i = 0; i < 80; i++) CHECK(!set[i]);
}

static void test_io_address(void)
{
    spr_tag t;
    setup();
    entry(g_vram, TABLE, 0);
    spr_tag_direct(1, 1, 0xC00000, 0xA10000);      /* gen_read16 above refuses the read */
    CHECK(sprtag_get(0, &t) && t.gx == 0 && t.gy == 0 && t.h == 0);
}

int main(void)
{
    test_contents();
    test_changed_entry();
    test_later_frame();
    test_bounds();
    test_pending();
    test_reset();
    test_off();
    test_keep();
    test_drawn();
    test_io_address();
    puts("sprtag: ok");
    return 0;
}
