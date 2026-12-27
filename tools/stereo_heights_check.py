#!/usr/bin/env python3
"""Check the heights of the buildings layer (games/strike_world.c,
strike_ws_heights) on a scripted flight.

usage: stereo_heights_check.py [options] rom inputs.txt

Runs the game headless with DS_ST_HEIGHTS set, which makes it write one file
for each playfield frame, and checks in every file that:
  - the base line under each cell equals the game's own table ([$FF0004]),
    for the cells of the plane window the game has finished drawing (an object
    the game has not drawn into the plane yet is counted, not compared: this
    happens in Desert Strike's first playfield frame, for example. It has to
    stay a small share, and to end within a second);
  - only cells with pixels have a height, never a negative one, and never one
    of MAX_HEIGHT or more;
  - a wall falls by exactly one for each pixel row, also from one wall cell to
    the next with the same base line, and an aerial meets the top cell of its
    building in the same way;
  - the heights equal the rule worked out again here, for objects of which
    every cell was seen, at once or in several frames;
  - an object keeps its heights while it is partly off screen (as long as the
    patterns it is drawn with stay the same: when it first comes into view the
    game can still be loading them);
  - the cached heights equal freshly computed ones;
  - in the rare frame that finds the game's object list cut short, the heights
    kept from the frame before are marked as such, none for more than
    HOLD_FRAMES frames. The game's base lines without an object are
    then counted, not compared, and have to stay a tiny share. With every
    frame checked, a kept height equals the one of the frame before, in a cell
    that is drawn the same.
With --destroy it then plays the same flight again and, when a building stands
on screen, writes into its object what the game writes when it is destroyed
(the rubble's block, no height). Its heights must be gone from the next frame.
Only the Python standard library is needed. Nothing is written outside a
temporary folder (--keep DIR keeps the dumps).
"""
import argparse
import array
import collections
import glob
import os
import struct
import subprocess
import sys
import tempfile

HEAD = struct.Struct("<4s15i")
OBJ = struct.Struct("<10iI")
NO_BASE = -32768
MAX_HEIGHT = 256          # a height this large is a depth byte that wrapped
NOT_DRAWN_SHARE = 0.02    # of the base lines set, for a whole run
NOT_DRAWN_FRAMES = 60     # for one object, without a break
HOLD_FRAMES = 2           # as in games/strike_world.c
WALL_MIN = 32             # the same
SOLID = 2                 # in Dump.opaque: no pixel of the pattern is transparent
SHORT_SHARE = 0.002       # of the base lines set, for a whole run

Object = collections.namedtuple("Object", "a blk tm dm x0 y0 x1 y1 base_y flags pixels")


class Dump:
    """One frame's file, as heights_dump() in games/strike_world.c writes it."""

    def __init__(self, path):
        with open(path, "rb") as f:
            data = f.read()
        head = HEAD.unpack_from(data)
        if head[0] != b"SHT5":
            raise ValueError(f"{path}: not a heights dump")
        (self.frame, self.desert, self.w, self.h, self.cx0, self.cy0, self.ox, self.oy,
         self.wy0, self.wx0, self.wy1, self.wx1, nobj, self.stale, self.cut) = head[1:]
        at = HEAD.size
        self.objects = [Object(*OBJ.unpack_from(data, at + i * OBJ.size)) for i in range(nobj)]
        at += nobj * OBJ.size
        n = self.w * self.h

        def take(code, count):
            nonlocal at
            v = array.array(code)
            size = v.itemsize * count
            v.frombytes(data[at:at + size])
            if sys.byteorder == "big":
                v.byteswap()
            at += size
            return v

        self.cells = take("H", n)         # the plane's cells as drawn (name-table entries), 0xFFFF = none
        self.tile = take("H", n)          # pattern the object has in the cell
        self.z = take("h", n)
        self.base = take("h", n)          # base line the heights were made from, NO_BASE = nothing stands
        self.owner = take("h", n)         # index into objects, -1 = none
        self.slope = take("B", n)
        self.opaque = take("B", n)
        self.held = take("B", n)          # for how many frames z and slope have been kept, 0 = they are of this one
        self.table = take("h", 64 * 64)   # the game's own base lines, 0 = none
        self.shape = take("B", 8 * n)     # which pixels the plane's cells have: a byte for each row, bit 7 on the left
        if at != len(data):
            raise ValueError(f"{path}: {len(data)} bytes, expected {at}")


def stands(y0, base, opaque):
    """Top edge, front, and back edge of one column; None = the depth map has nothing there."""
    solid = [j for j in range(len(base)) if base[j] != NO_BASE and opaque[j]]
    if not solid:
        return None
    top, b = (y0 + solid[0]) * 8, base[solid[0]]
    return top, (y0 + solid[-1]) * 8 + 8, b - 256 if b - top >= 256 else b


def goes_on(y0, opaque, side):
    """Is this column, which the depth map leaves out, more of the wall beside it?"""
    drawn = [j for j, v in enumerate(opaque) if v]
    top, front, back = side
    return (len([j for j in drawn if opaque[j] == SOLID]) * 2 >= len(drawn) > 0
            and min(front - (y0 + drawn[0]) * 8, back - top) >= WALL_MIN)


def rule(y0, base, opaque, i):
    """Heights and slopes of column i of an object, top to bottom. y0 is the
    object's first cell row; base and opaque have a list for each column."""
    rows = range(len(base[i]))
    side, lines = stands(y0, base[i], opaque[i]), base[i]
    if side is None:
        known = [k for k in range(len(base)) if stands(y0, base[k], opaque[k])]
        if not known:
            return [(0, 0) for _ in rows]
        near = min(known, key=lambda k: (abs(k - i), k))
        side, lines = stands(y0, base[near], opaque[near]), base[near]
        if not goes_on(y0, opaque[i], side):
            return [(0, 0) for _ in rows]
    top, front, bl = side
    height = max(0, bl - top)
    out = []
    for j in rows:
        y, b = (y0 + j) * 8, lines[j]
        if b != NO_BASE and b - top >= 256:
            b -= 256
        contact = max(front, bl if b == NO_BASE else b)
        if y >= front or not opaque[i][j]:
            out.append((0, 0))
        elif y < top:
            out.append((bl - y, 1) if bl - y >= 8 else (max(0, bl - (y + 4)), 0))
        elif contact - y <= height:
            out.append((contact - y, 1))
        else:
            out.append((height, 0))
    return out


class Checker:
    def __init__(self):
        self.count = collections.Counter()
        self.errors = collections.Counter()
        self.shown = collections.Counter()
        self.cells = {}                   # object state -> {cell: (z, slope)}
        self.data = {}                    # object state -> {cell: (base line, opaque)}
        self.full, self.partial = set(), set()
        self.maps = collections.defaultdict(set)
        self.patterns = collections.defaultdict(set)
        self.waiting = {}                 # object not drawn yet -> frame since when
        self.last = None                  # the dump before

    def fail(self, kind, text):
        self.errors[kind] += 1
        if self.shown[kind] < 5:
            self.shown[kind] += 1
            print(f"  {kind}: {text}")

    def frame(self, d):
        self.count["frames"] += 1
        if d.stale:
            self.fail("cache", f"frame {d.frame}: {d.stale} cells differ from fresh heights")
        self.kept(d)
        self.table(d)
        self.pixels(d)
        self.aerials(d)
        self.objects(d)
        self.last = d

    def kept(self, d):
        """The heights that are not of this frame."""
        held = [k for k in range(d.w * d.h) if d.held[k]]
        self.count["frames with a short object list"] += d.cut
        self.count["cells that kept their height"] += len(held)
        if held and not d.cut:
            self.fail("kept", f"frame {d.frame}: {len(held)} cells kept, but the object list is whole")
        if held and max(d.held) > HOLD_FRAMES:
            self.fail("kept", f"frame {d.frame}: a height kept for {max(d.held)} frames")
        p = self.last
        if not p or p.frame + 1 != d.frame:
            return
        for k in held:
            i, j = d.cx0 + k % d.w - p.cx0, d.cy0 + k // d.w - p.cy0
            q = j * p.w + i
            if not (0 <= i < p.w and 0 <= j < p.h) or \
                    (p.cells[q], p.z[q], p.slope[q], p.held[q] + 1) != (d.cells[k], d.z[k], d.slope[k], d.held[k]):
                self.fail("kept", f"frame {d.frame} cell {d.cx0 + k % d.w},{d.cy0 + k // d.w}: "
                                  f"kept {d.z[k]}, which the frame before does not have there")

    def table(self, d):
        bad = collections.defaultdict(list)
        other = set()                     # objects for which the game has a different line, not none
        drawn = set()                     # objects with at least one of their patterns in the plane
        for j in range(max(0, d.wy0 - d.cy0), min(d.h, d.wy1 - d.cy0)):
            row = ((d.cy0 + j) & 63) << 6
            for i in range(max(0, d.wx0 - d.cx0), min(d.w, d.wx1 - d.cx0)):
                k = j * d.w + i
                b, n = d.base[k], d.owner[k]
                if n >= 0 and d.opaque[k] and d.cells[k] & 0x7FF == d.tile[k]:
                    drawn.add(n)
                game = d.table[row | ((d.cx0 + i) & 63)]
                self.count["base lines"] += 1
                self.count["base lines set"] += game != 0
                if game != (0 if b == NO_BASE else b):
                    if d.cut and game:   # its object can be one of those the walk did not find
                        self.count["base lines without their object"] += 1
                        self.count["of them with pixels, height not kept"] += not d.held[k] and any(d.shape[k * 8:k * 8 + 8])
                        continue
                    if game:
                        other.add(n)
                    bad[n].append(f"frame {d.frame} cell {d.cx0 + i},{d.cy0 + j}: used {b}, the game has {game}")
        since, self.waiting = self.waiting, {}
        for n, texts in bad.items():
            if n >= 0 and n not in drawn and n not in other:
                self.count["base lines of objects not drawn yet"] += len(texts)
                a = d.objects[n].a
                self.waiting[a] = since.get(a, d.frame)
                if d.frame - self.waiting[a] > NOT_DRAWN_FRAMES:
                    self.fail("not drawn", f"frame {d.frame}: object {a:06X} is still not drawn since frame {self.waiting[a]}")
                continue
            for t in texts:
                self.fail("base line", t)

    def pixels(self, d):
        # the columns of objects with a ground line of their own in view
        own = {(d.owner[k], k % d.w) for k in range(d.w * d.h) if d.base[k] != NO_BASE and d.opaque[k]}
        for k in range(d.w * d.h):
            z, s = d.z[k], d.slope[k]
            if (not z and not s) or d.held[k]:
                continue
            self.count["wall cells" if s else "level cells"] += 1
            where = f"frame {d.frame} cell {d.cx0 + k % d.w},{d.cy0 + k // d.w}"
            if d.owner[k] < 0:
                self.fail("no object", f"{where}: height {z} where nothing stands")
            if not d.opaque[k]:
                self.fail("no pixels", f"{where}: height {z} in an empty cell")
            else:
                self.count["max height, with pixels"] = max(self.count["max height, with pixels"], z)
                if z >= MAX_HEIGHT:
                    self.fail("too high", f"{where}: height {z}")
            if z - 7 * s < 0:
                self.fail("negative", f"{where}: z {z} slope {s}")
            below = k + d.w
            if s and below < d.w * d.h and d.slope[below] and not d.held[below] and d.owner[below] == d.owner[k]:
                if d.base[k] == d.base[below] == NO_BASE and (d.owner[k], k % d.w) not in own:
                    # The column beside it lends its ground lines, and those can be of two walls. It need
                    # not be in view; rules() checks such columns, for objects that were seen whole.
                    self.count["wall joints left out, no ground line in view"] += 1
                    continue
                same = d.base[below] == d.base[k]     # else two walls, one behind the other
                self.count["wall joints" if same else "wall joints between two walls"] += 1
                if same and d.z[below] != z - 8:
                    self.fail("wall", f"{where}: a wall goes from {z} to {d.z[below]} in 8 rows")

    def aerials(self, d):
        """The cells with pixels above the topmost standing cell of a column."""
        for i in range(d.w):
            for j in range(d.h - 1):
                k = j * d.w + i
                n, below = d.owner[k], k + d.w
                if n < 0 or not d.opaque[k] or d.base[k] != NO_BASE or d.held[k] or d.held[below]:
                    continue
                y0 = d.objects[n].y0 - d.cy0
                above = range(y0 * d.w + i, k, d.w) if y0 >= 0 else None
                if above is None or any(d.owner[q] != n or (d.opaque[q] and d.base[q] != NO_BASE) for q in above):
                    continue              # its top is not in view, or this is a hole in a wall
                if d.owner[below] != n or not d.opaque[below] or d.base[below] == NO_BASE:
                    continue              # another aerial cell below is a wall joint
                if not d.z[k] and not d.z[below]:
                    continue
                self.count["aerial joints"] += 1
                if (d.slope[k] and d.z[below] != d.z[k] - 8) or (not d.slope[k] and d.z[k] >= 8):
                    self.fail("aerial", f"frame {d.frame} cell {d.cx0 + i},{d.cy0 + j}: {d.z[k]} (slope {d.slope[k]}) "
                                        f"above {d.z[below]}")

    def objects(self, d):
        cells = [[] for _ in d.objects]
        for k, n in enumerate(d.owner):
            if n >= 0 and not d.held[k]:
                cells[n].append(k)
        for o, own in zip(d.objects, cells):
            if not own:
                continue
            self.maps[o.a, o.base_y].add(o.tm)
            self.patterns[o._replace(pixels=0, flags=0)].add(o.pixels)
            inside = (o.x0 >= d.cx0 and o.x1 <= d.cx0 + d.w and o.y0 >= d.cy0 and o.y1 <= d.cy0 + d.h)
            state = o._replace(flags=0)
            (self.full if inside else self.partial).add(state)
            known, data = self.cells.setdefault(state, {}), self.data.setdefault(state, {})
            for k in own:
                at = (d.cx0 + k % d.w - o.x0, d.cy0 + k // d.w - o.y0)
                have = (d.z[k], d.slope[k])
                data[at] = (d.base[k], d.opaque[k])
                if known.setdefault(at, have) != have:
                    self.fail("changed", f"frame {d.frame} object {o.a:06X} cell {at}: {known[at]} became {have}")
                self.count["object cells"] += 1
                self.count["object cells, partly off screen"] += not inside

    def rules(self):
        """Work out again every object that has been seen whole, piece by piece."""
        for o, data in self.data.items():
            w, h = o.x1 - o.x0, o.y1 - o.y0
            if len(data) != w * h:
                continue
            self.count["objects worked out again"] += 1
            base, opaque = ([[data[i, j][n] for j in range(h)] for i in range(w)] for n in (0, 1))
            for i in range(w):
                want = rule(o.y0, base, opaque, i)
                if want != [(0, 0)] * h and not stands(o.y0, base[i], opaque[i]):
                    self.count["columns beyond the depth map that stand"] += 1
                for j in range(h):
                    if want[j] != self.cells[o][i, j]:
                        self.fail("rule", f"object {o.a:06X} tile map {o.tm:06X} cell {(i, j)}: "
                                          f"{self.cells[o][i, j]}, expected {want[j]}")

    def report(self, min_frames):
        self.rules()
        c = self.count
        both = self.full & self.partial
        for name in ("frames", "base lines", "base lines set", "level cells", "wall cells", "wall joints",
                     "wall joints between two walls", "wall joints left out, no ground line in view", "aerial joints",
                     "max height, with pixels", "base lines of objects not drawn yet",
                     "object cells", "object cells, partly off screen", "objects worked out again", "columns beyond the depth map that stand",
                     "frames with a short object list", "cells that kept their height", "base lines without their object",
                     "of them with pixels, height not kept"):
            print(f"  {name}: {c[name]}")
        print(f"  object states: {len(self.cells)}, seen both whole and partly off screen: {len(both)}")
        print(f"  objects whose tile map changed: {sum(len(v) > 1 for v in self.maps.values())}")
        print(f"  objects whose patterns changed (still loading): {sum(len(v) > 1 for v in self.patterns.values())}")
        # a run that shows nothing proves nothing
        if c["frames"] < min_frames:
            self.fail("coverage", f"{c['frames']} playfield frames, wanted {min_frames}")
        for name in ("base lines set", "level cells", "wall cells", "objects worked out again"):
            if not c[name]:
                self.fail("coverage", f"no {name}")
        if c["base lines of objects not drawn yet"] > NOT_DRAWN_SHARE * c["base lines set"]:
            self.fail("not drawn", f"{c['base lines of objects not drawn yet']} base lines left out, "
                                   f"of {c['base lines set']} set")
        if c["base lines without their object"] > SHORT_SHARE * c["base lines set"]:
            self.fail("short list", f"{c['base lines without their object']} base lines left out, "
                                    f"of {c['base lines set']} set")
        if not both:
            self.fail("coverage", "no object was seen both whole and partly off screen")
        if self.errors:
            print("FAIL: " + ", ".join(f"{k} {n}" for k, n in sorted(self.errors.items())))
            return 1
        print("PASS")
        return 0


def rubble(rom, d, o):
    """The block 16 bytes before the object's own, where the game keeps the
    rubble of a building that can be destroyed; None if there is none, or if
    it is not completely in view in frame d."""
    if o.blk < 16 or o.blk > len(rom):
        return None
    tm, y0, x0, y1, x1 = struct.unpack_from(">I4h", rom, o.blk - 16)
    in_view = x0 >= d.cx0 and x1 <= d.cx0 + d.w and y0 >= d.cy0 and y1 <= d.cy0 + d.h
    ok = 0 < tm < len(rom) and tm != o.tm and x0 < x1 and y0 < y1
    return o.blk - 16 if ok and x0 < o.x1 and x1 > o.x0 and y0 < o.y1 and y1 > o.y0 and in_view else None


def destroy(a, files, folder):
    """The --destroy test. files: the dumps of the flight that was just checked."""
    with open(a.rom, "rb") as f:
        rom = f.read()
    seen = collections.Counter()
    picks = {}
    for path in files:
        d = Dump(path)
        tall = {n for n, z in zip(d.owner, d.z) if n >= 0 and z >= 16}
        for n in tall:
            o = d.objects[n]
            seen[o.a] += 1
            block = rubble(rom, d, o)
            if seen[o.a] >= 10 and block:                 # it has been cached for a while
                picks.setdefault(o.a, (d.frame, o, d.desert, block))
        if len(picks) >= 4:
            break
    for i, pick in enumerate(picks.values()):
        bad = destroy_one(a, os.path.join(folder, str(i)), *pick)
        if bad is not None:
            return bad
    print("FAIL: destroy: no building with rubble was on screen for long enough")
    return 1


def destroy_one(a, folder, frame, o, desert, new):
    """0 = its heights are gone, 1 = they are not, None = its rubble did not
    show (the patterns of the rubble need not be loaded)."""
    flag, height = (0x02, 0x1C) if desert else (0x20, 0x16)
    pokes = [(o.a + 8, new >> 16), (o.a + 10, new & 0xFFFF), (o.a + 0x18, o.flags | flag), (o.a + height, 0)]
    args = [x for at, v in pokes for x in ("--poke", f"{frame}:{at:X}:{v:X}")]
    before = after = left = stale = 0
    maps = set()
    for path in run_game(a, folder, args, frame + 60):
        d = Dump(path)
        stale += d.stale
        for k, n in enumerate(d.owner):
            if n < 0 or d.objects[n].a != o.a:
                continue
            if d.frame < frame:
                before += d.z[k] > 0
            elif d.frame > frame + 1:
                after += 1
                left += d.z[k] != 0 or d.slope[k] != 0
                maps.add(d.objects[n].tm)
    if not after:
        return None
    print(f"destroy: object {o.a:06X} at frame {frame}: {before} cells with height before, then {after} cells of rubble, "
          f"{left} of them with height; tile map {o.tm:06X} became {', '.join(f'{m:06X}' for m in maps)}")
    if not before or left or stale or o.tm in maps:
        print("FAIL: destroy")
        return 1
    print("PASS")
    return 0


def run_game(a, folder, args=(), frames=None):
    """Play the flight and return the dumps' paths, in order."""
    home = os.path.join(folder, "home")
    dumps = os.path.join(folder, "dumps")
    conf = os.path.join(home, "DesertStrikeHD", "DesertStrikeHD")
    os.makedirs(conf)
    os.makedirs(dumps)
    with open(os.path.join(conf, "settings.ini"), "w") as f:
        f.write(f"widescreen = {a.widescreen}\nrewind = 1\n")
    env = dict(os.environ, XDG_DATA_HOME=home, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy",
               DS_ST_HEIGHTS=dumps, DS_ST_HEIGHTS_EVERY=str(a.every))
    cmd = [os.path.join(a.build, "StrikeCollectionHD"), a.rom, "--frames", str(frames or a.frames), "--inputs", a.inputs]
    cmd += [*a.game_arg, *args]
    r = subprocess.run(cmd, env=env, timeout=a.timeout, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    if r.returncode:
        print(r.stderr.decode(errors="replace")[-2000:])
        sys.exit(f"the game ended with code {r.returncode}")
    return sorted(glob.glob(os.path.join(dumps, "heights_*.bin")))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("rom")
    p.add_argument("inputs")
    p.add_argument("--build", default="build")
    p.add_argument("--frames", type=int, default=6000, help="frames to run, menus included")
    p.add_argument("--every", type=int, default=1, help="check every Nth playfield frame")
    p.add_argument("--min-frames", type=int, default=100, help="fail with fewer checked frames than this")
    p.add_argument("--widescreen", type=int, default=0, help="the setting's value: 0 off ... 4 is 32:9")
    p.add_argument("--game-arg", action="append", default=[], help="one more argument for the game (repeatable)")
    p.add_argument("--destroy", action="store_true", help="also check that a destroyed building loses its heights")
    p.add_argument("--timeout", type=int, default=1800)
    p.add_argument("--keep", help="run in this new folder and leave the dumps there")
    a = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        folder = a.keep or tmp
        files = run_game(a, os.path.join(folder, "flight"))
        if not files:
            print("FAIL: the game wrote no heights")
            return 1
        c = Checker()
        for path in files:
            c.frame(Dump(path))
        bad = c.report(a.min_frames)
        if a.destroy:
            bad |= destroy(a, files, os.path.join(folder, "destroy"))
        return bad


if __name__ == "__main__":
    sys.exit(main())
