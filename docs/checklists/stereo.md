# Stereo 3D hardware checklist

For XR glasses (or a 3D display) that take a side by side picture, on a laptop running Gentoo with OpenRC and MATE on Xorg (not Wayland). One checklist for the whole feature: ground, buildings, and sprites. None of it has been tried on real glasses before. Background: `docs/17-stereo.md`.

Write what you saw on each **Result** line. All commands run in a terminal, from the repository folder unless a step says otherwise.

**Menu:** **Esc** opens it in game (gamepad: Back / View). **F11** switches between window and fullscreen. **F5** / **F7** quick save and load. Hold **Backspace** to rewind. **Enter** is the game's pause and map.

## 1. Build

**1.1** Install the tools (as root):

```sh
emerge --ask --noreplace dev-vcs/git dev-build/cmake dev-build/ninja media-libs/libsdl3 x11-apps/xrandr
```

Expected: all are installed.

Result:

**1.2** Clone the fork:

```sh
git clone https://github.com/SDNick484/StrikeHDCollection
cd StrikeHDCollection
```

Expected: `docs/17-stereo.md` exists.

Result:

**1.3** Get `rom/` and `generated/`, one of two ways. No game data is in the repository.

**A. Copy them** from a machine that already built them: put both folders in the repository folder. That machine must have generated them from the same version of the fork, because the sprite patches are part of the generated code.

**B. Generate them.** Put your own ROM dumps in `rom/` as `desert_strike.bin`, `jungle_strike.bin`, and `urban_strike.bin`. The tools need Capstone's Python bindings and Pillow. Gentoo may not have a packaged Capstone Python module in a stable version, so use a virtual environment:

```sh
python3 -m venv .venv
. .venv/bin/activate
python -m pip install --upgrade pip
python -m pip install capstone pillow
```

```sh
python tools/trace.py --game desert
python tools/recomp.py --game desert
python tools/trace.py --game jungle
python tools/recomp.py --game jungle
python tools/trace.py --game urban
python tools/recomp.py --game urban
```

Then check, either way:

```sh
grep -l spr_tag generated/*/recomp_*.c
```

Expected: at least one file from each of `desert`, `jungle`, and `urban`.

Result:

**1.4** Configure and build with the system SDL3:

```sh
cmake -S . -B build -G Ninja -DDS_SYSTEM_SDL=ON -DDS_BUILD_TESTS=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

Expected: `build/StrikeCollectionHD` and `build/hdpack_xbrz`.

Result:

**1.5** Start it: `./build/StrikeCollectionHD`

Expected: the game picker offers all three games (the ROMs in `rom/` are found). It starts in a window.

Result:

## 2. The glasses

**2.1** Connect the glasses and switch them to side by side mode. How to do that depends on the glasses (a button, or their menu). Then:

```sh
xrandr --query
```

Expected: the glasses' output is connected and reports `3840x1080` as its current mode (marked `*`). If it is offered but not current, `xrandr --output OUTPUT --mode 3840x1080`, with `OUTPUT` replaced by the name `xrandr` shows.

Result:

**2.2** Get the game onto that output. Either drag the window there, or make it the only screen:

```sh
xrandr --output OUTPUT --primary --mode 3840x1080 --output PANEL --off
```

(`PANEL` is the laptop's own screen; `xrandr --output PANEL --auto` brings it back.) In the game: Settings → **Display** → **Window Mode** → **Borderless Fullscreen**, or press **F11**.

Expected: the window covers the whole 3840x1080 output.

Result:

## 3. Turn it on

**3.1** Settings → **Picture** → **Widescreen** → **16:9**. Then Settings → **3D** → **Stereo 3D** → **Side by Side**.

Expected: the menu appears once in each half.

Result:

**3.2** Start a Desert Strike mission and fly. Look at the glasses.

Expected: each half fills one eye and is not squeezed (circles stay round, and nothing is half as wide as it should be). The two pictures fuse into one.

Result:

**3.3** Which way does depth run? Close one eye, then the other, if it is hard to tell.

Expected: the top of the battlefield recedes into the screen. If it comes forward instead, set Settings → **3D** → **3D Swap Eyes** → **On**, and record that here.

Result:

## 4. Comfort

**4.1** Settings → **3D** → **3D Depth**: try 25, 50, 75, and 100. Fly for a few minutes at each. The picture behind the menu updates as you change it.

Expected: more depth at each step. 50 is the default, and 100 is twice that. Stop if your eyes strain, and record the highest comfortable value. Compare 100 against 50 in particular.

Result:

**4.2** With depth at your comfortable value, set **3D Convergence** to 0, 50, and 100.

Expected: at 0 the bottom of the battlefield is at screen depth and the rest is behind. At 50 the middle is at screen depth. At 100 the top is at screen depth and the rest comes out toward you.

Result:

**4.3** At 50 and 100, look at the status HUD, the minimap, and the menu against the ground around them.

Expected: all three stay at screen depth, so ground that comes out can look nearer than the panel drawn over it. Record whether that is uncomfortable, and which convergence value you prefer.

Result:

**4.4** Look at the see-through parts of the HUD and minimap panels while flying.

Expected: some shimmer is possible, because the ground behind them differs between the eyes. Record whether it bothers you.

Result:

## 5. Buildings

**5.1** Fly to buildings and scroll past them.

Expected: buildings stand up from the ground, walls upright and roofs level.

Result:

**5.2** Look along walls.

Expected: no thin ground-coloured lines through them (narrow seams are closed).

Result:

**5.3** Scroll back and forth past buildings for a while, including ones at the screen's edges.

Expected: no building drops flat for a frame, and a half-visible building has the same depth as a whole one.

Result:

**5.4** Destroy a building.

Expected: the rubble lies flat.

Result:

**5.5** Urban Strike: open the menu → **Cheats** → **Campaign** → **6**, then **Start Campaign** and press **Enter** through the title. Look at the tall towers. **God Mode** on the same page helps. Repeat with campaign **7**.

Expected: towers stand in one piece, including the black tower. Known to lie flat: the end of a low wing in campaign 7, and the outer columns of a pyramid tower in campaign 4.

Result:

## 6. Sprites

**6.1** Hover, and compare the helicopter with its shadow.

Expected: the helicopter floats above its shadow, both at the same depth. Rotor and body never split.

Result:

**6.2** Fly over a building taller than the helicopter's height.

Expected: the helicopter is in front of the building, never cut into it.

Result:

**6.3** Cross the edge of a tall building slowly, then hover with the helicopter partly over it.

Expected: the helicopter stays in one piece. Its depth may step in one frame as its body starts or stops covering the building (the shadow keeps its own depth). Record whether it keeps shivering.

Result:

**6.4** Fire all three weapons, watch explosions, pick up a person or a crate with the hoist, and watch a vehicle driving right beside a tall building.

Expected: shots and explosions are in one piece at sensible depths. The hoist and a moving vehicle beside a tall building were never seen in test runs, so record what they look like. A vehicle may step in depth as it starts or stops covering the building.

Result:

**6.5** Press **F5** in flight, fly on, press **F7**. Watch the moment of the load.

Expected: sprites may be painted on the ground for one picture (a few at a busy moment), then are back at their depths. Save files work as before.

Result:

**6.6** Hold **Backspace** to rewind for a few seconds (Settings → **System** → **Rewind** is on).

Expected: no one-frame jump of sprites during the rewind or when it ends.

Result:

**6.7** In flight, press **Esc**, set **Stereo 3D** to **Off**, and resume. Fly, press **Esc**, set it to **Side by Side**, look behind the menu, then resume.

Expected: behind the menu the ground and buildings have depth, but sprites are painted on the ground (the helicopter can lean). They get their depths as soon as the game resumes.

Result:

## 7. Flat screens and overlays

**7.1** Read the HUD, the minimap, an in-game message, and the menu.

Expected: each is single and sharp (not doubled), at screen depth. A helicopter or other object drawn over an in-game message bar can come to screen depth while it is there.

Result:

**7.2** Press **Enter** for the pause map, then watch a briefing or a cutscene.

Expected: both are flat, the same in each eye.

Result:

**7.3** Watch the change from the playfield to the pause map and back, a few times.

Expected: depth goes and comes back. Record whether the jump is unpleasant.

Result:

**7.4** Move the mouse in each half, click a menu item from each half, then leave the mouse still.

Expected: clicks work in either half. The pointer is seen by one eye only, and hides after it has rested for 1.5 seconds.

Result:

**7.5** Settings → **Picture** → **CRT** → **TV (composite)**, with Stereo 3D on. Set it back to Off afterwards.

Expected: a message "The CRT picture is off while Stereo 3D is on", and no CRT effect.

Result:

## 8. Speed and widths

**8.1** Settings → **Display** → **Show FPS** → **On**. Fly at 16:9.

Expected: the line reads `opengl  Game N  Display N`, with Game about 60 and Display holding at the output's refresh rate.

Result:

**8.2** Set Widescreen to **32:9** and fly. Then set it back to 16:9.

Expected: the frame rate holds. Each eye's picture is a very wide strip, slightly narrower than 32:9 without stereo.

Result:

**8.3** Optional. Settings → **System** → **Build HD Pack** (a few minutes; the game restarts), then fly in stereo. Building a pack with stereo on has never been tried, so record anything odd.

Expected: the progress screen shows in both halves, and the HD art appears with the same depth as before. Show FPS still holds.

Result:

## 9. The other games

**9.1** Repeat 5.1 and 6.1 to 6.3 in Jungle Strike (menu → **Switch Game**).

Expected: the same. Trees, signs, gate posts, and one pylon column lie flat.

Result:

**9.2** Repeat 5.1 and 6.1 to 6.3 in Urban Strike.

Expected: the same.

Result:

## What to send back

- The **Result** lines, with anything that looked wrong.
- Your preferred **3D Depth** and **3D Convergence**, and whether you needed **3D Swap Eyes**.
- The make of the glasses, and the `xrandr --query` lines for their output.
- The Show FPS line at 16:9 and at 32:9. For render time, run `DS_PROFILE=1 ./build/StrikeCollectionHD`, fly, quit, and copy the `render: N ms/frame` line.
- For a visual fault: the game, the campaign, the Widescreen setting, and a photo or a save state made at that spot (**F5**).

## Optional: Steam Deck in Game Mode (untried)

Nothing here has been tried. Build or copy the game on the Deck, add `build/StrikeCollectionHD` as a non-Steam game, switch the glasses to side by side mode, set the game's resolution so that it can use 3840x1080, and run it fullscreen with Stereo 3D on.

Expected: unknown. A fullscreen 3840x1080 window is expected to work, but record what happens.

Result:
