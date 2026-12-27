# Stereo 3D

Side by side stereo for XR glasses and 3D displays: each half of the window holds one eye's picture, the tilted battlefield recedes into the screen, and buildings stand up from it. The games are 2D, so there is no depth buffer. The depth is built from what each game knows about its own scene.

**Nothing has been viewed on real glasses or a real 3D display yet.** Everything here was checked from the code, from tests, and from screenshots. The hardware checklist is `docs/checklists/stereo.md`.

## Settings

Settings → **3D**. All four are saved in `settings.ini`.

| Menu item | Key | Values | Default | What it does |
|---|---|---|---|---|
| Stereo 3D | `stereo` | Off (0), Side by Side (1) | Off | Turns the feature on. |
| 3D Depth | `stereo_depth` | 0 to 100%, in steps of 5 | 50 | How far the top of the battlefield recedes behind the bottom. |
| 3D Convergence | `stereo_converge` | 0 to 100%, in steps of 5 | 0 | How far up the picture the ground meets the screen. Everything below that line comes out toward you. |
| 3D Swap Eyes | `stereo_swap` | Off (0), On (1) | Off | Exchanges the left and right pictures. |

At 100% depth, the disparity between the bottom and top screen lines is 3% of the visible picture width (`STEREO_STRENGTH_MAX`, in thousandths); at 50% it is 1.5%. The depth and convergence defaults are first guesses.

## What is on screen

- Each half of the window shows one eye's view, laid out as if that half were the whole window. A spare column at the far right of an odd-width window stays black.
- Only the live battlefield has depth. The pause map, status screens, cutscenes, and the launcher show the same flat picture in both halves.
- The status HUD, minimap, threat markers, menus, on-screen messages, and the FPS line are drawn once and copied to both halves, so they sit at screen depth.
- "Match window" widescreen uses the shape of one half.
- The mouse works in either half. The pointer is only seen by one eye, so it hides after it has rested for 1.5 seconds.
- The ordinary picture is still rendered for save thumbnails, the HD graphics dump, and similar uses. With Stereo 3D off, the game shows what it showed before.

## Known limits

- The CRT filter is off while stereo is on. The game says so once: "The CRT picture is off while Stereo 3D is on".
- At 32:9 the visible picture is slightly narrower in stereo. The flat picture is 864 pixels wide, which leaves no room beyond the game's limit of 272 extra pixels a side, so the margin that stereo needs comes out of the visible width: 844 pixels at the default depth and convergence, 828 at depth 100 and convergence 0, and 826 at depth 100 and convergence 100.
- Objects without depth data lie flat, such as Jungle Strike's trees, signs, and gate posts.
- A few building parts still lie flat because the game's depth maps do not cover them: a pylon column in Jungle Strike, the outer columns of a pyramid tower in Urban Strike campaign 4, and the end of a low wing in Urban Strike campaign 7.
- A step in depth inside a building that is wider than 2 sub-pixels shows a sliver of the layer below. Narrower seams are closed.
- The HUD, minimap, menus, messages, the pause map, cutscenes, and the launcher are flat at screen depth. Operating system file dialogs and error boxes are not doubled.
- Build HD Pack has not been run with stereo on.
- Depth and convergence defaults are first guesses that have not been tuned on glasses.

<!-- SPRITES: verify against merged code -->
## Sprites

The helicopter, vehicles, people, shots, and explosions are hardware sprites, and each gets a depth from the game object it belongs to.

- **One depth for each part of an object,** never for each hardware sprite, so an object never splits.
- **The depth comes from the ground point under it.** Height is already part of where a sprite is drawn, so the helicopter has the same depth as its shadow and floats above it.
- **In front of a nearer building,** where a sprite wins by priority over a building pixel that is nearer than its own depth, the whole part takes the building's depth. The helicopter never appears to sink into a tower it is flying over.
- **Screen-space objects** (Desert Strike has some) get no depth: they sit at screen depth.
- **A sprite without a tag** falls back to the ground depth of its bottom row, so it looks painted on the ground.
- Tags are switched on only while stereo is on. They must not survive into a different moment: a state load or a rewind step must not show a frame of sprites at another moment's depth.

### Tags and patches

`src/runtime/sprtag.c` records, for each entry of the sprite table, the object, the part, the ground point, the height, and two flags (shadow, screen space). Read-only patches in each game's `hints.json` call it where the game emits a sprite:

| Game | Address | Patch |
|---|---|---|
| Desert Strike | `00BFD0` | `spr_tag_direct(0, ...)` |
| Jungle Strike | `042EE4` | `spr_tag_direct(1, ...)` |
| Urban Strike | `00D188`, `00D222` | `spr_tag_buffered(...)` |
| Urban Strike | `00752A` | `spr_tag_commit()` |

Desert and Jungle Strike write the sprite table straight to the VDP. Urban Strike builds it in RAM and copies it during vblank, so its tags wait for that copy. A tag is used only if the table entry in video memory still has the same y, size, tile, and x as when the tag was made.

## How it works

**One depth rule.** The view is a fixed, tilted look at flat ground, so depth grows evenly from the bottom of the picture to the top. A pixel on screen row `y` that belongs to something `z` pixels above the ground has the disparity of ground row `y + z`. A wall therefore has one depth over its height, and a level roof recedes like the ground. Rows are clamped to -64 to 303, so a tall building whose foot is far below the screen does not jump out at the edge. A positive disparity means behind the screen; the left eye gets `-(d / 2)` and the right eye `d - d / 2`.

**Building heights.** Each map object has a depth byte map, the one the game uses to decide what hides what. `strike_ws_heights` (`games/strike_world.c`) turns it into a height and a slope (wall or level) for every cell of the building layer, column by column, and caches the result for each object. Where a map ends before a tall, solid wall does (Urban Strike's black tower), the wall goes on as in the nearest column that has data. If a frame finds the game's object list cut short, heights are held from the frame before, for two frames at most. A destroyed building loses its depth map, so its rubble lies flat.

**Composition.** The renderer (`src/hw/vdp_stereo.inc`) shifts each of the three layers (sprites, plane A, plane B) line by line for each eye, then combines them in the game's own priority order. Disparity never decides what covers what. Plane B is the ground, plane A holds the buildings, and the Window plane stays at screen depth. The shifting is done in sub-pixels: four to a game pixel, which is also the HD pack's scale when a pack is active. Shadow and highlight are applied after the shift.

**Margin.** Shifting needs picture beyond both edges. Stereo adds its largest shift to the widescreen extension (rounded up to a multiple of 8), renders that wider picture, and crops it back. With widescreen off, the game therefore runs with a few extra columns while stereo is on.

**Two halves.** `src/host/stereo.c` holds the disparity tables and the two eye pictures, gives each half of the window its eye, and copies an overlay sheet (HUD, menus, and the rest) onto both.

## Files

| File | What |
|---|---|
| `src/stereo/stereo_depth.{c,h}` | Depth model: disparity by row, margin, seam closing. |
| `src/stereo/stereo_warp.{c,h}` | Where each source pixel lands in one eye. |
| `src/hw/vdp_stereo.inc` | Composition, included by `vdp_render.c`. |
| `src/host/stereo.{c,h}` | Settings to tables, eye pictures, window halves, mouse. |
| `src/runtime/sprtag.{c,h}` | Sprite tags. |
| `games/strike_world.c` | Building heights. |
| `tests/stereo/` | Tests that need no ROMs, generated code, or SDL. |
| `tools/stereo_*.py` | Checks that need ROMs. |

## Checking it

The tests without ROMs (CI runs these, `.github/workflows/stereo-tests.yml`):

```sh
cmake -S tests/stereo -B build-stereo-tests -DCMAKE_BUILD_TYPE=Debug
cmake --build build-stereo-tests
ctest --test-dir build-stereo-tests --output-on-failure --no-tests=error
```

The checks with ROMs need a built game. `stereo_check.py` and `stereo_window_check.py` also need Pillow.

**Eye pictures.** `--shot-every K DIR` saves `frame_N.bmp` and, on the playfield, `frame_N_L.bmp` and `frame_N_R.bmp` (the true left and right, whatever Swap Eyes says). Use a private settings folder, and put `stereo = 1` in its `DesertStrikeHD/DesertStrikeHD/settings.ini`.

```sh
mkdir -p check/DesertStrikeHD/DesertStrikeHD check/shots check/dumps
echo "stereo = 1" > check/DesertStrikeHD/DesertStrikeHD/settings.ini
XDG_DATA_HOME="$PWD/check" SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
  DS_ST_HEIGHTS=check/dumps DS_ST_HEIGHTS_EVERY=30 DS_SPRTAG=1 DS_SPRTAG_LOG=check/sprites.log \
  ./build/StrikeCollectionHD rom/desert_strike.bin --frames 960 \
  --inputs harness/inputs_gameplay.txt --shot-every 30 check/shots
python3 -I tools/stereo_check.py check/shots --scale 4 --range 19 --converge 0 \
  --heights check/dumps --sprites check/sprites.log
```

`--range` is the bottom to top disparity in sub-pixels: 19 is the value for 4:3 at depth 50. `--expect-flat` checks a folder that should have no depth.

**Heights.** `tools/stereo_heights_check.py rom/desert_strike.bin inputs.txt` flies a scripted input file and compares the heights with the game's own tables. `--widescreen 4` checks 32:9, and `--destroy` checks that a destroyed building loses its height. A review noted that one Urban Strike campaign 6 sweep fails it, for a reason not yet traced.

**Sprite tags.** `tools/stereo_tags_check.py LOG` reads a `DS_SPRTAG_LOG` made with `DS_SPRTAG=1` (by the game, or by `ds_test`, which needs `-DDS_BUILD_TESTS=ON`). `tools/make_inputs.py` makes inputs that fly around.

**Window.** `tools/stereo_window_check.py` checks a `--screen-shot` of the split window: the picture in each half and the overlays in both.

`tools/lockstep_suite.sh build` checks that the recompiled games, with their patches, still match the reference emulator.
