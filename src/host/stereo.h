/*
 * The host's stereo 3D state: the disparity table and picture margin made
 * from the settings, the two eye pictures the renderer composes (vdp_stereo
 * in hw/vdp_render.h), and the window as two halves, one for each eye. The
 * depth model is stereo/stereo_depth.h.
 */
#ifndef DS_STEREO_H
#define DS_STEREO_H
#include <stdint.h>
#include <SDL3/SDL.h>
#include "hw/vdp_render.h"

int  stereo_on(void);                    /* the setting is on */
int  stereo_live(void);                  /* eye pictures of the last frame are valid (playfield, stereo on) */
int  stereo_scale(void);
int  stereo_eye_w(void);                 /* eye picture width in sub-pixels */
const uint32_t *stereo_eye(int eye);     /* 0 left, 1 right, after the swap setting; pitch = stereo_pitch() */
int  stereo_pitch(void);

/* When a setting, the widescreen width, or the HD pack changes: take the
 * settings over, and return the extension per side to render so that `ext`
 * stays visible beside the margin. At max_ext (the most the game and the
 * renderer can do) the visible width gives way, by at most the margin.
 * pack_scale = the active HD pack's scale, or 0. With stereo off, returns ext. */
int  stereo_widen(int ext, int max_ext, int pack_scale);
int  stereo_crop(void);                  /* of that extension, the game pixels per side to hide; 0 with stereo off */

/* Before each vdp_render: the request for this frame (n = rendered width), or
 * NULL when it gets no eye pictures. Decides what stereo_live() says. */
const vdp_stereo *stereo_begin_frame(int playfield, int n, int pack_scale);

/* For a frame with eye pictures: give plane A, as the game's ws_world() filled
 * it for this frame, the heights of its cells (the game's ws_heights, may be
 * NULL). Without them it lies on the ground. They stay valid until the next call. */
void stereo_add_heights(vdp_world_plane *a, int (*heights)(const vdp_world_plane *, int16_t *, uint8_t *));

/* Tests (--shot-every): from now on, sub-pixels of the eye pictures beyond the
 * rendered columns get STEREO_BARE instead of the backdrop, which can look like
 * the ground. The console can't make that colour; tools/stereo_check.py looks
 * for it. */
#define STEREO_BARE 0xFFFF01FEu
void stereo_mark_bare(void);

/* ---- the window ----
 * Side by side: the left half of the window is one eye's view, the right half
 * the other's, each half the width (a spare column at the far right stays
 * black). Every screen is laid out for one half and shown in both, so these
 * stand in for the output size and for drawing to the window. With stereo off
 * they change nothing. */
int  stereo_split(void);                 /* the window is two halves */
void stereo_hold_split(int on);          /* keep the halves while the setting is off for a while (graphics extraction) */
void stereo_view_size(SDL_Renderer *ren, int *w, int *h);     /* the size to lay out for: one half, or the window */

/* Up to stereo_sheet_end, drawing goes to a transparent sheet the size of one
 * half; the end lays it over both halves at the same place (screen depth). So
 * the host's drawing code, which also steps animations, runs once a frame. */
void stereo_sheet_begin(SDL_Renderer *ren);
void stereo_sheet_end(SDL_Renderer *ren);
/* The same for a screen without a game picture: size, black window, sheet. */
void stereo_screen_begin(SDL_Renderer *ren, int *w, int *h);

/* The eye pictures as textures, for the left and the right half (after the
 * swap setting); the picture is the top left stereo_eye_w() x VDP_H *
 * stereo_scale(). 0 when there are none: show the ordinary picture. */
int  stereo_eye_textures(SDL_Renderer *ren, SDL_Texture *out[2]);

/* For every event, and with NULL when there are no more (each frame): a mouse
 * event in the right half becomes one in the left half, and the pointer, which
 * only one eye sees, hides while it rests. With stereo off, neither. */
void stereo_mouse(SDL_Window *win, SDL_Event *e);

#endif
