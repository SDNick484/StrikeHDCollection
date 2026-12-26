/*
 * Stereo warp: where each source pixel of a layer line lands in one eye's
 * line. Pure integer arithmetic, so it can be tested without the game.
 * Disparities are as in stereo_depth.h: positive means behind the screen,
 * and one source pixel is `scale` sub-pixels.
 */
#ifndef STEREO_WARP_H
#define STEREO_WARP_H
#include <stdint.h>

/* Forward map of one layer line into one eye's line.
 * n source pixels; disp[i] = disparity of source pixel i in sub-pixels; present[i] != 0 if the
 * layer has something there. The eye line has out_n sub-pixels and starts crop_px source pixels
 * in. map[X] receives the source sub-pixel index (i * scale + sx) shown at X, or -1.
 * Where two source pixels land on the same X, the one with the smaller disparity (nearer) wins;
 * equal disparities: the larger i. */
void stereo_map_line(const int16_t *disp, const uint8_t *present, int n, int scale, int eye,
                     int crop_px, int out_n, int32_t *map);

#endif
