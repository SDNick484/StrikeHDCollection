# Stereo 3D, Milestone 1 (pipeline, everything on the ground) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** With "Stereo 3D" set to Side by Side, the playfield is drawn once for each eye into the two halves of the window, with the whole battlefield receding like a tilted tabletop, and with the HUD, menus, and non-playfield screens flat.

**Architecture:** A small pure module turns settings into a disparity for each screen line. The renderer keeps its three layer buffers as today; a new composition step shifts each layer line by its disparity at sub-pixel scale and combines the layers in the game's own priority order, once for each eye. The host widens the rendered view by a margin, shows one eye in each half of the window, and draws its overlays once into an off-screen texture that is copied to both halves.

**Tech Stack:** C11, the project's existing software renderer and SDL3 host, CMake, Python 3 with Pillow for the screenshot checks, GitHub Actions for the tests that need no ROMs.

**Spec:** `docs/superpowers/specs/2026-12-26-stereo-3d-design.md`

## Global Constraints

- With `stereo = 0` the game is unchanged: the ordinary picture is byte for byte what it was, and `tools/lockstep_suite.sh build` reports every scenario identical.
- No ROMs, no generated code (`generated/`), and no screenshots of the games' art are committed. `rom/` and `generated/` in the working tree are git-ignored and must stay untracked.
- New logic goes in new files. Changes to existing files are hooks only, and only in: `CMakeLists.txt`, `src/hw/vdp_render.c`, `src/hw/vdp_render.h`, `src/host/main.c`, `src/host/settings.c`, `src/host/settings.h`, `src/host/menu.c`, `README.md`.
- New code is MIT like the project, C in the surrounding style (4 spaces, the file's naming, short comments that say why). Nothing GPL is linked into the game.
- The combining order of layers is the game's priority order (sprite high, A high, B high, sprite low, A low, B low, backdrop). Disparity never changes which layer wins.
- Disparity convention: a positive disparity `d` means behind the screen. The left eye's picture moves the pixel by `-(d / 2)` and the right eye's by `d - d / 2` (C integer division), so right minus left is exactly `d`. Units are sub-pixels: one game pixel is `scale` sub-pixels.
- Stereo scale is the HD pack's scale when a pack is active, and 4 otherwise.
- Documents and commit messages: the Oxford comma, no en dashes or em dashes, `vim` as the editor in any instruction, no systemd. No machine names, user names, home paths, or network addresses.
- Commits are local only, on the branch named in the task. Author `Nick Andrade <SDNick484@users.noreply.github.com>`. The controller pushes and opens pull requests.
- Build and run only inside the repository working tree and the session scratch folder. Headless runs use a private settings folder (`XDG_DATA_HOME`), `SDL_VIDEODRIVER=dummy`, and `SDL_AUDIODRIVER=dummy`, and every run has a timeout.

## Review Focus

1. **Picture edges at full strength.** With depth at its maximum and widescreen off, neither eye shows a black sliver, a wrapped sprite, or unloaded map at the left or right edge. Test: Task 3's screenshot check asserts that no column within the playfield lines of either eye is entirely backdrop black at maximum strength.
2. **A window that is not two screens wide.** Stereo in an ordinary 1280x720 window draws two letterboxed halves and does not crash or draw outside its half. Test: Task 4's window screenshot check at 1280x720.
3. **Widescreen plus margin over the limit.** 32:9 with stereo on must clamp to the game's `ws_max_ext` and the renderer's line buffer, not overrun them. Test: Task 1's unit test of the margin clamp helper, and Task 3's run at `widescreen = 4`.
4. **An HD pack at a scale other than 4.** With a 2x pack, disparities, crop, and output width all use scale 2. Test: Task 2's ROM-free renderer test runs the composition at scales 2 and 4.
5. **Leaving the playfield.** On the pause map and in menus both halves are the same flat picture, with no stale eye picture from the last playfield frame. Test: Task 3's check on a non-playfield frame, and Task 4's window screenshot on the pause screen.

---

### Task 1: Depth model, ROM-free test project, and CI

**Branch:** `stereo-depth`

**Files:**
- Create: `src/stereo/stereo_depth.h`, `src/stereo/stereo_depth.c`
- Create: `tests/stereo/CMakeLists.txt`, `tests/stereo/test_depth.c`
- Create: `.github/workflows/stereo-tests.yml`

**Interfaces:**
- Produces (`stereo_depth.h`, no includes beyond `<stdint.h>`):

```c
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
```

- Definitions the tests pin:
  - `stereo_range` = `(width_px * scale * strength + 500) / 1000`.
  - `stereo_ground_disp(line)` = `round(range * ((223 - line) / 223.0 - converge / 100.0))`, computed in integers.
  - `stereo_eye_shift(d, 0)` = `-(d / 2)`, `stereo_eye_shift(d, 1)` = `d - d / 2`.
  - `stereo_margin_px` = the largest absolute eye shift over all lines and both eyes, divided by `scale`, rounded up, plus 1.

- [ ] **Step 1: Write `tests/stereo/CMakeLists.txt`** as a standalone CMake project (`project(stereo_tests C)`), which builds `test_depth` from `test_depth.c` and `../../src/stereo/stereo_depth.c`, with `-Wall -Wextra -Werror` on GCC and Clang, and registers it with `enable_testing()` and `add_test`. It must configure without `generated/`.

- [ ] **Step 2: Write the failing tests in `tests/stereo/test_depth.c`** (plain `assert`, `main` returns 0), covering at least:

```c
stereo_params p = { 432, 4, 20, 0 };
assert(stereo_range(&p) == 35);                 /* 432*4*20/1000 = 34.56 */
assert(stereo_ground_disp(&p, 223) == 0);       /* bottom line at screen depth */
assert(stereo_ground_disp(&p, 0) == 35);        /* top line farthest */
assert(stereo_ground_disp(&p, 112) > 0 && stereo_ground_disp(&p, 112) < 35);
p.converge = 100;
assert(stereo_ground_disp(&p, 0) == 0 && stereo_ground_disp(&p, 223) == -35);
p.converge = 50;
assert(stereo_ground_disp(&p, 0) + stereo_ground_disp(&p, 223) == 0 || stereo_ground_disp(&p, 0) + stereo_ground_disp(&p, 223) == 1 || stereo_ground_disp(&p, 0) + stereo_ground_disp(&p, 223) == -1);
p.strength = 0;
for (int l = 0; l < 224; l++) assert(stereo_ground_disp(&p, l) == 0);
assert(stereo_margin_px(&p) == 1);
for (int d = -9; d <= 9; d++) assert(stereo_eye_shift(d, 1) - stereo_eye_shift(d, 0) == d);
assert(stereo_eye_shift(7, 0) == -3 && stereo_eye_shift(7, 1) == 4);
/* monotonic: farther up never has a smaller disparity */
/* margin covers every shift: for all lines and eyes, |shift| <= (margin - 1) * scale */
/* stereo_total_ext: (56, 5, 272) -> 64 with margin 8; (272, 5, 272) -> 272 with margin 0; (0, 5, 272) -> 8 with margin 8; (0, 0, 272) -> 0 with margin 0; (0, 5, 0) -> 0 with margin 0 */
/* stereo_line_table equals stereo_ground_disp for every line */
```

  Write the three commented groups as real assertions.

- [ ] **Step 3: Run and see it fail.** `cmake -S tests/stereo -B build-stereo-tests && cmake --build build-stereo-tests && ctest --test-dir build-stereo-tests --output-on-failure`. Expected: a link or compile failure for the missing functions.

- [ ] **Step 4: Implement `src/stereo/stereo_depth.c`.** Integer arithmetic only; rounding of negative values must be symmetric (round half away from zero).

- [ ] **Step 5: Run the tests.** Expected: `100% tests passed`.

- [ ] **Step 6: Write `.github/workflows/stereo-tests.yml`:** on `push` to `main` and on `pull_request`, one job on `ubuntu-latest` that checks out and runs the three commands of Step 3 with `--no-tests=error` on `ctest`. No ROMs, no SDL.

- [ ] **Step 7: Check the full game still configures and builds** (`cmake --build build --parallel`; the file is not yet part of it, so this only proves nothing else broke). Commit.

---

### Task 2: Stereo composition in the renderer

**Branch:** `stereo-compose` (from Task 1's branch)

**Files:**
- Create: `src/stereo/stereo_warp.h`, `src/stereo/stereo_warp.c` (pure, no project includes)
- Create: `src/hw/vdp_stereo.inc` (the composition; included at the end of `vdp_render.c`, so it can use that file's layer buffers and sampling helpers without making them public)
- Modify: `src/hw/vdp_render.h` (the `vdp_stereo` block and one field in `vdp_render_opts`), `src/hw/vdp_render.c` (one call after the HD composition, one `#include` at the end)
- Modify: `CMakeLists.txt` (add `src/stereo/*.c` to `ds_hw`, and its include directory)
- Create: `tests/stereo/test_warp.c`, `tests/stereo/test_render.c`; modify `tests/stereo/CMakeLists.txt`

**Interfaces:**
- Consumes: `stereo_eye_shift` from Task 1.
- Produces (`stereo_warp.h`):

```c
/* Forward map of one layer line into one eye's line.
 * n source pixels; disp[i] = disparity of source pixel i in sub-pixels; present[i] != 0 if the
 * layer has something there. The eye line has out_n sub-pixels and starts crop_px source pixels
 * in. map[X] receives the source sub-pixel index (i * scale + sx) shown at X, or -1.
 * Where two source pixels land on the same X, the one with the smaller disparity (nearer) wins;
 * equal disparities: the larger i. */
void stereo_map_line(const int16_t *disp, const uint8_t *present, int n, int scale, int eye,
                     int crop_px, int out_n, int32_t *map);
```

- Produces (`vdp_render.h`):

```c
/* Stereo output: when set, two more pictures are composed after the ordinary frame, one per
 * eye, at `scale` times the size: (n - 2 * crop) * scale wide, VDP_H * scale high, where n is
 * the rendered width (ext_left + display width + ext_right). line_disp[VDP_H] is the disparity
 * of every layer's pixels on each line (sub-pixels). The ordinary frame is unchanged. */
typedef struct {
    int scale;                  /* must equal hd->scale when HD composition is active */
    int crop;                   /* game pixels dropped from each side */
    const int16_t *line_disp;   /* VDP_H entries */
    uint32_t *fb[2];            /* left, right; XRGB */
    int pitch;                  /* in pixels */
} vdp_stereo;
```

  and in `vdp_render_opts`: `const vdp_stereo *stereo;   /* optional stereo composition */` added as the last public field before `fb_lo`.

- Behaviour:
  - The composition runs when `o && o->stereo && o->stereo->fb[0] && o->stereo->fb[1]`, split over lines with `o->parallel` when it is set.
  - For each line and each eye it builds one map for each of the three layers with `stereo_map_line` (in this milestone all three use `line_disp[line]`; `present` is "the layer buffer entry is non-zero"), then for every output sub-pixel takes the three mapped source pixels and combines them exactly as `compose_hd_lines` does: the same candidate order, HD art sampled through the existing helpers when a pack is active, flat palette colours otherwise.
  - Shadow and highlight are evaluated on the three mapped source pixels with the same rules as the ordinary path. The rules are duplicated in `vdp_stereo.inc` with a comment naming the lines they mirror, so that `vdp_render.c` keeps its upstream shape.
  - With the display disabled, both eye pictures are the backdrop colour.
  - A `vdp_stereo` with every `line_disp` entry 0 and `crop` 0 produces eye pictures that are each the ordinary frame enlarged `scale` times with nearest sampling (or, with an HD pack, identical to the HD frame).

- [ ] **Step 1: Write failing tests in `tests/stereo/test_warp.c`** for `stereo_map_line`: zero disparity gives the identity map offset by the crop; a uniform disparity of 6 at scale 4 moves every index by -3 in the left eye and +3 in the right; pixels with `present` 0 leave -1; indices that fall outside `[0, out_n)` are dropped without writing out of bounds (check with guard values either side of `map`); where a near and a far pixel collide, the near one is in the map.

- [ ] **Step 2: Write failing tests in `tests/stereo/test_render.c`.** The test defines `g_vram`, `g_cram`, `g_vsram`, and `g_vreg` itself and links the real `src/hw/vdp_render.c`. It sets up H40, display on, plane A and B name tables and a sprite table in VRAM, two or three made-up 8x8 patterns, and a palette, with a plane B pattern that differs between lines and columns so shifts are visible. Assertions:
  - with `stereo` NULL the ordinary frame equals a reference rendered before any stereo code runs in the same test (and the frame with `stereo` set is identical to it);
  - zero disparity: both eye pictures equal the ordinary frame enlarged by `scale`, at scales 2 and 4;
  - a constant `line_disp` of `d` on every line: the left eye picture equals the zero-disparity picture moved by `stereo_eye_shift(d, 0)` sub-pixels and the right by `stereo_eye_shift(d, 1)`, inside the cropped width;
  - a `line_disp` that differs between two lines moves those lines by different amounts;
  - a high-priority plane A pixel still covers a low-priority sprite pixel after shifting;
  - display disabled gives backdrop in both eyes.

- [ ] **Step 3: Run and see both fail** (missing symbols).

- [ ] **Step 4: Implement `stereo_warp.c`, `vdp_stereo.inc`, and the hooks.** In `vdp_render.c` the only edits are the call after the HD block at the end of `vdp_render` and `#include "vdp_stereo.inc"` at the end of the file. When no HD pack is active the composition uses a file-local empty `vdp_hd` (all tiles NULL) at the stereo scale, so the existing sampling helpers return flat colours.

- [ ] **Step 5: Run the ROM-free tests** (all three programs pass), then build the game and run `tools/lockstep_suite.sh build`. Expected: every line ends `identical` (or the suite's existing success wording), exit status 0. Commit.

---

### Task 3: Settings, margin, eye pictures, and headless screenshots

**Branch:** `stereo-host-render` (from Task 2's branch)

**Files:**
- Create: `src/host/stereo.h`, `src/host/stereo.c` (the host's stereo state: parameters from settings, the line table, the two eye buffers, the margin)
- Create: `tools/stereo_check.py`
- Modify: `src/host/settings.h`, `src/host/settings.c`, `src/host/menu.c`, `src/host/main.c`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 1's functions and Task 2's `vdp_stereo`.
- Produces: settings fields `stereo` (0 off, 1 side by side), `stereo_depth` (0..100, default 50, a percentage of `STEREO_STRENGTH_MAX`), `stereo_converge` (0..100, default 0), `stereo_swap` (0 or 1), saved through `FIELDS`. Menu entries under Picture, directly after "Widescreen": "Stereo 3D" (Off, Side by Side), "3D Depth" (slider 0 to 100, step 5), "3D Convergence" (slider 0 to 100, step 5), "3D Swap Eyes" (Off, On), each with a one-sentence description.
- Produces (`stereo.h`), used by Task 4:

```c
int  stereo_on(void);                    /* the setting is on */
int  stereo_live(void);                  /* eye pictures of the last frame are valid (playfield, stereo on) */
int  stereo_scale(void);
int  stereo_eye_w(void);                 /* eye picture width in sub-pixels */
const uint32_t *stereo_eye(int eye);     /* 0 left, 1 right, after the swap setting; pitch = stereo_pitch() */
int  stereo_pitch(void);
```

- Behaviour:
  - `apply_ws` asks for `stereo_total_ext(ext, margin, max_ext, &margin)` when stereo is on, where `max_ext` is the smaller of the game's `ws_max_ext` and the renderer's limit, and sets `g_ws_ext`, `g_ws_win`, and `ropts.ext_left/right` from the result. The visible width (`fb_w`) excludes the margin, and the ordinary frame shown anywhere (screenshots, thumbnails, the non-stereo path) is cropped by the margin, so the player sees the widescreen width they chose.
  - `on_vblank` sets `ropts.stereo` only when stereo is on, the playfield is up (`play`), and the launcher background and sandbox are not running. The painted world planes are used whenever stereo is live, at every width, so the margin columns hold real map.
  - Off the playfield `stereo_live()` is 0.
  - Changing any of the four settings in the menu takes effect on the next frame, through `apply_settings`.
  - `save_bmp` (the `--shot-every` path): when `stereo_live()`, it also writes `frame_NNNNNN_L.bmp` and `frame_NNNNNN_R.bmp` (eye pictures before the swap setting is applied). The ordinary `frame_NNNNNN.bmp` is still written.

- [ ] **Step 1: Write `tools/stereo_check.py`** (Pillow; run with `python -I`). Usage: `stereo_check.py DIR --scale S --range R --converge C [--expect-flat]`. For every `frame_*_L.bmp` in `DIR` with its `_R` partner and the ordinary frame:
  - with `--range 0`: left and right are identical, and equal the ordinary frame enlarged `S` times (nearest);
  - otherwise, for a sample of lines, the horizontal offset that best aligns the right eye line with the left eye line (search -64 to +64 sub-pixels, exact match of at least 90 percent of the overlapping pixels) equals the expected disparity for that line, computed with the same formula as `stereo_ground_disp`;
  - no column of either eye is a single colour over all lines (Review Focus 1);
  - `--expect-flat`: asserts there are no `_L`/`_R` files at all in `DIR`.
  It prints one line for each frame and exits non-zero on the first failure, naming the frame and line.

- [ ] **Step 2: Run it against a stock run and see it fail** (no eye pictures exist yet). The playfield frames of the stock test inputs are listed in the controller's notes for this task.

- [ ] **Step 3: Implement the settings, menu entries, `stereo.c`, and the hooks in `main.c`.**

- [ ] **Step 4: Verify headless, with a private settings folder whose `settings.ini` sets the stereo fields:**
  - `stereo = 0`: the ordinary frames are byte for byte those of a run of the unmodified `main` build with the same inputs, and no eye pictures are written.
  - `stereo = 1`, `stereo_depth = 0`: `stereo_check.py --range 0` passes.
  - `stereo = 1`, `stereo_depth = 100`, `widescreen` 0, 2, and 4, `stereo_converge` 0 and 50: `stereo_check.py` passes with the matching range and convergence, for Desert Strike, and for one playfield frame each of Jungle Strike and Urban Strike.
  - A frame on the pause map: no eye pictures for that frame.
  - `tools/lockstep_suite.sh build`: all identical.
  - Record in the report the renderer time for each frame with stereo off and on (the host already measures `render_ns`).

- [ ] **Step 5: Commit.**

---

### Task 4: Side by side presentation

**Branch:** `stereo-present` (from Task 3's branch)

**Files:**
- Modify: `src/host/main.c` (the present path), `src/host/stereo.c`, `src/host/stereo.h`
- Create: `tools/stereo_window_check.py`

**Interfaces:**
- Consumes: Task 3's `stereo.h`.
- Behaviour when stereo is on:
  - The render output is treated as two halves of `ow / 2` by `oh`. The game picture is placed in each half by the existing rules (`aspect`, `scaling`, integer scaling), as if the half were the whole window. The left half shows `stereo_eye(0)`, the right `stereo_eye(1)`. When `stereo_live()` is 0, both halves show the ordinary picture.
  - Everything `present` draws after the game picture (scene overlays, threat markers, HUD, minimap, sound lab, rewind banner, menu, messages, FPS) is drawn once into a transparent off-screen render target of `ow / 2` by `oh` and then copied to both halves. No host drawing or stepping code runs twice in a frame. Code that reads `game_dst` or the output size sees the half's geometry.
  - "Match window" widescreen uses the half's shape.
  - The CRT filter is not applied while stereo is on. The first time both are set, one message says so (the project's `say`).
  - Scanlines, when enabled, are drawn in both halves.
  - Launcher screens, the game picker, and every other screen that does not go through `present` are shown in both halves as well, so the glasses never show a picture stretched across both eyes. If a screen cannot be handled this way without restructuring, list it in the report instead of changing it.
- With stereo off, the present path is unchanged.

- [ ] **Step 1: Write `tools/stereo_window_check.py`** (Pillow). Given a window screenshot taken with the game's existing `--screen-shot` option: the image splits into two halves; outside the game picture rectangle the halves are identical; with `--flat` the halves are identical everywhere; with `--hud-box X Y W H` that rectangle is identical in both halves while the playfield around it differs; no non-black pixel of one half's picture crosses the centre line.

- [ ] **Step 2: Run it on a stereo-on run of Task 3's build and see it fail** (one picture across the whole window).

- [ ] **Step 3: Implement.**

- [ ] **Step 4: Verify headless** (dummy video driver, or Xvfb when the dummy driver cannot read back the window), window sizes 3840x1080 and 1280x720: a playfield frame with depth 100 passes the check with the HUD box; a pause map frame passes with `--flat`; a frame with the menu open has identical menu pixels in both halves; `stereo_swap = 1` exchanges the two halves' pictures; stereo off gives a window screenshot identical to the unmodified build's. Run the lockstep suite once more. Commit.

---

### Task 5: Player documentation and the hardware checklist

**Branch:** `stereo-docs` (from Task 4's branch)

**Files:**
- Create: `docs/17-stereo.md`, `docs/checklists/stereo-1.md`
- Modify: `README.md` (one bullet in the feature list, pointing to `docs/17-stereo.md`)

- [ ] **Step 1: Write `docs/17-stereo.md`** in the style of the other numbered notes: what the setting does, the four settings, what stays flat, the limits of this milestone (nothing stands up yet; the CRT filter is off in stereo), how it works (the depth model, the margin, the composition, the two halves), the files, and how to run the two check scripts. Every statement about behaviour is checked against the code as merged.

- [ ] **Step 2: Write `docs/checklists/stereo-1.md`**, a checklist the owner runs alone wearing the glasses, on Gentoo with MATE on Xorg. Each step has a command or menu path, an "Expected:" line taken from the code, and a blank. It covers: building from the fork (the ROM and generation steps from the README, with the SDL3 choice); putting the glasses in side by side mode (the glasses' own button) and the window fullscreen on the glasses' 3840x1080 output; turning Stereo 3D on; whether the two halves fuse; whether the far edge of the battlefield looks farther than the near edge, and "3D Swap Eyes" if it looks inverted; depth at 25, 50, 75, and 100 with a comfort note for each; convergence at 0, 50, and 100; the HUD, minimap, and menu sharp and single; the pause map and a cutscene flat; widescreen 16:9 with stereo; the frame rate with Show FPS on; edges of the picture at depth 100; an HD pack with stereo if one is built; and what to send back. A final optional section repeats the essentials on a Steam Deck in Game Mode and is marked as untried.

- [ ] **Step 3: Check both documents** against `./build/StrikeCollectionHD` menu names and the settings file keys, and for the style rules in Global Constraints. Commit.
