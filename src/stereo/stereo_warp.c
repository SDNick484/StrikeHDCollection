/* Stereo warp. See stereo_warp.h. */
#include "stereo_warp.h"
#include "stereo_depth.h"

void stereo_map_line(const int16_t *disp, const uint8_t *present, int n, int scale, int eye,
                     int crop_px, int out_n, int32_t *map)
{
    for (int X = 0; X < out_n; X++)
        map[X] = -1;
    for (int i = 0; i < n; i++) {
        if (!present[i])
            continue;
        int d = disp[i];
        int X = (i - crop_px) * scale + stereo_eye_shift(d, eye);
        for (int sx = 0; sx < scale; sx++, X++) {
            if (X < 0 || X >= out_n)
                continue;
            /* i only grows, so "not farther" is enough for the larger i to win a tie */
            if (map[X] < 0 || d <= disp[map[X] / scale])
                map[X] = i * scale + sx;
        }
    }
}
