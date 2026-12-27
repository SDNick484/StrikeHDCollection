/* Depths for the sprite table. See stereo_sprites.h. */
#include "stereo_sprites.h"
#include "stereo_depth.h"

static int one_group(const spr_tag *a, const spr_tag *b)
{
    if (a->obj != b->obj || a->shadow != b->shadow) return 0;
    return !a->shadow || a->part == b->part;
}

void stereo_sprites(const spr_tag *t, const uint8_t *set, int n, const int16_t *row_disp,
                    int16_t *disp, uint8_t *group)
{
    int groups = 0;
    for (int i = 0; i < n; i++) {
        disp[i] = 0;
        group[i] = 0;
        if (!set[i]) continue;
        int row = t[i].gy;                  /* the object's height is in it */
        if (row < STEREO_ROW_MIN) row = STEREO_ROW_MIN;
        if (row > STEREO_ROW_MAX) row = STEREO_ROW_MAX;
        if (!t[i].screen) disp[i] = row_disp[row - STEREO_ROW_MIN];
        for (int k = 0; k < i && !group[i]; k++)
            if (group[k] && one_group(&t[k], &t[i])) group[i] = group[k];
        if (!group[i]) group[i] = (uint8_t)++groups;
    }
}
