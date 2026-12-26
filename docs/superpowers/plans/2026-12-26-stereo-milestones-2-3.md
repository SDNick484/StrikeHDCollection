# Stereo 3D, Milestones 2 and 3 (buildings stand up, sprites stand up and fly) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** In stereo, buildings rise from the ground with level roofs, every sprite stands at the depth of the ground point under it, and flying things float above their shadows, in all three games.

**Architecture:** Two game-side data sources are added first, independently of the renderer: a height for every plane A cell (from the game's own occlusion data), and a tag for every hardware sprite (ground point and height, recorded by small read-only patches where the game emits the sprite). Then the stereo composition, which so far gives every pixel of a line the same disparity, takes a disparity for each pixel of plane A and for each sprite. One rule turns a screen row and a height into a disparity for both.

**Tech Stack:** C11, the project's recompiler patches (`hints.json`), the existing software renderer and SDL3 host, CMake, Python 3 with Pillow for checks.

**Spec:** `docs/superpowers/specs/2026-12-26-stereo-3d-design.md`. This plan follows `docs/superpowers/plans/2026-12-26-stereo-milestone-1.md` and replaces that plan's Task 5 (documents) with Task D below.

## Global Constraints

- Everything in the milestone 1 plan's Global Constraints still holds, in particular: stereo off leaves the game unchanged, no ROM data or generated code is committed, the game's priority order decides what covers what, and the disparity convention (positive is behind the screen; left eye `-(d / 2)`, right eye `d - d / 2`).
- The lockstep suite (`tools/lockstep_suite.sh build`) must report every scenario identical after every task. Patches added to `hints.json` only read game state and write host memory.
- One depth rule for everything: a pixel on screen row `y` that belongs to something `z` pixels above the ground has the disparity of ground row `y + z`. A wall therefore has one depth over its height, a level roof recedes like the ground, and a flying object has the depth of its shadow.
- A sprite's depth is decided once for each part of an object, never for each hardware sprite, so an object never splits.
- When a sprite is drawn over a plane A pixel that is nearer than the sprite's own depth, the sprite takes the nearer depth (the game shows the helicopter over buildings taller than its flying height).
- Anything without depth data falls back to the ground depth of its own row, as in milestone 1.
- Files that may be modified in addition to the milestone 1 list: `games/game.h`, `games/strike_engine.h`, `games/strike_world.c`, `games/<id>/<id>.c`, `games/<id>/hints.json`, `src/runtime/cpu.h`, `.gitignore`. Tasks B1 and C1 run in parallel in separate worktrees and must stay inside the files their task lists.

## Review Focus

1. **State that jumps.** After a save-state load or a rewind step, sprite tags from the old moment must not be applied to the new sprite table. Test: Task C1 validates each tag against the table entry it describes, and a test loads a state mid-flight and checks that stale tags are rejected.
2. **Objects at the picture's edge.** A building that is half off screen keeps the same heights as when fully visible. Test: Task B1 compares the heights of an object's visible cells between two frames in which it is fully and partly on screen.
3. **The helicopter over a tall building.** The sprite must not appear behind a building it is drawn over. Test: Task I3's renderer test with a tall plane A block under a far sprite.
4. **Destroyed buildings.** Rubble lies flat, and nothing keeps the height of the building that stood there. Test: Task B1's cache test changes the tile-map pointer of a cached object and expects fresh heights.
5. **Screens that are not the playfield.** The pause map and status screens reuse the sprite table for icons. Tags must not give those sprites depth. Test: Task I3 checks both eye pictures are absent (flat) on the pause screen after flying.

---

### Task B1: Heights for plane A cells

**Branch:** `stereo-heights` (worktree, from `main`). **Files:** `games/strike_world.c`, `games/strike_engine.h`, `games/game.h`, `games/desert/desert.c`, `games/jungle/jungle.c`, `games/urban/urban.c`; create `tools/stereo_heights_check.py`.

**Interfaces:**
- Produces in `games/strike_engine.h`:

```c
/* Height above the ground, in pixels, of the top-left pixel row of every cell of the overlay
 * plane painted by the last strike_ws_world() call (same w, h, cx0, cy0 as that plane).
 * z[] gets the height at the cell's top row; slope[] is 1 where the height falls by one for each
 * pixel row further down inside the cell (a wall), and 0 where it is level (a roof, or flat).
 * Cells with nothing standing get 0, 0. Returns 0 when the planes are not available. */
int strike_ws_heights(const strike_cfg *c, const vdp_world_plane *overlay, int16_t *z, uint8_t *slope);
```

- Produces in `games/game.h` (`game_module`): `int (*ws_heights)(const vdp_world_plane *overlay, int16_t *z, uint8_t *slope);`, set in all three game modules.
- Data, from the research notes (`research-sprites-and-buildings.md`, sections 3.1 and 3.2, which hold the tested code): each map object has a depth byte map with the stride and size of its tile block. Byte `$80` means nothing stands in that cell; otherwise the base line in world y is `base_y + (int8)byte`. Where the map pointer and `base_y` come from differs between Desert and the other two (the `strike_depth_map` function in the notes). The height rule is computed for each column over the whole object, not only its visible cells: `top` is the top y of the topmost standing opaque cell, `front` the bottom y of the lowest, `bl` the base line of the topmost, `H = max(0, bl - top)`; a cell at y above `top` gets `bl - y`, a cell below `front` gets 0, and others get `min(H, max(front, base) - y)`, never below 0.
- Heights are cached for each object, keyed on the object, its tile-map pointer, and its depth-map pointer.

- [ ] **Step 1:** Write `tools/stereo_heights_check.py` and a debug dump (an environment switch in the game or in `ds_test`, in the style of the existing `DS_*` switches) that writes, for chosen frames, the overlay cells' heights and the game's own base-line table at `[$FF0004]`. The script asserts that for every cell inside the loaded window, the base line used equals the game's table (skipping Desert's first playfield frame, a known exception), that heights are never negative, and that an object's visible cells keep their heights between a frame where it is fully on screen and one where it is partly off.
- [ ] **Step 2:** Run it and see it fail (no dump yet).
- [ ] **Step 3:** Implement `strike_ws_heights` with the cache, and the module pointers.
- [ ] **Step 4:** Run the check for all three games on flights of at least 3000 playfield frames each (the research inputs `fly.txt` and `fly2.txt` are available), including a wide view (`widescreen = 4`). Run the lockstep suite. Commit.

---

### Task C1: Tags for hardware sprites

**Branch:** `stereo-sprtags` (worktree, from `main`). **Files:** `games/desert/hints.json`, `games/jungle/hints.json`, `games/urban/hints.json`, `src/runtime/cpu.h` (one include); create `src/runtime/sprtag.h`, `src/runtime/sprtag.c`; `CMakeLists.txt` (add the source to `ds_core`); create `tools/stereo_tags_check.py`.

**Interfaces:**
- Produces in `src/runtime/sprtag.h`:

```c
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
void sprtag_reset(void);                   /* state load, rewind, game change */
```

- Patches (`post` kind): Desert `00BFD0` `spr_tag_direct(0, R.d[2], R.a[0], R.a[1]);`; Jungle `042EE4` `spr_tag_direct(1, R.d[2], R.a[0], R.a[1]);`; Urban `00D188` and `00D222` `spr_tag_buffered(R.a[0], R.a[1], R.a[3]);`; Urban `00752A` `spr_tag_commit();`. In Desert and Jungle the entry index is `d2 - 1`. In Urban it is `((a3 & $FFFF) - $4A00) / 8 - 1`, and tags wait in a pending array until the commit.
- Tag contents, from the research notes (section 2): the position record is at `+$28` of the object in Desert and `+$22` in the others, with height at `+8`. The part record has screen x and y at `+$1C` and `+$1E`, the part's extra height at `+$20`, and flags at `+$22` (bit 2 = shadow). `h` = position height plus part height, or for a shadow 0 (Urban: the signed byte at `+$2F` of the object). `gy` = part screen y plus `h`. Desert objects with bit 7 of the flag byte at `+$26` are screen-space.
- Validation in `sprtag_get`: a tag is returned only if the entry in VRAM (the sprite table at `$0400`, 8 bytes each) still has the y word, the size byte, the tile word, and the x word recorded with the tag. The link byte is not compared.
- `g_sprtag_on` defaults to 0, so a game with stereo off does no tagging work.

- [ ] **Step 1:** Write `tools/stereo_tags_check.py` and a debug log switch that writes, for each playfield frame, every non-empty sprite table entry the renderer would draw with its tag or "none". The script reports the share of visible entries with a valid tag and fails below 99.9 percent, checks that all parts of one object share `gx` and `gy` to within the part offsets, and that shadow parts have `h` 0 in Desert and Jungle.
- [ ] **Step 2:** Run it and see it fail.
- [ ] **Step 3:** Add the patches, regenerate the three games, implement `sprtag.c`.
- [ ] **Step 4:** Run the check on flights of at least 3000 playfield frames for each game with tagging on. Test a state load in mid-flight: stale tags are rejected until the game writes the table again. Run the lockstep suite with `g_sprtag_on` both 0 and 1 (a test switch may force it on). Commit.

---

### Task I2: Buildings in the composition

**Branch:** `stereo-buildings` (main checkout, after milestone 1's Task 4 and Task B1 are merged). **Files:** `src/stereo/stereo_depth.c/.h`, `src/hw/vdp_render.c/.h`, `src/hw/vdp_stereo.inc`, `src/host/stereo.c/.h`, `src/host/main.c`, `tests/stereo/*`, `tools/stereo_check.py`.

**Interfaces:**
- `stereo_depth.h` gains `int stereo_row_disp(const stereo_params *p, int row);`: the ground disparity for any row from -512 to 1024, the same line as `stereo_ground_disp` extended beyond the screen (not clamped to 0..223). `stereo_margin_px` uses the largest shift over rows 0..223 plus the largest height the host reports, so tall buildings at the top of the picture stay inside the margin.
- `vdp_world_plane` gains `const int16_t *z; const uint8_t *slope;` (may be NULL), parallel to `cells`.
- `vdp_stereo` gains `const int16_t *row_disp; int row0, rows;` (the table of `stereo_row_disp` for rows `row0 .. row0 + rows - 1`), replacing the use of `line_disp` for plane A and the window plane. `line_disp` stays for the ground and as the fallback.
- Behaviour: while drawing plane A from a world plane with `z`, the renderer records each pixel's height (`z` of its cell, minus the pixel's row inside the cell where `slope` is set, never below 0). The composition gives a plane A pixel on line `y` with height `zz` the disparity `row_disp[y + zz]`. Window plane pixels get disparity 0. Plane B is unchanged.
- The host fills the height buffers through `game->ws_heights` each playfield frame when stereo is live.

- [ ] **Step 1:** Extend the ROM-free renderer test: a plane A block with a height and a slope column gets the expected different shift from the ground on the same lines; a wall column has one disparity over its height; window plane pixels do not move; with `z` NULL the result equals milestone 1's.
- [ ] **Step 2:** See it fail, implement, see it pass.
- [ ] **Step 3:** Extend `tools/stereo_check.py` with a mode that takes the heights dump of Task B1 for the same frame and checks, on a sample of building pixels, that the measured shift between the eyes matches `row_disp[y + z]`. Run it for the three games. Run the lockstep suite. Commit.

---

### Task I3: Sprites in the composition

**Branch:** `stereo-sprites` (after Tasks I2 and C1 are merged). **Files:** as Task I2, plus `src/host/stereo.c` for the tag lookup.

**Interfaces:**
- `vdp_stereo` gains `const int16_t *spr_disp; const uint8_t *spr_group;` (80 entries each, indexed by sprite table entry; `spr_group` 0 = no depth data, otherwise entries with the same value belong to one part).
- Behaviour:
  - Each frame the host calls `sprtag_get` for the 80 entries. For a valid tag that is not screen-space, the disparity is `row_disp[gy]` (the ground point's row; height is already inside `gy`), and the group is a small number unique to the tag's `part`. Screen-space objects get disparity 0. Entries without a tag get group 0.
  - While drawing sprites, the renderer records which table entry drew each pixel.
  - Before the composition, for each group the renderer finds the smallest disparity of any plane A pixel lying under one of the group's opaque pixels where the sprite wins by priority. If that is smaller than the group's disparity, the group takes it.
  - The composition gives each sprite pixel its entry's disparity. A pixel whose entry has group 0 gets the ground disparity of the entry's bottom row (the bottom edge of that hardware sprite), which is the fallback.
  - `g_sprtag_on` is set while stereo is on, and `sprtag_reset` is called on state load, rewind, and when stereo is switched on.
- Off the playfield nothing changes: stereo is not live there, so tags are not consulted.

- [ ] **Step 1:** Extend the ROM-free renderer test: two sprite entries in one group move together by the group's disparity whatever their own rows; a sprite over a nearer plane A block takes the block's disparity; an entry with group 0 uses the ground disparity of its bottom row; priority order is unchanged.
- [ ] **Step 2:** See it fail, implement, see it pass.
- [ ] **Step 3:** With ROMs: on flights in the three games, check with a script that the helicopter's body and its shadow have the same measured shift between the eyes (they share a ground point) while the body is drawn higher on screen, and that no playfield frame has a visible sprite pixel with the fallback after the first frames. Check the pause screen after flying is flat. Check a state load and a rewind step show no one-frame jump of sprites (compare the frame after the load with the same frame reached without loading). Run the lockstep suite. Record the composition time for a frame. Commit.

---

### Task D: Documents and the hardware checklist

**Branch:** `stereo-docs` (last). **Files:** create `docs/17-stereo.md`, `docs/checklists/stereo.md`; modify `README.md` (one bullet).

- [ ] **Step 1:** Write `docs/17-stereo.md` in the style of the other numbered notes: what the setting does, the four settings, what stays flat, the limits (the CRT filter is off in stereo; objects without depth data, such as Jungle Strike's trees, lie flat), how it works (the depth rule, building heights from the game's occlusion maps, sprite tags and their patch addresses for each game, the margin, the composition, the two halves), the files, and how to run the check scripts. Every statement is checked against the code as merged.
- [ ] **Step 2:** Write `docs/checklists/stereo.md`, one checklist for all three milestones, which the owner runs alone wearing the glasses on Gentoo with MATE on Xorg. Each step has a command or menu path, an "Expected:" line taken from the code, and a blank. It covers: building from the fork; the glasses in side by side mode and the window fullscreen on their 3840x1080 output; turning Stereo 3D on; whether the halves fuse and which way depth runs, with "3D Swap Eyes" as the remedy; depth at 25, 50, 75, and 100 with a comfort note; convergence at 0, 50, and 100; buildings standing with level roofs; the helicopter above its shadow, and over a tall building; bullets, explosions, and the hoist; the HUD, minimap, message text, and menus single and sharp; the pause map and a cutscene flat; a save-state load and a rewind; widescreen 16:9; the frame rate; an HD pack if one is built; each of the three games; and what to send back. A final optional section covers a Steam Deck in Game Mode and is marked as untried.
- [ ] **Step 3:** Check both documents against the built game's menu names and settings keys, and the style rules. Commit.
