/*
 * Stereo depth model: turns the player's settings into a disparity for
 * each screen line. Pure integer arithmetic with no dependencies, so it
 * can be tested without the game.
 *
 * A positive disparity means behind the screen. Units are sub-pixels:
 * one game pixel is `scale` sub-pixels.
 */
#ifndef STEREO_DEPTH_H
#define STEREO_DEPTH_H
#include <stdint.h>

#define STEREO_LINES 224
#define STEREO_STRENGTH_MAX 30      /* per mille of the picture width */

typedef struct {
    int width_px;      /* visible picture width in game pixels (after the crop) */
    int scale;         /* sub-pixels per game pixel */
    int strength;      /* 0..STEREO_STRENGTH_MAX, per mille of width between the bottom and top lines */
    int converge;      /* 0..100: percent of the way from the bottom line to the top line that has zero disparity */
} stereo_params;

/* Disparity range between the bottom and the top line, in sub-pixels. */
int stereo_range(const stereo_params *p);
/* Ground disparity of screen line 0..223 (0 = top), in sub-pixels. Positive = behind the screen. */
int stereo_ground_disp(const stereo_params *p, int line);
/* Shift of one eye's picture for disparity d: eye 0 = left, 1 = right. */
int stereo_eye_shift(int d, int eye);
/* Game pixels the renderer must draw beyond each edge so no eye runs out of picture. */
int stereo_margin_px(const stereo_params *p);
/* Extra width per side to request: ext + margin, rounded up to a multiple of 8,
 * clamped to max_ext (also rounded down to a multiple of 8). Returns the new ext;
 * *margin receives what is left over for stereo after the clamp (0 or more). */
int stereo_total_ext(int ext, int margin_px, int max_ext, int *margin);
/* Fill out[STEREO_LINES] with stereo_ground_disp for every line. */
void stereo_line_table(const stereo_params *p, int16_t out[STEREO_LINES]);

#endif
