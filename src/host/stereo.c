/* Host side of stereo 3D. See stereo.h. */
#include <SDL3/SDL.h>
#include "settings.h"
#include "stereo.h"
#include "stereo_depth.h"

#define PLAIN_SCALE 4                       /* sub-pixels per game pixel without an HD pack */
#define EYE_PITCH   (VDP_MAX_W * 4)         /* the widest picture at the largest scale */

/* From the settings (stereo_widen), for the frames to come */
static stereo_params par;
static int16_t line_disp[STEREO_LINES];
static int crop, ready;
static uint32_t bare;                       /* 0 except in tests */

/* The last frame, which a settings change must not relabel */
static uint32_t *eye_fb[2];
static int live, live_scale = PLAIN_SCALE, live_w;

int stereo_on(void) { return g_set.stereo != 0; }
int stereo_live(void) { return live && stereo_on(); }
int stereo_scale(void) { return live_scale; }
int stereo_eye_w(void) { return live_w; }
int stereo_pitch(void) { return EYE_PITCH; }
int stereo_crop(void) { return crop; }
void stereo_mark_bare(void) { bare = STEREO_BARE; }
const uint32_t *stereo_eye(int eye) { return eye_fb[(eye != 0) ^ (g_set.stereo_swap != 0)]; }

/* Both eyes at the largest size, once: changing a setting never reallocates. */
static int alloc_eyes(void)
{
    for (int eye = 0; eye < 2; eye++)
        if (!eye_fb[eye]) eye_fb[eye] = SDL_calloc((size_t)EYE_PITCH * VDP_H * 4, sizeof(uint32_t));
    return eye_fb[0] && eye_fb[1];
}

int stereo_widen(int ext, int max_ext, int pack_scale)
{
    crop = ready = 0;
    if (!stereo_on() || !alloc_eyes()) return ext;
    par.width_px = 320 + 2 * ext;
    par.scale = pack_scale ? pack_scale : PLAIN_SCALE;
    par.strength = (STEREO_STRENGTH_MAX * g_set.stereo_depth + 50) / 100;
    par.converge = g_set.stereo_converge;
    int need = stereo_margin_px(&par), margin;
    int total = stereo_total_ext(ext, need, max_ext, &margin);
    if (total < need) return ext;           /* no room at all: this game stays flat */
    if (margin < need) {
        /* at the limit: a slightly narrower picture instead of empty edges
         * (it also needs no more margin than the wider one) */
        margin = need;
        par.width_px = 320 + 2 * (total - need);
    }
    stereo_line_table(&par, line_disp);
    crop = margin;
    ready = 1;
    return total;
}

const vdp_stereo *stereo_begin_frame(int playfield, int n, int pack_scale)
{
    static vdp_stereo req;
    live = 0;
    if (!playfield || !stereo_on() || !ready) return NULL;
    /* the renderer skips a request it can't meet without saying so, and the
     * buffers would keep an old picture: ask only for what it will do */
    if (par.scale != (pack_scale ? pack_scale : PLAIN_SCALE)) return NULL;
    if (n > VDP_MAX_W || n - 2 * crop != par.width_px) return NULL;
    req = (vdp_stereo){ .scale = par.scale, .crop = crop, .line_disp = line_disp,
                        .fb = { eye_fb[0], eye_fb[1] }, .pitch = EYE_PITCH, .bare = bare };
    live = 1;
    live_scale = par.scale;
    live_w = par.width_px * par.scale;
    return &req;
}
