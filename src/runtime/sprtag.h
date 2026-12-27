/*
 * A tag for every hardware sprite: the ground point and height of the game
 * object it belongs to, so that the stereo picture can put it at the right
 * depth. Patches (hints.json) call the spr_tag_ functions where each game
 * emits its sprites; they only read the game's state.
 */
#ifndef DS_SPRTAG_H
#define DS_SPRTAG_H
#include <stddef.h>
#include <stdint.h>

typedef struct {
    int16_t gx, gy;     /* ground point on screen, 320x224 view coordinates (no +128) */
    int16_t h;          /* height above the ground, raw (may be slightly negative) */
    uint8_t shadow;     /* 1: a shadow or ground part */
    uint8_t screen;     /* 1: a screen-space object, no depth */
    uint32_t obj, part; /* game object and part, for grouping */
} spr_tag;

extern int g_sprtag_on;                    /* host sets it; when 0 the patch functions return at once */
void spr_tag_direct(int game, uint32_t count, uint32_t a0, uint32_t a1);   /* Desert 0, Jungle 1 */
void spr_tag_buffered(uint32_t a0, uint32_t a1, uint32_t a3);              /* Urban: append */
void spr_tag_commit(void);                                                  /* Urban: at the DMA */
/* The tag of sprite table entry `index` (0..79), if it is still valid for the entry now in VRAM. */
int sprtag_get(int index, spr_tag *out);
/* The same for all 80 entries, of those in the list that the VDP draws; set[i] says whether t[i] is a tag.
 * The table also holds entries that are out of the list, with tags of objects that may be gone. */
void sprtag_drawn(spr_tag t[80], uint8_t set[80]);
void sprtag_reset(void);                   /* state load, rewind, game change */
/* All tags, to keep beside a machine state in memory (never in a file: a tag is only good for the
 * state it was kept with). Kept while tagging was off, they are none. */
size_t sprtag_size(void);
void sprtag_save(uint8_t *out);
void sprtag_load(const uint8_t *in);       /* right after cpu_state_load */

#endif
