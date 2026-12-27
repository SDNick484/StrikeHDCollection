/* Stereo depth model. See stereo_depth.h. */
#include "stereo_depth.h"

static int clamp(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

int stereo_range(const stereo_params *p)
{
    int strength = clamp(p->strength, 0, STEREO_STRENGTH_MAX);
    return (p->width_px * p->scale * strength + 500) / 1000;
}

int stereo_row_disp(const stereo_params *p, int row)
{
    const int last = STEREO_LINES - 1;
    int converge = clamp(p->converge, 0, 100);
    row = clamp(row, STEREO_ROW_MIN, STEREO_ROW_MAX);
    /* range * ((last - row) / last - converge / 100), over one divisor */
    int num = stereo_range(p) * ((last - row) * 100 - converge * last);
    int den = last * 100;
    /* round half away from zero, so both signs of depth round alike */
    return num < 0 ? -((-num + den / 2) / den) : (num + den / 2) / den;
}

int stereo_ground_disp(const stereo_params *p, int line)
{
    return stereo_row_disp(p, clamp(line, 0, STEREO_LINES - 1));
}

int stereo_eye_shift(int d, int eye)
{
    return eye ? d - d / 2 : -(d / 2);
}

int stereo_margin_px(const stereo_params *p)
{
    int most = 0;
    for (int row = STEREO_ROW_MIN; row <= STEREO_ROW_MAX; row++) {
        int d = stereo_row_disp(p, row);
        for (int eye = 0; eye < 2; eye++) {
            int s = stereo_eye_shift(d, eye);
            if (s < 0)
                s = -s;
            if (s > most)
                most = s;
        }
    }
    /* one spare pixel beyond the rounded-up shift */
    return (most + p->scale - 1) / p->scale + 1;
}

int stereo_total_ext(int ext, int margin_px, int max_ext, int *margin)
{
    /* the renderer widens in steps of 8 */
    int max = max_ext > 0 ? max_ext & ~7 : 0;
    int total = clamp((ext + margin_px + 7) & ~7, 0, max);
    *margin = total > ext ? total - ext : 0;
    return total;
}

void stereo_line_table(const stereo_params *p, int16_t out[STEREO_LINES])
{
    for (int line = 0; line < STEREO_LINES; line++)
        out[line] = (int16_t)stereo_ground_disp(p, line);
}

void stereo_row_table(const stereo_params *p, int16_t out[STEREO_ROWS])
{
    for (int i = 0; i < STEREO_ROWS; i++)
        out[i] = (int16_t)stereo_row_disp(p, STEREO_ROW_MIN + i);
}
