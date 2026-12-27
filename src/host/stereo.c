/* Host side of stereo 3D. See stereo.h. */
#include <SDL3/SDL.h>
#include "settings.h"
#include "stereo.h"
#include "stereo_depth.h"
#include "sprtag.h"

#define PLAIN_SCALE 4                       /* sub-pixels per game pixel without an HD pack */
#define EYE_PITCH   (VDP_MAX_W * 4)         /* the widest picture at the largest scale */

/* From the settings (stereo_widen), for the frames to come */
static stereo_params par;
static int16_t line_disp[STEREO_LINES], row_disp[STEREO_ROWS];
static int16_t spr_disp[VDP_SPRITES];       /* of this frame's sprite table */
static uint8_t spr_group[VDP_SPRITES];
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

/* The game's sprites are only tagged while someone looks at the tags. Those
 * from before a pause in that are of another moment. */
static void tag_sprites(int on)
{
    if (on && !g_sprtag_on) sprtag_reset();
    g_sprtag_on = on;
}

int stereo_widen(int ext, int max_ext, int pack_scale)
{
    tag_sprites(stereo_on());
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
    stereo_row_table(&par, row_disp);
    crop = margin;
    ready = 1;
    return total;
}

/* From the tags of the table in VRAM, which the frame is drawn from: each
 * sprite at the ground below its object, and one group for each part. */
static void sprite_depths(void)
{
    spr_tag t[VDP_SPRITES];
    int groups = 0;
    for (int i = 0; i < VDP_SPRITES; i++) {
        spr_group[i] = 0;
        if (!sprtag_get(i, &t[i])) continue;
        int row = SDL_clamp(t[i].gy, STEREO_ROW_MIN, STEREO_ROW_MAX);       /* gy: the object's height is in it */
        spr_disp[i] = t[i].screen ? 0 : row_disp[row - STEREO_ROW_MIN];
        for (int k = 0; k < i && !spr_group[i]; k++)
            if (spr_group[k] && t[k].part == t[i].part) spr_group[i] = spr_group[k];
        if (!spr_group[i]) spr_group[i] = (uint8_t)++groups;
    }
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
    sprite_depths();
    req = (vdp_stereo){ .scale = par.scale, .crop = crop, .line_disp = line_disp,
                        .row_disp = row_disp, .row0 = STEREO_ROW_MIN, .rows = STEREO_ROWS,
                        .spr_disp = spr_disp, .spr_group = spr_group,
                        .fb = { eye_fb[0], eye_fb[1] }, .pitch = EYE_PITCH, .bare = bare };
    live = 1;
    live_scale = par.scale;
    live_w = par.width_px * par.scale;
    return &req;
}

void stereo_add_heights(vdp_world_plane *a, int (*heights)(const vdp_world_plane *, int16_t *, uint8_t *))
{
    enum { CELLS = (VDP_MAX_W / 8 + 2) * (VDP_H / 8 + 2) };     /* the widest view, scrolled off the cell grid */
    static int16_t z[CELLS];
    static uint8_t slope[CELLS];
    int ok = heights && a->w > 0 && a->h > 0 && a->w <= CELLS / a->h && heights(a, z, slope);
    a->z = ok ? z : NULL;
    a->slope = ok ? slope : NULL;
}

/* ---------------- the window ---------------- */
#define POINTER_NS 1500000000ull                /* the mouse pointer rests this long before it hides */
static int held;
static SDL_Texture *sheet;                      /* NULL with a size set: that size failed, don't try it again */
static int sheet_w, sheet_h, sheet_on;

int stereo_split(void) { return stereo_on() || held; }
void stereo_hold_split(int on) { held = on; }

void stereo_view_size(SDL_Renderer *ren, int *w, int *h)
{
    SDL_GetRenderOutputSize(ren, w, h);
    if (stereo_split() && *w > 1) *w /= 2;
}

/* Overlays then go straight to the window: the left half only, said once. */
static void sheet_failed(SDL_Renderer *ren)
{
    SDL_Log("stereo: no overlay texture, overlays show in the left half only (%s)", SDL_GetError());
    SDL_SetRenderTarget(ren, NULL);             /* a failed switch still leaves the new target set */
    if (sheet) SDL_DestroyTexture(sheet);
    sheet = NULL;
}

void stereo_sheet_begin(SDL_Renderer *ren)
{
    if (!stereo_split() || sheet_on) return;
    int w, h;
    stereo_view_size(ren, &w, &h);
    if (sheet_w != w || sheet_h != h) {
        if (sheet) SDL_DestroyTexture(sheet);
        sheet = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, w, h);
        sheet_w = w; sheet_h = h;
        if (!sheet) { sheet_failed(ren); return; }
        SDL_SetTextureScaleMode(sheet, SDL_SCALEMODE_NEAREST);
        /* blending onto a transparent sheet leaves colours already multiplied by
         * their alpha: plain blending would apply it twice and darken them */
        SDL_SetTextureBlendMode(sheet, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
    }
    if (!sheet) return;
    if (!SDL_SetRenderTarget(ren, sheet)) { sheet_failed(ren); return; }
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 0);
    SDL_RenderClear(ren);
    sheet_on = 1;
}

void stereo_sheet_end(SDL_Renderer *ren)
{
    if (!sheet_on) return;
    sheet_on = 0;
    SDL_SetRenderTarget(ren, NULL);
    for (int half = 0; half < 2; half++) {
        SDL_FRect dst = { (float)(half * sheet_w), 0, (float)sheet_w, (float)sheet_h };
        SDL_RenderTexture(ren, sheet, NULL, &dst);
    }
}

void stereo_screen_begin(SDL_Renderer *ren, int *w, int *h)
{
    stereo_view_size(ren, w, h);
    if (!stereo_split()) return;
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    stereo_sheet_begin(ren);
}

int stereo_eye_textures(SDL_Renderer *ren, SDL_Texture *out[2])
{
    static SDL_Texture *eye_tex[2];             /* left and right half, at the largest size */
    if (!stereo_live()) return 0;
    for (int half = 0; half < 2; half++) {
        if (!eye_tex[half]) eye_tex[half] = SDL_CreateTexture(ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, EYE_PITCH, VDP_H * 4);
        if (!eye_tex[half]) return 0;
        SDL_UpdateTexture(eye_tex[half], &(SDL_Rect){ 0, 0, live_w, VDP_H * live_scale }, stereo_eye(half), EYE_PITCH * 4);
        out[half] = eye_tex[half];
    }
    return 1;
}

void stereo_mouse(SDL_Window *win, SDL_Event *e)
{
    static int hidden;                          /* by us */
    static uint64_t moved;
    if (!stereo_split()) {
        if (hidden) { SDL_ShowCursor(); hidden = 0; }
        moved = 0;
        return;
    }
    float *x = !e ? NULL : e->type == SDL_EVENT_MOUSE_MOTION ? &e->motion.x
             : e->type == SDL_EVENT_MOUSE_BUTTON_DOWN || e->type == SDL_EVENT_MOUSE_BUTTON_UP ? &e->button.x : NULL;
    if (x || !moved) {
        moved = SDL_GetTicksNS();
        if (hidden) { SDL_ShowCursor(); hidden = 0; }
    } else if (!hidden && SDL_GetTicksNS() - moved > POINTER_NS) {
        SDL_HideCursor();
        hidden = 1;
    }
    int w = 0;
    if (x && SDL_GetWindowSize(win, &w, NULL) && *x >= w / 2) *x -= (float)(w / 2);
}
