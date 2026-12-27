/*
 * Depths for the sprite table: from the tags of the game's sprites
 * (src/runtime/sprtag.h) to what the renderer wants (vdp_stereo in
 * vdp_render.h). Like the depth model, it can be tested without the game.
 */
#ifndef STEREO_SPRITES_H
#define STEREO_SPRITES_H
#include <stdint.h>
#include "runtime/sprtag.h"

/* For table entries 0..n - 1 (n at most 255), with set[i] saying whether t[i] is a tag at all: disp[i] is
 * the disparity of the ground below the entry's object, from a table of stereo_row_table, and group[i] a
 * number from 1 for entries that the renderer moves as one, or 0 without a tag. All of an object above the
 * ground is one group, so that it never splits. Each of its shadows, or other parts on the ground, is a
 * group of its own: the shadow stays on the ground when the object comes nearer. The table can also hold
 * entries that are not drawn, with tags from earlier frames: they get what their tag says too. */
void stereo_sprites(const spr_tag *t, const uint8_t *set, int n, const int16_t *row_disp,
                    int16_t *disp, uint8_t *group);

#endif
