/*
 * The host's stereo 3D state: the disparity table and picture margin made
 * from the settings, and the two eye pictures the renderer composes
 * (vdp_stereo in hw/vdp_render.h). The depth model is stereo/stereo_depth.h.
 */
#ifndef DS_STEREO_H
#define DS_STEREO_H
#include <stdint.h>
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

/* Tests (--shot-every): from now on, sub-pixels of the eye pictures that no
 * layer reaches get STEREO_BARE instead of the backdrop, which can look like
 * the ground. The console can't make that colour; tools/stereo_check.py looks
 * for it. */
#define STEREO_BARE 0xFFFF01FEu
void stereo_mark_bare(void);

#endif
