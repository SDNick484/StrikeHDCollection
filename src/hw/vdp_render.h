/*
 * Software VDP renderer. Draws the current VDP state (g_vreg, g_vram,
 * g_cram, g_vsram) into a 32-bit XRGB framebuffer.
 *
 * The frame is rendered once per frame at the start of vblank. The game
 * uses no raster effects (its HBlank vector is a bare RTE), so a whole-
 * frame render is exact.
 *
 * ext_left / ext_right add extra columns either side of the 320 (H40) or
 * 256 (H32) pixel display. Planes wrap and sprites extend into them, which
 * is the basis for widescreen. Use 0, 0 for the original image.
 */
#ifndef VDP_RENDER_H
#define VDP_RENDER_H
#include <stdint.h>

#define VDP_MAX_W 1024
#define VDP_H     224
#define VDP_SPRITES 80         /* entries of the sprite table */

/* A plane supplied in world coordinates instead of from VRAM (ultrawide).
 * cells[w*h] are name-table entries for world cells (cx0.., cy0..);
 * 0xFFFF = transparent. (ox, oy) = world pixel at screen (0, 0). */
typedef struct {
    const uint16_t *cells;
    int cx0, cy0, w, h;
    int ox, oy;
    /* Stereo, plane A only: the height above the ground of each cell's top
     * pixel row, parallel to cells, and 1 in slope where it falls by one for
     * each row further down in the cell (never below 0). NULL = no heights,
     * no slopes. */
    const int16_t *z;
    const uint8_t *slope;
} vdp_world_plane;

/* HD replacement art for one 8x8 pattern: (8*scale)^2 ARGB texels.
 * ref = the 16 colours the art was drawn for (has_ref), so palette changes
 * (fades, flashes) can be followed. */
typedef struct {
    const uint32_t *rgba;
    int has_ref;
    uint32_t ref[16];
} vdp_hd_tile;

/* HD output: when fb is set, the frame is also composed at `scale` times
 * the size into fb (pitch in pixels), sampling tile[] art where present. */
typedef struct {
    int scale;
    uint32_t *fb;
    int pitch;
    const vdp_hd_tile *tile[2048];
} vdp_hd;

/* Stereo output: when set, two more pictures are composed after the ordinary frame, one per
 * eye, at `scale` times the size: (n - 2 * crop) * scale wide, VDP_H * scale high, where n is
 * the rendered width (ext_left + display width + ext_right). line_disp[VDP_H] is the disparity
 * of the pixels on each line (sub-pixels, positive = behind the screen). With row_disp, plane A
 * has a disparity for each pixel instead: a pixel on line y with height zz (vdp_world_plane.z, else
 * 0) gets that of row y + zz, clamped to row0 .. row0 + rows - 1, and the Window plane gets 0.
 * With spr_disp and spr_group, every sprite has one disparity, looked up by its entry in the
 * sprite table: spr_disp[entry]. Entries with the same spr_group are parts of one thing with one
 * disparity: the nearest of those that are drawn, or, where an entry with spr_main shows over a
 * nearer pixel of plane A, that pixel's. Group 0 means
 * no depth data: such an entry gets the ground's disparity on its bottom row. The ordinary frame is
 * unchanged. A request that breaks a limit below, or lacks fb or line_disp, is skipped without
 * notice: fb keeps its old contents. crop must cover the largest shift
 * (stereo_margin_px), or the backdrop shows at the picture's edges. */
typedef struct {
    int scale;                  /* 1..4; must equal hd->scale when HD composition is active */
    int crop;                   /* game pixels dropped from each side, 0 or more, less than n / 2 */
    const int16_t *line_disp;   /* VDP_H entries: the ground, and everything without a depth of its own */
    const int16_t *row_disp;    /* the ground's disparity on rows row0 .. row0 + rows - 1, or NULL */
    int row0, rows;             /* rows is at least 1 with row_disp */
    const int16_t *spr_disp;    /* VDP_SPRITES entries each; either NULL = sprites lie on the */
    const uint8_t *spr_group;   /* ground, each line at the depth of that line */
    const uint8_t *spr_main;    /* the same; NULL = all entries */
    uint32_t *fb[2];            /* left, right; XRGB */
    int pitch;                  /* in pixels, at least (n - 2 * crop) * scale */
    uint32_t bare;              /* tests: the colour for sub-pixels beyond the rendered columns; 0 = the backdrop, as usual */
} vdp_stereo;

typedef struct {
    int ext_left, ext_right;   /* extra pixels each side (widescreen) */
    int sprite_limits;         /* 1: hardware per-line sprite limits (flicker); 0: unlimited */
    /* Ultrawide: planes A (0) and B (1) from world buffers when non-NULL,
     * and sprite X read as a signed 16-bit value instead of 9 bits. */
    const vdp_world_plane *world[2];
    int wide_sprites;
    const vdp_hd *hd;          /* optional HD composition */
    /* optional: run fn(ctx, l0, l1) over lines [0, n) split across threads */
    void (*parallel)(void (*fn)(void *ctx, int l0, int l1), void *ctx, int n);
    const vdp_stereo *stereo;   /* optional stereo composition */
    uint32_t *fb_lo; int pitch_lo;   /* internal */
} vdp_render_opts;

/* Width of the active display in pixels (256 or 320), without extensions. */
int vdp_display_width(void);

/* Render into fb (pitch in pixels). Output size is
 * (ext_left + vdp_display_width() + ext_right) x VDP_H. */
void vdp_render(uint32_t *fb, int pitch, const vdp_render_opts *o);

/* After vdp_render: OR into used[tile] a bit per palette line (1 << pal)
 * for every pattern visible in the last frame (n = rendered width). */
void vdp_render_used_tiles(uint8_t used[2048], int n);

/* Genesis 9-bit colour to XRGB8888 using the console's DAC levels. */
uint32_t vdp_color(uint16_t c);

#endif
