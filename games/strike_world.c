/*
 * Ultrawide background painter for the Strike engine. See strike_engine.h
 * and docs/07-widescreen.md.
 *
 * The game keeps only a 512x512 px window of the map in each VDP plane.
 * For views wider than that, this rebuilds the plane contents in world
 * coordinates straight from the game's own map data, using the same
 * lookups as its strip-drawing routines. Inside the part of the window the
 * game has finished drawing, the real VRAM cells are used, so anything the
 * game changed there is kept exactly.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "strike_engine.h"
#include "hw/genesis.h"

#define NONE 0xFFFFu

static inline uint32_t mr8(uint32_t a)
{
    a &= 0xFFFFFF;
    if (a >= 0xFF0000) return g_ram[a & 0xFFFF];
    return a < g_rom_size ? g_rom[a] : 0;
}
static inline uint32_t mr16(uint32_t a) { return mr8(a) << 8 | mr8(a + 1); }
static inline uint32_t mr32(uint32_t a) { return mr16(a) << 16 | mr16(a + 2); }
static inline uint32_t mptr(uint32_t a) { return mr32(a) & 0xFFFFFF; }
static inline int ms16(uint32_t a) { return (int16_t)mr16(a); }

/* Tile base for a tile-map descriptor, as the strip drawers compute it.
 * Returns -1 when its tile set is not loaded in VRAM (the game draws
 * nothing then). */
static int tm_base(const strike_cfg *c, uint32_t tm)
{
    uint32_t ts = mptr(mptr(c->tileset_ptr) + mr16(tm + 4));
    int b;
    if (mr8(ts) & 2) {
        b = (int)mr16(mptr(ts + 6));
        if (b == 0) return -1;
    } else b = 0x34;
    return (b + (int)mr16(tm + 0x1E)) & 0xFFFF;
}

/* Entry (dx, dy) of a tile map with row stride `stride`. */
static uint16_t tm_cell(const strike_cfg *c, uint32_t tm, int base, int add, int stride, int dx, int dy)
{
    uint32_t mp = mptr(tm + 0x16);
    if (mr16(tm + 0x10) == 0x1A) {           /* byte map: tile + flip bits */
        uint32_t v = mr8(mp + 2 + (uint32_t)(dy * stride + dx));
        if (!v) return c->empty;
        uint32_t e = v & 0x3F;
        if (v & 0x80) e |= 0x1000;
        if (v & 0x40) e |= 0x0800;
        return (uint16_t)(e + base + mr16(mp) + add);
    }
    return (uint16_t)(mr16(mp + (uint32_t)(dy * stride + dx) * 2) + base + add);
}

static uint16_t ground_cell(const strike_cfg *c, uint32_t lvl, int tx, int ty)
{
    if (tx < 0 || ty < 0) return NONE;
    if (c->ground_kind == 0) {               /* Desert: 64x64-tile sectors */
        int w = (int)mr16(lvl + 2), n = (int)mr16(lvl);
        int sec = (ty >> 6) * w + (tx >> 6);
        if ((tx >> 6) >= w || sec >= n) return NONE;
        uint32_t blk = mptr(lvl + 0x62 + (uint32_t)sec * 4), tm = mptr(blk);
        int y0 = ms16(blk + 4), x0 = ms16(blk + 6), y1 = ms16(blk + 8), x1 = ms16(blk + 10);
        if (ty < y0 || ty >= y1 || tx < x0 || tx >= x1) return NONE;
        int base = tm_base(c, tm);
        if (base < 0) return NONE;
        return tm_cell(c, tm, base, 0, (int)mr16(tm), tx - x0, ty - y0);
    }
    /* Jungle / Urban: grid of 32x16-tile blocks */
    int w = (int)mr16(lvl + 6);
    if ((tx >> 5) >= w) return NONE;
    uint32_t tm = mptr(mptr(lvl + c->ground_tab) + (uint32_t)(((ty >> 4) * w + (tx >> 5)) * 4));
    if (!tm) return NONE;
    int base = tm_base(c, tm);
    if (base < 0) return c->empty;
    return tm_cell(c, tm, base, 0, 32, tx & 31, ty & 15);
}

/* World-pixel origin of the screen for a plane: the scroll registers,
 * unwrapped to the copy nearest the layer camera. */
static void plane_origin(const strike_cfg *c, uint32_t rec, int plane, int *ox, int *oy)
{
    uint32_t hs = ((g_vreg[13] & 0x3F) << 10) + plane * 2;
    int h = -(int16_t)(g_vram[hs & 0xFFFF] << 8 | g_vram[(hs + 1) & 0xFFFF]);
    int v = (int16_t)g_vsram[plane];
    int cx = ms16(rec + 0x4A), cy = ms16(rec + 0x48);
    (void)c;
    *ox = cx + ((((h - cx) + 256) & 511) - 256);
    *oy = cy + ((((v - cy) + 256) & 511) - 256);
}

/* Cells the game has completely drawn: the intersection of the window it
 * last finished (+0) and the one it is moving to (+$10). */
static void valid_rect(uint32_t rec, int r[4])
{
    r[0] = ms16(rec + 0x00); r[1] = ms16(rec + 0x02); r[2] = ms16(rec + 0x04); r[3] = ms16(rec + 0x06);
    int n0 = ms16(rec + 0x10), n1 = ms16(rec + 0x12), n2 = ms16(rec + 0x14), n3 = ms16(rec + 0x16);
    if (n0 > r[0]) r[0] = n0;
    if (n1 > r[1]) r[1] = n1;
    if (n2 < r[2]) r[2] = n2;
    if (n3 < r[3]) r[3] = n3;
}

#define WMAX_W (VDP_MAX_W / 8 + 2)
#define WMAX_H (VDP_H / 8 + 2)
static uint16_t cells[2][WMAX_W * WMAX_H];

static void setup(vdp_world_plane *o, uint16_t *buf, const strike_cfg *c, uint32_t rec, int plane, int extl, int extr, int W)
{
    plane_origin(c, rec, plane, &o->ox, &o->oy);
    o->cx0 = (o->ox - extl) >> 3;
    o->cy0 = o->oy >> 3;
    o->w = ((o->ox + W + extr - 1) >> 3) - o->cx0 + 1;
    o->h = ((o->oy + VDP_H - 1) >> 3) - o->cy0 + 1;
    if (o->w > WMAX_W) o->w = WMAX_W;
    if (o->h > WMAX_H) o->h = WMAX_H;
    o->cells = buf;
}

/* Copy the drawn part of the VRAM window over the painted cells. */
static void overlay_vram(vdp_world_plane *o, uint16_t *buf, uint32_t rec, int plane)
{
    int r[4];
    valid_rect(rec, r);
    uint32_t base = plane ? (g_vreg[4] & 0x07) << 13 : (g_vreg[2] & 0x38) << 10;
    for (int j = 0; j < o->h; j++) {
        int ty = o->cy0 + j;
        if (ty < r[0] || ty >= r[2]) continue;
        for (int i = 0; i < o->w; i++) {
            int tx = o->cx0 + i;
            if (tx < r[1] || tx >= r[3]) continue;
            uint32_t a = (base + (uint32_t)(((ty & 63) << 7) | ((tx & 63) << 1))) & 0xFFFF;
            buf[j * o->w + i] = (uint16_t)(g_vram[a] << 8 | g_vram[a + 1]);
        }
    }
}

/* 1 if many painted ground cells disagree with the drawn VRAM window. */
static int vram_mismatch(const vdp_world_plane *o, const uint16_t *buf, uint32_t rec, int plane)
{
    int r[4], n = 0, bad = 0;
    valid_rect(rec, r);
    uint32_t base = plane ? (g_vreg[4] & 0x07) << 13 : (g_vreg[2] & 0x38) << 10;
    for (int j = 0; j < o->h; j++) {
        int ty = o->cy0 + j;
        if (ty < r[0] || ty >= r[2]) continue;
        for (int i = 0; i < o->w; i++) {
            int tx = o->cx0 + i;
            uint16_t e = buf[j * o->w + i];
            if (tx < r[1] || tx >= r[3] || e == NONE) continue;
            uint32_t a = (base + (uint32_t)(((ty & 63) << 7) | ((tx & 63) << 1))) & 0xFFFF;
            n++;
            if ((uint16_t)(g_vram[a] << 8 | g_vram[a + 1]) != e) bad++;
        }
    }
    return n >= 64 && bad * 8 > n;
}

static int overlay_painted;                      /* the last strike_ws_world() call succeeded */
static const char *dump_dir(void);
static void heights_dump(const strike_cfg *c, const vdp_world_plane *o, const char *dir);

int strike_ws_world(const strike_cfg *c, vdp_world_plane out[2], int extl, int extr)
{
    overlay_painted = 0;
    int W = vdp_display_width();
    uint32_t lvl = mptr(c->level_ptr);
    if (!lvl) return 0;

    /* ground */
    {
        int p = c->ground_plane;
        vdp_world_plane *o = &out[p];
        uint16_t *buf = cells[p];
        setup(o, buf, c, c->ground_rec, p, extl, extr, W);
        for (int j = 0; j < o->h; j++)
            for (int i = 0; i < o->w; i++)
                buf[j * o->w + i] = ground_cell(c, lvl, o->cx0 + i, o->cy0 + j);
        /* Sanity check: in the playfield the ground the game drew matches the
         * map exactly. A cutscene or screen drawn into the plane while the
         * scroll still matches the camera does not, so this is not the
         * playfield: no widescreen. */
        if (vram_mismatch(o, buf, c->ground_rec, p)) return 0;
        overlay_vram(o, buf, c->ground_rec, p);
    }

    /* overlay: tile graphics of map objects (buildings etc.) */
    {
        int p = c->ground_plane ^ 1;
        vdp_world_plane *o = &out[p];
        uint16_t *buf = cells[p];
        setup(o, buf, c, c->overlay_rec, p, extl, extr, W);
        for (int k = 0; k < o->w * o->h; k++) buf[k] = NONE;
        uint32_t a = mptr(c->obj_head);
        for (int guard = 0; a && guard < 512; guard++, a = mptr(a)) {
            if ((mr8(a + 0x19) & c->obj_mask) != c->obj_mask) continue;
            uint32_t blk = mptr(a + 8), tm = mptr(blk);
            if (!tm) continue;
            int y0 = ms16(blk + 4), x0 = ms16(blk + 6), y1 = ms16(blk + 8), x1 = ms16(blk + 10);
            int bx0 = x0 > o->cx0 ? x0 : o->cx0, bx1 = x1 < o->cx0 + o->w ? x1 : o->cx0 + o->w;
            int by0 = y0 > o->cy0 ? y0 : o->cy0, by1 = y1 < o->cy0 + o->h ? y1 : o->cy0 + o->h;
            if (bx0 >= bx1 || by0 >= by1) continue;
            int base = tm_base(c, tm);
            if (base < 0) continue;
            int add = c->obj_add ? (int)mr16(mptr(mptr(a + 0x0C) + 0x1A) + 0x12) : 0;
            int stride = (int)mr16(tm);
            for (int ty = by0; ty < by1; ty++)
                for (int tx = bx0; tx < bx1; tx++)
                    buf[(ty - o->cy0) * o->w + (tx - o->cx0)] = tm_cell(c, tm, base, add, stride, tx - x0, ty - y0);
        }
        overlay_vram(o, buf, c->overlay_rec, p);
    }
    overlay_painted = 1;
    const char *dir = dump_dir();
    if (dir) heights_dump(c, &out[c->ground_plane ^ 1], dir);
    return 1;
}

/* ---------------- heights of the overlay's cells (stereo 3D) ----------------
 *
 * Every map object that stands up has a byte map the size of its tile map,
 * which the game uses to hide sprites behind it: $80 = nothing stands in this
 * cell, else the world y of the ground line behind it (the back edge of the
 * footprint), relative to the object's position. With the cells that have
 * pixels, that gives the shape: walls rise from the contact line at the front,
 * up to a level roof whose height is that of the back edge.
 */
#define NO_BASE (-32768)

/* A map object as strike_ws_world() draws it, plus its depth byte map. */
typedef struct {
    uint32_t a, tm, dm;                          /* object, tile map, depth map (0 = none: flat, or destroyed) */
    int x0, y0, w, h;                            /* world cells */
    int base, add, stride;                       /* for tm_cell */
    int base_y;                                  /* world y the depth bytes are relative to */
} map_obj;

/* The object at `a`, if strike_ws_world() draws any of it inside `o`. */
static int obj_load(const strike_cfg *c, const vdp_world_plane *o, uint32_t a, map_obj *m)
{
    if ((mr8(a + 0x19) & c->obj_mask) != c->obj_mask) return 0;
    uint32_t blk = mptr(a + 8);
    m->a = a;
    m->tm = mptr(blk);
    if (!m->tm) return 0;
    m->y0 = ms16(blk + 4); m->x0 = ms16(blk + 6);
    m->h = ms16(blk + 8) - m->y0; m->w = ms16(blk + 10) - m->x0;
    if (m->w <= 0 || m->h <= 0) return 0;
    if (m->x0 >= o->cx0 + o->w || m->x0 + m->w <= o->cx0 || m->y0 >= o->cy0 + o->h || m->y0 + m->h <= o->cy0) return 0;
    m->base = tm_base(c, m->tm);
    if (m->base < 0) return 0;
    m->add = c->obj_add ? (int)mr16(mptr(mptr(a + 0x0C) + 0x1A) + 0x12) : 0;
    m->stride = (int)mr16(m->tm);

    /* the depth map, chosen as the game's plane drawers do */
    int f = (int)mr8(a + 0x19);
    m->dm = 0;
    if (!c->obj_add) {                           /* Desert $00B89C */
        uint32_t p = mptr(a + 0x0C);
        if (!((f & 0x02) && ms16(a + 0x1C) <= 0) && p) m->dm = mptr(p + 0x0C);
        m->base_y = ms16(mptr(a + 0x10) + 0x10);
    } else {                                     /* Jungle $04010A, Urban the same */
        if (!((f & 0x20) && ms16(a + 0x16) <= 0) && (f & 0x01)) m->dm = mptr(mptr(mptr(mptr(a + 0x0C) + 0x1A)) + 0x0C);
        m->base_y = ms16(mptr(a + 0x0C) + 0x10);
    }
    return 1;
}

/* World y of the ground line behind cell (i, j) as the game has it; NO_BASE = nothing stands there. */
static int obj_base_line(const map_obj *m, int i, int j)
{
    int v = m->dm ? (int)mr8(m->dm + (uint32_t)(j * m->stride + i)) : 0x80;
    return v == 0x80 ? NO_BASE : m->base_y + (int8_t)v;
}

/* 0 = the pattern is empty, 1 = it has pixels, 2 = it is solid: no pixel is transparent. */
static inline int tile_opaque(int tile)
{
    uint64_t v[4], solid = 0x1111111111111111u;
    memcpy(v, &g_vram[tile * 32], sizeof v);
    if (!(v[0] | v[1] | v[2] | v[3])) return 0;
    for (int i = 0; i < 4; i++) solid &= v[i] | v[i] >> 1 | v[i] >> 2 | v[i] >> 3;
    return solid == 0x1111111111111111u ? 2 : 1;
}

/* Patterns of an object's cells, and which of them have pixels (as tile_opaque says it). */
static void obj_tiles(const strike_cfg *c, const map_obj *m, uint16_t *tile, uint8_t *opaque)
{
    for (int k = 0; k < m->w * m->h; k++) {
        tile[k] = tm_cell(c, m->tm, m->base, m->add, m->stride, k % m->w, k / m->w) & 0x7FF;
        opaque[k] = (uint8_t)tile_opaque(tile[k]);
    }
}

/* Undo a depth byte that wrapped. The offset of a tall building's back edge
 * can be below -128, and a few of Urban Strike's maps hold it as a positive
 * byte, 256 too large. No real column is that high (the tallest is 228). */
static int unwrap(int b, int top)
{
    return b != NO_BASE && b - top >= 256 ? b - 256 : b;
}

/* What stands in one column of an object: its top edge, the contact line at
 * the front, and the ground line of the topmost cell, which is the back edge. */
typedef struct { int top, front, back; } column;

static int obj_column(const map_obj *m, const uint8_t *opaque, int i, column *c)
{
    c->top = c->front = 0;
    c->back = NO_BASE;
    for (int j = 0; j < m->h; j++) {
        int b = obj_base_line(m, i, j), y = (m->y0 + j) * 8;
        if (b == NO_BASE || !opaque[j * m->w + i]) continue;
        if (c->back == NO_BASE) { c->top = y; c->back = unwrap(b, y); }
        c->front = y + 8;
    }
    return c->back != NO_BASE;
}

/* Some depth maps end before the building does: Urban Strike's black tower has
 * one for 18 of its 27 columns. The rest is then taken as more of the same
 * wall, as the nearest column with a ground line has it on the same row. But
 * most columns without one are no walls: shadows, which are dithered and so
 * have no solid cell, and paving, fences, and other low things around a
 * building. In all the maps of the three games that were looked at, those
 * reach 30 pixels up at most where they have solid cells, and walls 38. */
#define WALL_MIN 32
static int wall_goes_on(const map_obj *m, const uint8_t *opaque, int i, const column *c)
{
    int drawn = 0, solid = 0, top = 0;
    for (int j = 0; j < m->h; j++) {
        int v = opaque[j * m->w + i];
        if (v && !drawn) top = (m->y0 + j) * 8;
        drawn += v != 0;
        solid += v == 2;
    }
    return drawn && solid * 2 >= drawn && c->front - top >= WALL_MIN && c->back - c->top >= WALL_MIN;
}

#define HC_CELLS 32768                               /* the most cells of an object (see obj_too_big), so also columns */

/* Heights of all the object's cells, on screen or not: worked out from the
 * visible part alone they would change as a building scrolls out of view.
 * The object can be garbage as wide as HC_CELLS, so nothing here may look
 * through all columns for each column. */
static void obj_heights(const map_obj *m, const uint8_t *opaque, int16_t *z, uint8_t *slope)
{
    static column col[HC_CELLS];
    static int lender[HC_CELLS];                     /* the nearest column with a ground line; at the same distance the left one */
    int last = -1;
    for (int i = 0; i < m->w; i++) {
        if (obj_column(m, opaque, i, &col[i])) last = i;
        lender[i] = last;
    }
    if (last < 0) {                                  /* no depth data: flat */
        memset(z, 0, (size_t)(m->w * m->h) * sizeof *z);
        memset(slope, 0, (size_t)(m->w * m->h));
        return;
    }
    for (int i = last; i >= 0; i--) {                /* right of the last one, it is the nearest */
        if (lender[i] == i) last = i;
        else if (lender[i] < 0 || last - i < i - lender[i]) lender[i] = last;
    }
    for (int i = 0; i < m->w; i++) {
        int from = lender[i];                        /* the column whose ground lines count */
        int top = col[from].top, front = col[from].front, back = col[from].back;
        if (from != i && !wall_goes_on(m, opaque, i, &col[from])) back = NO_BASE;
        int roof = back - top;
        for (int j = 0; j < m->h; j++) {
            int y = (m->y0 + j) * 8, k = j * m->w + i, hh = 0, wall = 0;
            if (!opaque[k] || back == NO_BASE || y >= front) hh = 0;   /* empty, or flat: a road, a painted shadow, an apron */
            else if (y < top) {                              /* an aerial above the mapped part: upright on the back edge */
                hh = back - y;
                wall = hh >= 8;
                if (!wall) hh -= 4;                          /* would end below the ground: level, at its middle */
            } else {
                int b = unwrap(obj_base_line(m, from, j), top), contact = b == NO_BASE ? back : b;
                if (contact < front) contact = front;
                hh = contact - y;                            /* the wall, at the cell's top row */
                wall = hh <= roof;
                if (!wall) hh = roof;
            }
            z[k] = (int16_t)(hh < 0 ? 0 : hh > 32767 ? 32767 : hh);
            slope[k] = (uint8_t)wall;
        }
    }
}

/* The heights of the objects seen lately. An object is found by its address
 * and its two maps (destroying a building changes the maps); the rest of
 * map_obj is compared too, because after a state load another object can sit
 * at the same address with the same maps. The patterns are looked at again on
 * every use, because the game may still be loading them. When either table is
 * full everything is dropped and the visible objects are worked out again. */
#define HC_OBJS 128
static struct { map_obj m; int at; } hc_obj[HC_OBJS];       /* at: first cell in the arrays below */
static int hc_n, hc_used;
static uint32_t hc_level;
static const strike_cfg *hc_cfg;
static int16_t hc_z[HC_CELLS];
static uint8_t hc_slope[HC_CELLS], hc_opaque[HC_CELLS];
static uint16_t hc_tile[HC_CELLS];

static int obj_same(const map_obj *p, const map_obj *q)
{
    return p->a == q->a && p->tm == q->tm && p->dm == q->dm && p->x0 == q->x0 && p->y0 == q->y0 && p->w == q->w && p->h == q->h
        && p->base == q->base && p->add == q->add && p->stride == q->stride && p->base_y == q->base_y;
}

/* More cells than the tables hold: not a building, but a block pointer to
 * something else. w * h itself could overflow. */
static int obj_too_big(const map_obj *m)
{
    return m->w > HC_CELLS / m->h;
}

/* First cell of the object's heights in hc_z and hc_slope; -1 = too big to keep. */
static int cached_heights(const strike_cfg *c, const map_obj *m)
{
    if (obj_too_big(m)) return -1;
    int n = m->w * m->h, e;
    for (e = 0; e < hc_n; e++)
        if (obj_same(&hc_obj[e].m, m)) break;
    if (e < hc_n) {
        int at = hc_obj[e].at, k = 0;
        while (k < n && tile_opaque(hc_tile[at + k]) == hc_opaque[at + k]) k++;
        if (k == n) return at;
    } else {
        if (hc_n == HC_OBJS || hc_used + n > HC_CELLS) hc_n = hc_used = 0;
        e = hc_n++;
        hc_obj[e].m = *m;
        hc_obj[e].at = hc_used;
        hc_used += n;
    }
    int at = hc_obj[e].at;
    obj_tiles(c, m, hc_tile + at, hc_opaque + at);
    obj_heights(m, hc_opaque + at, hc_z + at, hc_slope + at);
    return at;
}

/* The game takes its object list apart and builds it again as the view moves
 * over the map. Now and then vblank comes in the middle of that: for a frame,
 * buildings are still in the plane but not in the list, and would lie down and
 * get up again. So when the walk finds fewer objects than in the frame before,
 * a cell that is still drawn with the same entry keeps the height it had, for
 * HOLD_FRAMES frames at most. Every cell counts for itself, and what it keeps
 * is always a height that was once found, so nothing can outlast that. The
 * frame before is the one with the next lower number; the host says when that
 * is not enough (a state was loaded). All of this is the host's memory: the
 * game sees nothing of it. */
#define HOLD_FRAMES 2
typedef struct {
    int set, cx0, cy0, w, h;
    uint64_t frame;
    int objects;                                 /* in the list; while heights are kept, in the last one that was whole */
    int cut;                                     /* fewer objects than that */
    uint16_t cells[WMAX_W * WMAX_H];
    int16_t z[WMAX_W * WMAX_H];
    uint8_t slope[WMAX_W * WMAX_H], held[WMAX_W * WMAX_H];     /* held: for how many frames the height has been kept */
} seen_frame;
static seen_frame seen[2];
static int seen_now;                             /* the last frame asked for; the other is the one before */

static void keep_heights(const vdp_world_plane *o, int objects, int16_t *z, uint8_t *slope)
{
    if (o->w * o->h > WMAX_W * WMAX_H) return;
    /* asked again for the same frame: compare with the same one before it */
    if (!seen[seen_now].set || seen[seen_now].frame != g_frame) seen_now ^= 1;
    seen_frame *now = &seen[seen_now];
    const seen_frame *was = &seen[seen_now ^ 1];
    int n = o->w * o->h, kept = 0;
    now->set = 1;
    now->frame = g_frame;
    now->cx0 = o->cx0; now->cy0 = o->cy0; now->w = o->w; now->h = o->h;
    now->cut = was->set && was->frame + 1 == g_frame && objects < was->objects;
    memset(now->held, 0, sizeof now->held);
    for (int k = 0; k < n && now->cut; k++) {
        int i = o->cx0 + k % o->w - was->cx0, j = o->cy0 + k / o->w - was->cy0, q = j * was->w + i;
        if (i < 0 || j < 0 || i >= was->w || j >= was->h) continue;
        if (!was->z[q] || was->held[q] >= HOLD_FRAMES || was->cells[q] != o->cells[k]) continue;
        if (z[k] == was->z[q] && slope[k] == was->slope[q]) continue;
        z[k] = was->z[q];
        slope[k] = was->slope[q];
        now->held[k] = (uint8_t)(was->held[q] + 1);
        kept = 1;
    }
    now->objects = kept ? was->objects : objects;
    memcpy(now->cells, o->cells, (size_t)n * sizeof *now->cells);
    memcpy(now->z, z, (size_t)n * sizeof *z);
    memcpy(now->slope, slope, (size_t)n);
}

/* A renderer gets the height of a pixel from its row inside the cell (0..7,
 * 0 = the top row on screen) as
 *     height = slope ? z - row : z
 * That is never negative: a sloped cell ends at or above its ground line, so
 * its z is at least 8. One wall falls by one for each row across cells too:
 * the next wall cell below starts at z - 8, and so does the building's top
 * cell below an aerial. The height steps only where a roof meets its wall
 * inside a cell (by at most 7: the whole cell is level), and where the game
 * has two walls at different distances in one column. */
int strike_ws_heights(const strike_cfg *c, const vdp_world_plane *o, int16_t *z, uint8_t *slope)
{
    if (!o) { seen[0].set = seen[1].set = 0; return 0; }
    uint32_t lvl = mptr(c->level_ptr);
    if (!overlay_painted || !lvl || !o->cells) return 0;
    if (lvl != hc_level || c != hc_cfg) { hc_n = hc_used = seen[0].set = seen[1].set = 0; hc_level = lvl; hc_cfg = c; }
    memset(z, 0, (size_t)(o->w * o->h) * sizeof *z);
    memset(slope, 0, (size_t)(o->w * o->h));
    /* the same walk as in strike_ws_world: a later object covers an earlier one */
    uint32_t a = mptr(c->obj_head);
    int guard = 0;
    for (; a && guard < 512; guard++, a = mptr(a)) {
        map_obj m;
        if (!obj_load(c, o, a, &m)) continue;
        int at = cached_heights(c, &m);
        int i0 = m.x0 > o->cx0 ? m.x0 : o->cx0, i1 = m.x0 + m.w < o->cx0 + o->w ? m.x0 + m.w : o->cx0 + o->w;
        int j0 = m.y0 > o->cy0 ? m.y0 : o->cy0, j1 = m.y0 + m.h < o->cy0 + o->h ? m.y0 + m.h : o->cy0 + o->h;
        for (int ty = j0; ty < j1; ty++) {
            int to = (ty - o->cy0) * o->w + (i0 - o->cx0), from = at + (ty - m.y0) * m.w + (i0 - m.x0);
            size_t n = (size_t)(i1 - i0);
            if (at < 0) {
                memset(z + to, 0, n * sizeof *z);
                memset(slope + to, 0, n);
            } else {
                memcpy(z + to, hc_z + from, n * sizeof *z);
                memcpy(slope + to, hc_slope + from, n);
            }
        }
    }
    keep_heights(o, guard, z, slope);            /* all of the list: what of it is in view changes with the scroll */
    return 1;
}

/* Test: DS_ST_HEIGHTS=<existing dir> writes what strike_ws_heights() gives for
 * every playfield frame (DS_ST_HEIGHTS_EVERY=<n>: every nth) to heights_<frame>.bin,
 * with what tools/stereo_heights_check.py needs to check it. This runs at vblank,
 * before the frame counter moves on, and --shot-every saves the picture after
 * that: the dump has the picture's number, one more than g_frame here. */
static int dump_every = 1;
static const char *dump_dir(void)
{
    static int known;
    static const char *dir;
    if (!known) {
        const char *e = getenv("DS_ST_HEIGHTS_EVERY");
        known = 1;
        dir = getenv("DS_ST_HEIGHTS");
        if (e && atoi(e) > 0) dump_every = atoi(e);
    }
    return dir;
}

static void put(FILE *f, int v, int bytes)       /* little-endian */
{
    for (int i = 0; i < bytes; i++) fputc((int)((unsigned)v >> (8 * i)) & 0xFF, f);
}

static void heights_dump(const strike_cfg *c, const vdp_world_plane *o, const char *dir)
{
    static int16_t z[WMAX_W * WMAX_H], fz[WMAX_W * WMAX_H], base[WMAX_W * WMAX_H], owner[WMAX_W * WMAX_H];
    static uint16_t tile[WMAX_W * WMAX_H];
    static uint8_t slope[WMAX_W * WMAX_H], fslope[WMAX_W * WMAX_H], opaque[WMAX_W * WMAX_H];
    static map_obj obj[512];
    static int16_t oz[HC_CELLS];
    static uint8_t oslope[HC_CELLS], oopaque[HC_CELLS];
    static uint16_t otile[HC_CELLS];
    static uint32_t pixels[512];                 /* checksum of oopaque, to tell a change of the patterns */
    int n = o->w * o->h, nobj = 0, stale = 0, r[4];
    unsigned long long frame = g_frame + 1;
    /* asked for in every frame, as in play with stereo on: what is kept depends on the frame before */
    if (!strike_ws_heights(c, o, z, slope) || frame % (unsigned)dump_every) return;

    /* the same again without the cache, and the data it was made from */
    for (int k = 0; k < n; k++) { fz[k] = 0; tile[k] = 0; fslope[k] = opaque[k] = 0; base[k] = NO_BASE; owner[k] = -1; }
    uint32_t a = mptr(c->obj_head);
    for (int guard = 0; a && guard < 512; guard++, a = mptr(a)) {
        map_obj *m = &obj[nobj];
        if (!obj_load(c, o, a, m) || obj_too_big(m)) continue;
        obj_tiles(c, m, otile, oopaque);
        obj_heights(m, oopaque, oz, oslope);
        pixels[nobj] = 2166136261u;
        for (int k = 0; k < m->w * m->h; k++) {
            pixels[nobj] = (pixels[nobj] ^ oopaque[k]) * 16777619u;
            int i = m->x0 + k % m->w - o->cx0, j = m->y0 + k / m->w - o->cy0, q = j * o->w + i;
            if (i < 0 || j < 0 || i >= o->w || j >= o->h) continue;
            fz[q] = oz[k]; tile[q] = otile[k]; fslope[q] = oslope[k]; opaque[q] = oopaque[k];
            base[q] = (int16_t)obj_base_line(m, k % m->w, k / m->w);
            owner[q] = (int16_t)nobj;
        }
        nobj++;
    }
    const seen_frame *now = &seen[seen_now];     /* z and slope include the heights that were kept; they are marked */
    for (int k = 0; k < n; k++) stale += !now->held[k] && (z[k] != fz[k] || slope[k] != fslope[k]);

    char path[600];
    snprintf(path, sizeof path, "%s/heights_%06llu.bin", dir, frame);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    valid_rect(c->overlay_rec, r);
    int head[15] = { (int)frame, c->ground_kind == 0, o->w, o->h, o->cx0, o->cy0, o->ox, o->oy, r[0], r[1], r[2], r[3], nobj, stale, now->cut };
    fwrite("SHT5", 1, 4, f);
    for (int i = 0; i < 15; i++) put(f, head[i], 4);
    for (int i = 0; i < nobj; i++) {
        const map_obj *m = &obj[i];
        int v[11] = { (int)m->a, (int)mptr(m->a + 8), (int)m->tm, (int)m->dm, m->x0, m->y0, m->x0 + m->w, m->y0 + m->h,
                      m->base_y, (int)mr16(m->a + 0x18), (int)pixels[i] };
        for (int k = 0; k < 11; k++) put(f, v[k], 4);
    }
    for (int k = 0; k < n; k++) put(f, o->cells[k], 2);
    for (int k = 0; k < n; k++) put(f, tile[k], 2);
    for (int k = 0; k < n; k++) put(f, z[k], 2);
    for (int k = 0; k < n; k++) put(f, base[k], 2);
    for (int k = 0; k < n; k++) put(f, owner[k], 2);
    fwrite(slope, 1, (size_t)n, f);
    fwrite(opaque, 1, (size_t)n, f);
    fwrite(now->held, 1, (size_t)n, f);
    uint32_t t = mptr(0xFF0004);                 /* the game's own 64x64 table of base lines */
    for (uint32_t k = 0; k < 64 * 64; k++) put(f, ms16(t + k * 2), 2);
    for (int k = 0; k < n * 8; k++) {            /* the drawn cells' pixels, a byte for each row, bit 7 on the left */
        uint16_t e = o->cells[k / 8];
        int row = k % 8, bits = 0;
        for (int x = 0; x < 8 && e != NONE; x++) {
            int px = e & 0x0800 ? 7 - x : x, py = e & 0x1000 ? 7 - row : row;
            uint8_t b = g_vram[(e & 0x7FF) * 32 + py * 4 + px / 2];
            if (px & 1 ? b & 15 : b >> 4) bits |= 0x80 >> x;
        }
        put(f, bits, 1);
    }
    fclose(f);
}
