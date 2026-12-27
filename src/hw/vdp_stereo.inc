/*
 * Stereo composition. Included at the end of vdp_render.c, so that it can use
 * that file's layer buffers and sampling helpers while they stay private.
 *
 * For each eye, every line of the three layer buffers is moved by its
 * disparity at sub-pixel scale (plane A pixel by pixel, when its heights are
 * known, and every sprite by its own depth, when that is known), and the
 * layers are then combined in the game's own priority order: disparity never
 * decides which layer wins. The ordinary frame and the HD frame are neither
 * read nor changed.
 */
#include "stereo_warp.h"
#include "stereo_depth.h"

/* No HD pack is larger (hdpack.c), and stereo without a pack uses 4. Bounds
 * the per-line scratch, which lives on the stack of the composing thread. */
#define STEREO_MAX_SCALE 4

/* Stands in when no pack is active: no tile has art, so all colours are flat. */
static const vdp_hd stereo_no_pack;

typedef struct {
    const vdp_stereo *st;
    const vdp_hd *hd;
    int n, out_n;                           /* source pixels, output sub-pixels */
    const uint32_t *pal, *pal_s, *pal_h;    /* normal, shadow, highlight */
    int bgi, sh;
    int16_t spr[VDP_SPRITES];               /* disparity of each sprite, by its place in the drawing order */
} stereo_job;

/* The colour of three layer pixels without art, and their shadow/highlight
 * level. Mirrors the per-pixel loop of vdp_render, from "uint8_t a = c8(la[i])"
 * to "row[i] = level < 0 ...": a change there belongs here too. */
static uint32_t stereo_flat(const stereo_job *J, uint32_t vs, uint32_t va, uint32_t vb, int *lvl)
{
    uint8_t s = c8(vs), a = c8(va), b = c8(vb), px = 0;
    /* S hi, A hi, B hi, S lo, A lo, B lo (c8 is 0 for a transparent pixel) */
    if (s & 0x80) px = s;
    else if (a & 0x80) px = a;
    else if (b & 0x80) px = b;
    else if (s) px = s;
    else if (a) px = a;
    else if (b) px = b;
    int idx = px ? px & 0x3F : J->bgi, level = 0;
    if (J->sh) {
        int shadowed = !((a | b) & 0x80), op = s & 0x3F;
        if (op == 0x3E || op == 0x3F) {     /* an operator: show what lies beneath it */
            uint8_t u = a & 0x80 ? a : b & 0x80 ? b : a ? a : b;
            idx = u ? u & 0x3F : J->bgi;
            level = (shadowed ? -1 : 0) + (op == 0x3E ? 1 : -1);    /* only the sign counts */
        } else {
            /* high-priority sprites, and colour 14 of palette 0, are never shadowed */
            if (s && px == s && ((s & 0x80) || op == 0x0E)) shadowed = 0;
            level = shadowed ? -1 : 0;
        }
    }
    *lvl = level;
    return level < 0 ? J->pal_s[idx] : level > 0 ? J->pal_h[idx] : J->pal[idx];
}

/* While plane A is drawn: the height of each of its pixels on this line. */
static void stereo_heights(int16_t *out, int line, const vdp_world_plane *w, int x0, int n)
{
    memset(out, 0, (size_t)n * sizeof *out);
    if (!w || !w->z) return;
    int wy = line + w->oy, j = (wy >> 3) - w->cy0;
    if (j < 0 || j >= w->h) return;
    for (int i = 0; i < n; i++) {
        int k = ((x0 + i + w->ox) >> 3) - w->cx0;
        if (k < 0 || k >= w->w) continue;
        int c = j * w->w + k, z = w->z[c] - (w->slope && w->slope[c] ? wy & 7 : 0);
        if (z > 0) out[i] = (int16_t)z;
    }
}

/* 1 if a layer pixel shows anything: its own colour, or any texel of its art. */
static int stereo_shows(const vdp_hd *hd, uint32_t v, int S)
{
    const vdp_hd_tile *t = v & LR_TILED ? hd->tile[LR_TILE(v)] : NULL;
    if (!t) return LR_IDX(v) != 0;
    const uint32_t *px = t->rgba + (((v >> LR_PYS) & 7) * 8 * S + ((v >> LR_PXS) & 7)) * S;
    for (int y = 0; y < S; y++, px += 8 * S)
        for (int x = 0; x < S; x++)
            if (px[x] >> 24 >= 128) return 1;       /* as in hd_get */
    return 0;
}

/* The ground's disparity on any row, on the screen or not. */
static int stereo_ground(const vdp_stereo *st, int row)
{
    if (!st->row_disp) return st->line_disp[row < 0 ? 0 : row >= VDP_H ? VDP_H - 1 : row];
    row -= st->row0;
    return st->row_disp[row < 0 ? 0 : row >= st->rows ? st->rows - 1 : row];
}

static int stereo_plane_a(const vdp_stereo *st, int line, int i)
{
    if (!st->row_disp) return st->line_disp[line];
    return fheight[line][i] == H_SCREEN ? 0 : stereo_ground(st, line + fheight[line][i]);
}

/* The map of a plane A line whose pixels have different depths. */
static void stereo_map_heights(const stereo_job *J, int line, int eye, int32_t *map)
{
    const vdp_stereo *st = J->st;
    int16_t disp[VDP_MAX_W];
    uint8_t present[VDP_MAX_W];
    for (int i = 0; i < J->n; i++) {
        disp[i] = (int16_t)stereo_plane_a(st, line, i);
        /* a near pixel with nothing in it must not hide a far one */
        present[i] = (uint8_t)stereo_shows(J->hd, fa[line][i], st->scale);
    }
    stereo_map_line(disp, present, J->n, st->scale, eye, st->crop, J->out_n, map);
    stereo_close_seams(disp, present, J->n, st->scale, eye, st->crop, J->out_n, map);
    if (!J->sh || !cur_hd) return;
    /* With art, a pixel that shows nothing still has a say in the shadows (by
     * its priority, and by which of the two shadow colours is used): it keeps
     * that where nothing else of plane A is. */
    int32_t rest[VDP_MAX_W * STEREO_MAX_SCALE];
    for (int i = 0; i < J->n; i++) present[i] = !present[i] && fa[line][i];
    stereo_map_line(disp, present, J->n, st->scale, eye, st->crop, J->out_n, rest);
    for (int X = 0; X < J->out_n; X++)
        if (map[X] < 0) map[X] = rest[X];
}

/* A sprite pixel that changes the colour below it instead of having one. */
static int stereo_operator(const stereo_job *J, uint32_t v) { return J->sh && LR_PAL(v) == 3 && LR_IDX(v) >= 14; }

/* The map of a sprite line. Where two sprites land on the same place, the
 * game's drawing order decides, not the depth. */
static void stereo_map_sprites(const stereo_job *J, int line, int eye, int32_t *map)
{
    const int S = J->st->scale;
    uint8_t rank[VDP_MAX_W];
    for (int X = 0; X < J->out_n; X++) map[X] = -1;
    for (int i = 0; i < J->n; i++) {
        uint32_t v = fs[line][i];
        if (!v) continue;
        rank[i] = fsprite[line][i];
        /* only has a say in the shadows, as in stereo_map_heights: after all that show */
        if (!stereo_operator(J, v) && !stereo_shows(J->hd, v, S)) rank[i] += VDP_SPRITES;
        int X = (i - J->st->crop) * S + stereo_eye_shift(J->spr[fsprite[line][i]], eye);
        for (int sx = 0; sx < S; sx++, X++)
            if (X >= 0 && X < J->out_n && (map[X] < 0 || rank[i] < rank[map[X] / S])) map[X] = i * S + sx;
    }
}

/* The opaque sub-pixels of a layer pixel, one bit each. */
static unsigned stereo_texels(const stereo_job *J, uint32_t v)
{
    const int S = J->st->scale;
    if (!(v & LR_TILED && J->hd->tile[LR_TILE(v)])) return LR_IDX(v) ? 0xFFFF : 0;
    hd_layer L;
    uint32_t c;
    unsigned bits = 0;
    hd_prep(v, S, J->pal, &L);
    for (int k = 0; k < S * S; k++) bits |= (unsigned)hd_get(&L, k % S, k / S, &c) << k;
    return bits;
}

/* 1 if a sprite pixel shows over something of plane A. */
static int stereo_over_a(const stereo_job *J, uint32_t vs, uint32_t va, uint32_t vb)
{
    int op = stereo_operator(J, vs);        /* acts on what shows below it, whatever its own priority */
    unsigned over = stereo_texels(J, va);
    if (!op) over &= stereo_texels(J, vs);
    if (!over || (!op && vs & LR_PRI)) return over != 0;
    if (va & LR_PRI) return op;
    return (over & ~(vb & LR_PRI ? stereo_texels(J, vb) : 0)) != 0;
}

/* The depth of every sprite: the nearest of the table entries that its group
 * is drawn from, or of the plane A pixels that its main part shows over. The
 * game draws the helicopter over buildings taller than it flies, and it must
 * not look sunk into them. This looks at the whole frame, so it runs before
 * the lines are shared out. */
static void stereo_sprite_depths(stereo_job *J)
{
    const vdp_stereo *st = J->st;
    int near[256];
    for (int g = 0; g < 256; g++) near[g] = INT16_MAX;
    for (int line = 0; line < VDP_H; line++)
        for (int i = 0; i < J->n; i++) {
            uint32_t vs = fs[line][i], va = fa[line][i];
            if (!vs) continue;
            int e = drawn[fsprite[line][i]].entry, g = st->spr_group[e];
            if (!g) continue;
            if (st->spr_disp[e] < near[g]) near[g] = st->spr_disp[e];
            if (!va || (st->spr_main && !st->spr_main[e])) continue;
            int d = stereo_plane_a(st, line, i);
            if (d < near[g] && stereo_over_a(J, vs, va, fbuf_b[line][i])) near[g] = d;
        }
    for (int k = 0; k < VDP_SPRITES; k++) {
        int e = drawn[k].entry, g = st->spr_group[e], d = g ? st->spr_disp[e] : stereo_ground(st, drawn[k].bottom);
        J->spr[k] = (int16_t)(near[g] < d ? near[g] : d);
    }
}

/* Tests: mark the sub-pixels for which no column was rendered. A place where
 * the layers are empty, or a gap between two depths, is the backdrop. */
static void stereo_mark_bare_line(const stereo_job *J, int line, int eye, int32_t (*map)[VDP_MAX_W * STEREO_MAX_SCALE])
{
    int from = J->st->crop * J->st->scale - stereo_eye_shift(J->st->line_disp[line], eye);
    for (int X = 0; X < J->out_n; X++) {
        if (X + from >= 0 && X + from < J->n * J->st->scale) continue;
        if (map[0][X] >= 0 || map[1][X] >= 0 || map[2][X] >= 0) continue;
        for (int y = 0; y < J->st->scale; y++)
            J->st->fb[eye][((size_t)line * J->st->scale + y) * J->st->pitch + X] = J->st->bare;
    }
}

static void compose_stereo_line(const stereo_job *J, int line, int eye)
{
    const vdp_hd *hd = J->hd;
    const int S = J->st->scale;
    const uint32_t *src[3] = { fs[line], fa[line], fbuf_b[line] };
    int32_t map[3][VDP_MAX_W * STEREO_MAX_SCALE];
    int16_t disp[VDP_MAX_W];
    uint8_t present[VDP_MAX_W];
    for (int i = 0; i < J->n; i++) disp[i] = J->st->line_disp[line];
    for (int k = 0; k < 3; k++) {
        if (k == 0 && J->st->spr_disp && J->st->spr_group) { stereo_map_sprites(J, line, eye, map[k]); continue; }
        if (k == 1 && J->st->row_disp) { stereo_map_heights(J, line, eye, map[k]); continue; }
        for (int i = 0; i < J->n; i++) present[i] = src[k][i] != 0;
        stereo_map_line(disp, present, J->n, S, eye, J->st->crop, J->out_n, map[k]);
    }

    uint32_t *dst = J->st->fb[eye] + (size_t)line * S * J->st->pitch;
    int at[3] = { -2, -2, -2 };             /* source pixels L and flat were made for */
    hd_layer L[6];
    int from[6] = { 0 };                    /* which layer each candidate is */
    int nl = 0, any = 0, lvl = 0;
    uint32_t flat = 0;
    for (int X = 0; X < J->out_n; X++) {
        int sx[3], moved = 0;
        for (int k = 0; k < 3; k++) {
            int m = map[k][X], i = m < 0 ? -1 : m / S;
            sx[k] = m < 0 ? 0 : m % S;
            if (i != at[k]) { at[k] = i; moved = 1; }
        }
        if (moved) {
            uint32_t v[3];
            any = 0;
            for (int k = 0; k < 3; k++) {
                v[k] = at[k] < 0 ? 0 : src[k][at[k]];
                any |= v[k] & LR_TILED && hd->tile[LR_TILE(v[k])];
            }
            flat = stereo_flat(J, v[0], v[1], v[2], &lvl);
            nl = 0;
            if (any) {
                /* as in compose_hd_lines: drop the operator, then line up the
                 * candidates S hi, A hi, B hi, S lo, A lo, B lo */
                if (J->sh && LR_PAL(v[0]) == 3 && LR_IDX(v[0]) >= 14) v[0] = 0;
                for (int pass = 0; pass < 2; pass++)
                    for (int k = 0; k < 3; k++) {
                        if (!!(v[k] & LR_PRI) != (pass == 0)) continue;
                        from[nl] = k;
                        if (hd_prep(v[k], S, J->pal, &L[nl])) nl++;
                    }
            }
        }
        for (int y = 0; y < S; y++) {
            uint32_t c = flat;
            if (any) {
                c = J->pal[J->bgi];
                for (int k = 0; k < nl; k++)
                    if (hd_get(&L[k], sx[from[k]], y, &c)) break;
                if (lvl) {                  /* halved, as in compose_hd_lines */
                    c = 0xFF000000u | ((c >> 1) & 0x7F7F7F);
                    if (lvl > 0) c += 0x808080;
                }
            }
            dst[(size_t)y * J->st->pitch + X] = c;
        }
    }
    if (J->st->bare) stereo_mark_bare_line(J, line, eye, map);
}

static void compose_stereo_lines(void *ctx, int l0, int l1)
{
    const stereo_job *J = ctx;
    for (int eye = 0; eye < 2; eye++)
        for (int line = l0; line < l1; line++) {
            if (g_vreg[1] & 0x40) { compose_stereo_line(J, line, eye); continue; }
            /* display disabled: backdrop, never shadowed */
            for (int y = 0; y < J->st->scale; y++) {
                uint32_t *d = J->st->fb[eye] + ((size_t)line * J->st->scale + y) * J->st->pitch;
                for (int X = 0; X < J->out_n; X++) d[X] = J->pal[J->bgi];
            }
        }
}

/* Called at the end of vdp_render, with the layer buffers of this frame. */
static void compose_stereo(const vdp_render_opts *o, int n, const uint32_t *pal, const uint32_t *pal_s,
                           const uint32_t *pal_h, int bgi, int sh)
{
    const vdp_stereo *st = o ? o->stereo : NULL;
    if (!st || !st->fb[0] || !st->fb[1] || !st->line_disp) return;
    /* skip the frame rather than read or write out of bounds */
    if (st->scale < 1 || st->scale > STEREO_MAX_SCALE || (cur_hd && cur_hd->scale != st->scale)) return;
    if (st->row_disp && st->rows < 1) return;
    if (st->crop < 0 || st->crop >= n - st->crop) return;
    stereo_job job = { st, cur_hd ? cur_hd : &stereo_no_pack, n, (n - 2 * st->crop) * st->scale,
                       pal, pal_s, pal_h, bgi, sh, { 0 } };
    if (st->pitch < job.out_n) return;
    if (st->spr_disp && st->spr_group) stereo_sprite_depths(&job);
    if (o->parallel) o->parallel(compose_stereo_lines, &job, VDP_H);
    else compose_stereo_lines(&job, 0, VDP_H);
}
