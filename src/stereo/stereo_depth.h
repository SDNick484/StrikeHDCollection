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

/* Ground rows with a depth of their own. Rows beyond the screen are where the
 * ground under something high or half off the screen is; past these limits the
 * depth stays the same, so a tall building whose foot is far below the screen
 * does not jump out at the picture's edge. */
#define STEREO_ROW_MIN (-64)
#define STEREO_ROW_MAX (STEREO_LINES - 1 + 80)
#define STEREO_ROWS    (STEREO_ROW_MAX - STEREO_ROW_MIN + 1)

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
/* The same line for any row, on the screen or not (clamped to STEREO_ROW_MIN..STEREO_ROW_MAX). A pixel on
 * screen row y of something z pixels above the ground there has the disparity of row y + z. */
int stereo_row_disp(const stereo_params *p, int row);
/* Shift of one eye's picture for disparity d: eye 0 = left, 1 = right. */
int stereo_eye_shift(int d, int eye);
/* Game pixels the renderer must draw beyond each edge so no eye runs out of picture, for every
 * disparity stereo_row_disp can give. */
int stereo_margin_px(const stereo_params *p);
/* Extra width per side to request: ext + margin, rounded up to a multiple of 8,
 * clamped to max_ext (also rounded down to a multiple of 8). Returns the new ext;
 * *margin receives what is left over for stereo after the clamp (0 or more). */
int stereo_total_ext(int ext, int margin_px, int max_ext, int *margin);
/* Fill out[STEREO_LINES] with stereo_ground_disp for every line. */
void stereo_line_table(const stereo_params *p, int16_t out[STEREO_LINES]);
/* Fill out[STEREO_ROWS] with stereo_row_disp for STEREO_ROW_MIN and the rows after it. */
void stereo_row_table(const stereo_params *p, int16_t out[STEREO_ROWS]);

/* A step in depth between two pixels that touch in the source pulls them apart in one eye. Up to this
 * many sub-pixels it is a seam, a small step in one surface such as a slanted wall; wider, it is a real
 * edge, beside which the layer below shows. */
#define STEREO_SEAM_MAX 2

/* Close the seams in a map that stereo_map_line (stereo_warp.h) made from the same arguments. Where source
 * pixels i and i + 1 are both present and lie 1..STEREO_SEAM_MAX sub-pixels apart, the farther one's edge
 * is repeated over the gap. As in stereo_map_line, something nearer that landed there stays. */
void stereo_close_seams(const int16_t *disp, const uint8_t *present, int n, int scale, int eye,
                        int crop_px, int out_n, int32_t *map);

#endif
