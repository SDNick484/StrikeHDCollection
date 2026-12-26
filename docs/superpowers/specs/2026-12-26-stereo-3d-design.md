# Stereo 3D for XR glasses: design

Status: approved by the owner on 2026-12-26.

## Intent

Play the three Strike games on XR glasses that show a 3840x1080 side by side picture, with real
depth: the battlefield recedes, buildings stand up from it, and the helicopter floats above its
shadow. The games are 2D, so the depth has to be built from what the game knows about its own
scene. It cannot come from a depth buffer, because there is none.

Targets: a Gentoo laptop on Xorg and a Steam Deck in Game Mode, each with the glasses switched to
their side by side mode. Windows is not a target, but nothing here should break it.

## Goals

- A "Stereo 3D" setting beside Widescreen: Off, or Side by Side. Off is the default.
- A depth strength slider, a convergence slider (which part of the scene sits at screen depth),
  and an eye swap toggle.
- With the setting off, the game is unchanged: same picture, same lockstep results.
- Menus, the pause map, briefings, and cutscenes stay flat. So do the status HUD, the minimap, and
  every other overlay the host draws.
- The work stays easy to rebase on upstream, and could be offered upstream later.
- The depth logic can be tested without ROMs and without glasses.

## Non-goals

- Head tracking, OpenXR, or a floating virtual screen. That can be added later on top of this.
- Half-width side by side for ordinary 3D televisions, top and bottom, or anaglyph.
- The CRT shader in stereo. It is switched off while stereo is on, with a message.
- Changing game logic beyond what widescreen already changes.

## Anti-goals

- Depth that hurts to look at. The default strength is modest, and anything uncertain is drawn at
  the depth of the ground beneath it instead of guessed.
- A sprite that tears apart because its pieces were given different depths.
- Game data in the repository. ROMs and the code generated from them are never committed.

## What the source gives us

Checked by reading the source at upstream commit `3ae0992`, and by building it and running it
headless on Linux with the three ROMs (SHA-1 sums matched).

- The renderer (`src/hw/vdp_render.c`) draws each line into three separate buffers, plane A,
  plane B, and sprites, and only then picks the visible pixel by priority. The HD path
  (`compose_hd_lines`) already composites those buffers again at a higher scale.
- In all three games the ground is plane B, and buildings and other map objects are plane A.
- The widescreen code (`games/strike_world.c`, `strike_ws_world`) rebuilds both planes from the
  game's map data every frame while the playfield is up. Its building loop walks the game's
  map-object list and has each object's rectangle in tiles.
- The host knows when the playfield is on screen (`strike_ws_active` plus the map check in
  `on_vblank`), and uses that today to switch widescreen and the HUD on and off.
- The player's position record holds x, y, and height.
- The recompiler supports small per-instruction patches driven by runtime variables
  (`hints.json`, kinds `imm` and `post`). Widescreen uses 14 of them per game.
- The status HUD, minimap, threat markers, and menus are drawn by the host after the game
  picture (`present` in `src/host/main.c`), not by the game.
- A headless mode writes screenshots (`--frames`, `--inputs`, `--shot-every`).

Not known yet: how each game builds its hardware sprite list from its objects. Nothing in the
project's notes covers it. That is the open question of milestone 3.

## Approaches

1. **Stereo inside the renderer, with the game's own side by side output.** Chosen. Each layer is
   shifted separately for each eye before the layers are combined, so nothing is hidden behind a
   shifted building: the ground under it was drawn anyway. It needs no runtime, and it can be
   checked from screenshots.
2. **The same renderer work, shown through OpenXR as a floating screen.** Not now. It adds head
   tracking, but it depends on a Monado driver that has not passed its hardware test, and on a
   runtime the game does not otherwise need. It can sit on top of approach 1 later.
3. **Colour plus a depth map, shifted by an outside tool.** Rejected. A single combined picture
   has holes wherever a near object moves aside, and the separate layers are exactly what avoids
   that.

## Design

### Depth model

The view is a fixed, tilted look at a flat ground, with no perspective. So depth is a matter of
choice, and the model is simple on purpose:

- **Ground:** depth grows evenly from the bottom of the picture to the top. Each screen line has
  one depth.
- **Things standing on the ground** take the depth of the ground line under their base, over
  their whole height, so they stand upright.
- **Things above the ground** take the depth of the ground point below them.
- **Anything of unknown origin** takes the depth of the ground at its own line, which makes it
  look painted on the ground. That is dull, and never wrong enough to hurt.

Depth becomes a horizontal shift, the disparity. Convention: for a point behind the screen, the
left eye's picture has it further left and the right eye's further right, by half the disparity
each. Disparity is kept in sub-pixels of the output scale, because a whole game pixel is about
four and a half screen pixels wide on the glasses, far too coarse a step.

Two settings shape it: strength (the disparity between the nearest and farthest ground lines, as
a share of the picture width, 0 to about 3 percent) and convergence (which line has zero
disparity).

### Renderer

- `vdp_render_opts` gains an optional stereo block, in the same way it has an optional HD block.
  When it is absent, nothing changes.
- When it is present, the renderer also keeps one disparity value for each pixel of each layer,
  and after the normal picture it builds two more pictures, one for each eye:
  1. each layer's line is shifted by its pixels' disparities, at the output scale;
  2. the shifted layers are combined in the game's own priority order, exactly as today.
- The combining order is deliberately the game's, not "nearest wins". The game's order is known
  to be right, and depth guesses must never change what covers what.
- The eye pictures are built at the HD pack's scale when a pack is active, and at four times
  otherwise, sampling HD art when there is some. Shadow and highlight are applied after shifting.
- The ordinary picture is still rendered. Thumbnails, the minimap capture, the HD dump, and
  screenshots keep using it.
- The depth model is a small module of pure functions with no dependency on the game or on SDL.
  The stereo composition lives in its own file. The changes to existing files are hooks.

### Margin

Shifting needs picture beyond both edges. The renderer already draws extra columns for
widescreen, and the game's map loading already follows the widescreen width through
`g_ws_ext`. Stereo adds its largest shift to that width, and each eye's picture is cropped back.
With widescreen off, the game therefore runs with a few extra columns. That is the one way stereo
touches game behaviour, it only happens while stereo is on, and it is the path widescreen has
already tested.

### Host

- Settings: `stereo` (off, side by side), `stereo_depth`, `stereo_converge`, `stereo_swap`, saved
  in `settings.ini`, with entries under Settings, then Picture.
- Presentation: the window is treated as two halves. Each half gets its eye's picture, sized as
  if the half were the whole window. Everything the host draws on top is drawn once into an
  off-screen picture and copied to both halves, so it sits at screen depth and no host code runs
  twice.
- "Match window" widescreen uses the half's shape.
- Off the playfield, both halves show the same flat picture.
- Putting the window on the glasses and switching them to side by side is left to the player for
  now. The `glasses-openxr` launcher already does both for another project, and can gain a mode
  that starts no runtime.

### Milestones

1. **The pipeline, with everything on the ground.** All three layers take the ground's depth at
   each line. The battlefield looks like a tilted tabletop and nothing stands up yet. This proves
   the settings, the shifting, the margins, the two halves, and the overlays, and it is the first
   thing to look at on the glasses, to judge comfort and the range of the sliders.
2. **Buildings stand up.** The map painter also reports, for each plane A cell, the base line of
   the object it belongs to.
3. **Sprites stand up and fly.** Each hardware sprite is tagged with the object it belongs to, so
   all pieces of an object share one depth, and flying objects take the ground point below them.
   This needs a patch in each game's sprite builder, which has to be found first. If it cannot be
   found for a game, that game keeps its sprites on the ground.

Each milestone ends with a short checklist for the glasses. The owner has since asked for all
three milestones to be built straight through, so the checklists are run together at the end, and
the defaults are tuned then.

## Testing

- **Without ROMs (runs in CI):** unit tests of the depth model, and of the shift and combine step
  on small made-up layer lines: zero strength gives two pictures identical to the ordinary one,
  a known disparity moves a pixel by the expected amount in each eye, the eye swap swaps, and the
  priority order is unchanged by shifting.
- **With ROMs (local only):** the existing lockstep suite must still pass. A headless run saves
  both eye pictures; a script checks that the two differ by the expected shift on ground lines,
  that they are identical off the playfield, and that zero strength reproduces the ordinary
  picture exactly.
- **On the glasses:** the checklist of each milestone.

The fork gets a small GitHub Actions workflow for the tests that need no ROMs. The full build
cannot run in CI, because it needs the ROMs.

## Constraints

- Upstream is MIT, and so are the additions. Nothing GPL is linked into the game.
- One branch and one pull request for each change, into the fork's `main`. Upstream changes come
  in by merge, not rebase.
- New code follows the surrounding style: C, the same naming, short comments that say why.
- No ROMs, no generated code, and no screenshots of the games' art in the repository.

## Risks

1. **Sprite tagging (milestone 3).** New reverse engineering in three ROMs. The fallback is
   honest: sprites stay on the ground.
2. **Comfort.** Only the glasses can settle the defaults. Milestone 1 exists to find out early.
3. **Speed.** Two extra pictures at four times scale are built on the CPU each frame. The HD path
   already does one and spreads it over threads. Milestone 1 measures it on both targets; the
   fallback is a lower scale.
4. **Rebasing.** `src/host/main.c` is one large file that upstream changes often. Host changes
   are kept to a few call sites, with the logic in new files.
5. **Game Mode on the Steam Deck.** A fullscreen 3840x1080 window with the glasses in side by
   side mode is expected to work, and has not been tried.

## Left to the builder

- The names and exact layout of the new files and structures.
- How the stereo composition reaches the renderer's layer buffers and sampling helpers.
- The slider ranges and defaults before the first hardware look.
- The headless options for saving both eye pictures.
