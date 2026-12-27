"""Check the eye pictures written by --shot-every while stereo 3D is on.

usage: python -I tools/stereo_check.py DIR --scale S --range R --converge C [--heights DUMPS [--sprites LOG]] [--delete-checked]
       python -I tools/stereo_check.py DIR --scale S --range R --converge C --sprite-depths LOG [--heights DUMPS]
       python -I tools/stereo_check.py DIR --expect-flat

DIR holds frame_NNNNNN.bmp (the ordinary frame) and, for playfield frames,
frame_NNNNNN_L.png and frame_NNNNNN_R.png. R is the disparity between the
bottom and the top line in sub-pixels, C the convergence in percent
(src/stereo/stereo_depth.h). Needs Pillow. Prints one line for each frame and
stops at the first failure.

With --delete-checked each frame's files (the BMP, the two PNGs, and the matching
heights dump if --heights was given) are removed once that frame has passed, and
the files of failing frames are left in place so they can be looked at. A frame
with a miss that the run as a whole may tolerate (--heights, --sprite-depths) is
kept until the run has passed. Frames without eye pictures are removed when the
run has passed. Frames that were not checked stay.

Without --heights every pixel of a line must have the ground's disparity, which
holds where no building is in view. DUMPS holds the heights the game wrote in
the same run (DS_ST_HEIGHTS=DUMPS in the environment, and DS_ST_HEIGHTS_EVERY=K
for --shot-every K; heights_N.bin belongs to frame_N). Then the ground is
measured beside the buildings only, and on every STEP_LINES-th line each stretch
of building pixels with one disparity must have moved by the disparity of the
ground row under it. Either can be hidden, by the player's helicopter or by a
message on the screen, so a small share may miss. With --sprites, LOG is the
sprites the game showed in the same run (DS_SPRTAG_LOG=LOG in the environment):
what a sprite can reach is then left out, and nearly every stretch must be where
it belongs.

With --sprite-depths only the sprites are checked, with a LOG of the same kind. In
every logged playfield frame that has eye pictures, each sprite in view must have a
tag. In the eye pictures each part of an object must be, in one piece, at the
disparity of the ground point in its tag, or nearer where a building is behind the
main part of the object (which takes --heights to know; src/stereo/stereo_sprites.h
says which part that is). All parts of an object but its shadow must be at the same
disparity. And the shadow of an object in the air must have
moved by as much as the object above it.
"""
import argparse
import collections
import glob
import importlib.util
import operator
import os
import re
import sys
from array import array

from PIL import Image

LINES = 224
SAMPLE = 16             # lines checked in each frame, spread from top to bottom
SEARCH = 64             # offsets tried either way, in sub-pixels (more when R is larger)
MATCH = 0.90            # share of the overlapping pixels that must be equal
BARE = array("I", bytes((255, 1, 254, 255)))[0]     # STEREO_BARE in src/host/stereo.h
STEP_LINES = 5          # buildings are measured on every such line
STRETCH = 12            # game pixels; shorter stretches of a building are not measured
TRIM = 2                # game pixels left out at a stretch's ends, where a nearer neighbour can cover it
HIT = 0.90              # share of the measured stretches that must be where they belong
HIT_BARE = 0.99         # the same with the sprites left out
MEASURED = 20           # stretches a run must measure off the ground's depth, or it proves little
ROW_MIN, ROW_MAX = -64, LINES - 1 + 80      # as in src/stereo/stereo_depth.h
SPRITE_PIXELS = 24      # a part with fewer pixels in view is not measured
SPRITE_SAMPLES = 150    # pixels compared in each part, about
DECIDED = 4             # sampled lines that must pin down one offset, or the check proves little


def fail(msg):
    print("FAIL " + msg)
    sys.exit(1)


def row_disp(rng, converge, row):
    """stereo_row_disp, from the range on."""
    last = LINES - 1
    converge = min(max(converge, 0), 100)
    row = min(max(row, ROW_MIN), ROW_MAX)
    num = rng * ((last - row) * 100 - converge * last)
    den = last * 100
    return -((-num + den // 2) // den) if num < 0 else (num + den // 2) // den


def eye_shift(d, eye):
    """stereo_eye_shift, with C's division."""
    half = int(d / 2)
    return d - half if eye == "R" else -half


class Picture:
    def __init__(self, path):
        with Image.open(path) as im:
            rgb = im.convert("RGB")
        self.w, self.h = rgb.size
        self.px = array("I", rgb.convert("RGBX").tobytes())

    def row(self, y):
        return self.px[y * self.w:(y + 1) * self.w]


def enlarge(row, k):
    out = array("I")
    for v in row:
        out.extend([v] * k)
    return out


def match(a, b, off):
    """Share of equal pixels where b[x + off] lies over a[x]."""
    n = len(a) - abs(off)
    p, q = (a[:n], b[off:]) if off >= 0 else (a[-off:], b[:n])
    return sum(map(operator.eq, p, q)) / n


def match_at(a, b, off, where):
    """The same for the positions `where` of a only."""
    hits = [a[x] == b[x + off] for x in where if 0 <= x + off < len(b)]
    return sum(hits) / len(hits) if hits else 0


def load_dumps(folder):
    """The reader of the dumps, which is part of tools/stereo_heights_check.py."""
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "stereo_heights_check.py")
    spec = importlib.util.spec_from_file_location("stereo_heights_check", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)

    def load(number):
        file = os.path.join(folder, "heights_%s.bin" % number)
        if not os.path.exists(file):
            fail("frame_%s has no heights dump" % number)
        d = mod.Dump(file)
        if d.frame != int(number):
            fail("%s is of frame %d" % (os.path.basename(file), d.frame))
        return d
    return load


def load_sprites(path):
    """Picture number -> (x, y, w, h) of its sprites, from the log of src/runtime/sprtag.c.
    The log is written at vblank, before the frame counter moves on: hence + 1."""
    out = {}
    with open(path) as f:
        for text in f:
            v = text.split()
            if v[0] == "frame":
                boxes = out[int(v[1]) + 1] = []
            else:
                boxes.append(tuple(map(int, v[2:6])))
    return out


def sprite_columns(d, line, width, args):
    """The columns of a line that a sprite can cover in one of the eyes, whatever its depth."""
    if d.frame not in args.sprites:
        fail("frame %d is not in the sprite log" % d.frame)
    far, left, out = args.range // args.scale + 2, (width - 320) // 2, set()
    for x, y, w, h in args.sprites[d.frame]:
        if y <= line < y + h:
            out.update(range(x + left - far, x + left + w + far))
    return out


def heights_of(d, line, width):
    """For each column of the picture: the height of the building pixel there, or None."""
    row = ((line + d.oy) >> 3) - d.cy0
    out = [None] * width
    for x in range(width):
        wx = x - (width - 320) // 2 + d.ox
        k = (wx >> 3) - d.cx0
        if 0 <= row < d.h and 0 <= k < d.w:
            c, y = row * d.w + k, (line + d.oy) & 7
            if d.shape[c * 8 + y] & 0x80 >> (wx & 7):
                out[x] = max(0, d.z[c] - (y if d.slope[c] else 0))
    return out


def check_buildings(d, left, right, args, count):
    """Measure the stretches of buildings on some lines of one frame."""
    scale, width = args.scale, left.w // args.scale
    for line in range(0, LINES, STEP_LINES):
        ground = row_disp(args.range, args.converge, line)
        high = heights_of(d, line, width)
        disp = [None if h is None else row_disp(args.range, args.converge, line + h) for h in high]
        a, b = left.row(line * scale), right.row(line * scale)
        covered = sprite_columns(d, line, width, args) if args.sprites else ()
        x = 0
        while x < width:
            end = x + 1
            while end < width and disp[end] == disp[x]:
                end += 1
            want, first, x = disp[x], x, end
            if want is None or end - first < STRETCH + 2 * TRIM:
                continue
            seen = [c for c in range(first + TRIM, end - TRIM) if c not in covered]
            if len(seen) < STRETCH:
                continue
            at = eye_shift(want, "L")
            where = [X for c in seen for X in range(c * scale + at, (c + 1) * scale + at) if 0 <= X < left.w]
            near = range(want - 2 * SEARCH // 3, want + 2 * SEARCH // 3 + 1)
            score = {o: match_at(a, b, o, where) for o in near}
            best = max(score.values())
            if list(score.values()).count(best) > 1:
                count["undecided"] += 1         # a plain wall
                continue
            kind = "raised" if want != ground else "level with the ground"
            count[kind] += 1
            if score[want] == best and best >= MATCH:
                count[kind + ", right"] += 1
                count["largest step"] = max(count["largest step"], ground - want)
            else:
                count["at the ground's depth"] += score.get(ground) == best
                if args.verbose:
                    print("  frame %d line %d columns %d to %d: moved by %d (%.0f%%), expected %d (%.0f%%), ground %d"
                          % (d.frame, line, first, end - 1, max(score, key=score.get), best * 100, want,
                             score[want] * 100, ground))


def tool(name):
    """Another script of this folder."""
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), name + ".py")
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def parts_of(sprites, width):
    """The pixels in view of each part: {tag: [(column, line, high priority)]}. An earlier sprite hides a later one."""
    taken, parts = set(), {}
    for s in sprites:
        if not s.vis or not s.tag:
            continue
        px = parts.setdefault(s.tag, [])
        digits = s.w // 4
        for y in range(s.h):
            bits = int(s.shape[y * digits:(y + 1) * digits], 16)
            for x in range(s.w):
                at = s.x + x + (width - 320) // 2, s.y + y
                if bits >> (s.w - 1 - x) & 1 and 0 <= at[0] < width and 0 <= at[1] < LINES and at not in taken:
                    taken.add(at)
                    px.append(at + (s.tile >> 15,))
    return parts


def piece_of(tag):
    """What has one depth: a whole object above the ground, or one part of what it has on the ground."""
    return tag.obj, tag.part if tag.shadow else None


def measure(px, left, right, plain, scale):
    """The share of a part's pixels that both eyes show at each disparity."""
    grow = left.w // plain.w
    px = px[::max(1, len(px) // SPRITE_SAMPLES)]
    want = []
    for x, line, _ in px:
        for sub in {0, scale - 1}:              # both ends, to see a shift of one sub-pixel
            X = x * scale + sub
            want.append((X, line * scale, plain.px[line * scale // grow * plain.w + X // grow]))
    score = {}
    for d in range(-SEARCH, SEARCH + 1):
        a, b = eye_shift(d, "L"), eye_shift(d, "R")
        hits = seen = 0
        for X, Y, c in want:
            if 0 <= X + a < left.w and 0 <= X + b < left.w:
                seen += 1
                hits += left.px[Y * left.w + X + a] == c and right.px[Y * left.w + X + b] == c
        score[d] = hits / seen if seen * 2 > len(want) else 0
    return score


class Cleaner:
    """--delete-checked. A frame goes as soon as it has passed; one that missed something the run
    as a whole may tolerate waits for the verdict on the run."""

    def __init__(self, args):
        self.on, self.dir, self.dumps, self.held = args.delete_checked, args.dir, args.heights, []

    def frame(self, number, missed=False):
        """Frame `number` (the digits of its name) got through its own checks."""
        if not self.on:
            return
        if missed:
            self.held.append(number)
            return
        files = [os.path.join(self.dir, "frame_%s%s" % (number, e)) for e in (".bmp", "_L.png", "_R.png")]
        if self.dumps:
            files.append(os.path.join(self.dumps, "heights_%s.bin" % number))
        for path in files:
            if os.path.exists(path):
                os.remove(path)

    def passed(self):
        """The whole run passed: the held frames and the ones without eye pictures go too."""
        if not self.on:
            return
        for number in self.held:
            self.frame(number)
        for path in glob.glob(os.path.join(self.dir, "frame_*.bmp")):
            m = re.fullmatch(r"frame_(\d+)\.bmp", os.path.basename(path))
            if m and not glob.glob(os.path.join(self.dir, "frame_%s_[LR].png" % m[1])):
                self.frame(m[1])


def misses(count):
    """How much has been counted as not where it belongs."""
    return (count["ground lines missed"] + sum(count[k] - count[k + ", right"] for k in ("raised", "level with the ground"))
            + count["parts"] - count["right"] + count["whole"] - count["whole, one depth"]
            + 2 * count["pairs"] - count["pairs, equal"] - count["pairs, body higher"])


def check_sprite_depths(args, lefts, load, cleaner):
    """Compare the sprites in the eye pictures with the tags the game's sprites had."""
    scale, count = args.scale, collections.Counter()
    shots = {int(os.path.basename(p)[len("frame_"):-len("_L.png")]): p[:-len("_L.png")] for p in lefts}
    # The log is written before the frame counter moves on. The hidden frames in which the host takes
    # the picture of the minimap are in it too; the frames of the same numbers after them are shown.
    logged = {f[0] + 1: f[4] for f in tool("stereo_tags_check").frames(args.sprite_depths) if f[0] + 1 in shots}
    for num, sprites in logged.items():
        base, before = shots[num], misses(count)
        left, right, plain = (Picture(base + e) for e in ("_L.png", "_R.png", ".bmp"))
        width = left.w // scale
        count["frames"] += 1
        lost = [s.index for s in sprites if s.vis and not s.tag]
        if lost:
            fail("frame %d: sprites %s have no tag" % (num, lost))
        d = load("%06d" % num) if load else None
        rows = {}
        moved, whole = collections.defaultdict(dict), collections.defaultdict(list)
        parts = parts_of(sprites, width)
        main = {}                                   # what moves as one -> its main part
        for s in sprites:
            if s.tag:
                main[piece_of(s.tag)] = max(main.get(piece_of(s.tag), 0), s.tag.part)
        reach = {}                                  # what moves as one -> the depths it can have
        for tag, px in parts.items():
            ground = 0 if tag.screen else row_disp(args.range, args.converge, tag.gy)
            near = surely = ground
            for x, line, high in px if d and tag.part == main[piece_of(tag)] else ():
                if line not in rows:
                    rows[line] = heights_of(d, line, width)
                if rows[line][x] is not None:
                    building = row_disp(args.range, args.converge, line + rows[line][x])
                    near = min(near, building)
                    surely = min(surely, building) if high else surely
            reach.setdefault(piece_of(tag), []).append((near, surely, ground))
        for tag, px in parts.items():
            if len(px) < SPRITE_PIXELS:
                continue
            near, surely, ground = map(min, zip(*reach[piece_of(tag)]))
            score = measure(px, left, right, plain, scale)
            best = max(score.values())
            if best == 0 or list(score.values()).count(best) > 1:
                count["undecided"] += 1
                continue
            found = max(score, key=score.get)
            count["parts"] += 1
            # a building can lie over a sprite of low priority; where it does is not in the log
            right_one = near <= found <= surely
            count["right"] += right_one
            count["raised"] += near != ground
            count["raised, right"] += near != ground and right_one
            count["off their own rows"] += found != row_disp(args.range, args.converge, max(y for _, y, _ in px))
            whole[piece_of(tag)].append(found)
            if near == ground:
                moved[tag.obj][tag.part] = tag, found, sum(y for _, y, _ in px) / len(px)
            if args.verbose and not right_one:
                print("  frame %d part %06X at row %d, height %d%s: moved by %d (%.0f%%), expected %d (%.0f%%), ground %d"
                      % (num, tag.part, tag.gy, tag.h, ", a shadow" if tag.shadow else "", found, best * 100, near,
                         score.get(near, 0) * 100, ground))
        for found in whole.values():
            count["whole"] += len(found) > 1
            count["whole, one depth"] += len(found) > 1 and len(set(found)) == 1
        for parts in moved.values():
            for tag, shift, y in parts.values():
                for other, body, top in parts.values():
                    if tag.shadow and not other.shadow and other.h > tag.h:
                        count["pairs"] += 1
                        count["pairs, equal"] += shift == body
                        count["pairs, body higher"] += top < y
        cleaner.frame(os.path.basename(base)[len("frame_"):], misses(count) > before)
    n, ok = count["parts"], count["right"]
    print("sprites: %d frames, every sprite in view tagged; %d parts, %d of them (%.1f%%) where they belong; "
          "%d over something nearer, %d right; %d not at the depth of their own lowest row; %d without detail"
          % (count["frames"], n, ok, 100 * ok / max(n, 1), count["raised"], count["raised, right"],
             count["off their own rows"], count["undecided"]))
    print("objects in the air and their shadows: %d pairs, %d moved by the same, %d with the object higher in the picture"
          % (count["pairs"], count["pairs, equal"], count["pairs, body higher"]))
    print("objects of more than one part: %d, %d of them all at one depth" % (count["whole"], count["whole, one depth"]))
    if n < MEASURED or count["pairs"] < MEASURED:
        fail("too few sprites to measure")
    if ok < HIT * n:
        fail("%d of %d parts are not where they belong" % (n - ok, n))
    if count["pairs, equal"] < HIT * count["pairs"] or count["pairs, body higher"] < HIT * count["pairs"]:
        fail("objects and their shadows are not at one depth")
    if count["whole, one depth"] < HIT * count["whole"]:
        fail("objects fall apart")


def check_bare(name, eye, pic, scale):
    """The host paints what lies beyond the rendered columns in a colour of its own."""
    if BARE not in pic.px:
        return
    y, x = divmod(pic.px.index(BARE), pic.w)
    fail("%s line %d: eye %s has bare sub-pixels, %d in all, the first in column %d of %d"
         % (name, y // scale, eye, pic.px.count(BARE), x, pic.w))


def check_frame(path, args, load, count):
    base = path[:-len("_L.png")]
    name = os.path.basename(base)
    for other in (base + "_R.png", base + ".bmp"):
        if not os.path.exists(other):
            fail("%s: %s is missing" % (name, os.path.basename(other)))
    left, right, plain = Picture(path), Picture(base + "_R.png"), Picture(base + ".bmp")
    scale = args.scale
    if (left.w, left.h) != (right.w, right.h) or left.h != LINES * scale or left.w % scale:
        fail("%s: eyes are %dx%d and %dx%d" % (name, left.w, left.h, right.w, right.h))
    # with an HD pack the ordinary frame already has the eyes' size
    if (plain.w, plain.h) == (left.w, left.h):
        grow = 1
    elif (plain.w * scale, plain.h * scale) == (left.w, left.h):
        grow = scale
    else:
        fail("%s: the ordinary frame is %dx%d, the eyes are %dx%d" % (name, plain.w, plain.h, left.w, left.h))
    for eye, pic in (("L", left), ("R", right)):
        check_bare(name, eye, pic, scale)

    if args.range == 0:
        for y in range(left.h):
            want = enlarge(plain.row(y // grow), grow)
            if left.row(y) != right.row(y):
                fail("%s line %d: the eyes differ" % (name, y // scale))
            if left.row(y) != want:
                fail("%s line %d: the eyes are not the ordinary frame enlarged" % (name, y // scale))
        print("%s ok: %dx%d, flat, equal to the ordinary frame" % (name, left.w, left.h))
        return

    d = load(name[len("frame_"):]) if load else None
    if d:
        check_buildings(d, left, right, args, count)
    reach = max(SEARCH, args.range + scale)
    decided = 0
    disps = []
    for i in range(SAMPLE):
        line = i * (LINES - 1) // (SAMPLE - 1)
        want = row_disp(args.range, args.converge, line)
        disps.append(want)
        a, b = left.row(line * scale), right.row(line * scale)
        src = enlarge(plain.row(line * scale // grow), grow)
        where = None
        if d:
            # the ground alone: no plane A pixel off the ground within reach
            high = heights_of(d, line, left.w // scale)
            far = args.range // scale + 2
            free = [x for x in range(len(high)) if not any(high[max(0, x - far):x + far + 1])]
            if len(free) < STRETCH:
                continue
            where = [x * scale + sx for x in free for sx in range(scale)]
        score = {o: match_at(a, b, o, where) if d else match(a, b, o) for o in range(-reach, reach + 1)}
        best = max(score, key=score.get)
        count["ground lines"] += 1
        if d and (score[want] < MATCH or score[want] < score[best]):
            count["ground lines missed"] += 1       # the game's messages lie over the ground, at screen depth
            if args.verbose:
                print("  frame %d line %d, ground: moved by %d (%.0f%%), expected %d (%.0f%%)"
                      % (d.frame, line, best, score[best] * 100, want, score[want] * 100))
            continue
        if score[want] < MATCH or score[want] < score[best]:
            fail("%s line %d: disparity is %d (%.1f%% match), expected %d (%.1f%%)"
                 % (name, line, best, score[best] * 100, want, score[want] * 100))
        # on a flat stretch of ground several offsets match equally well
        decided += list(score.values()).count(score[want]) == 1
        # each eye must also carry its own half of the disparity
        for eye, row in (("L", a), ("R", b)):
            shift = eye_shift(want, eye)
            if (match_at(src, row, shift, where) if d else match(src, row, shift)) < MATCH:
                fail("%s line %d: eye %s is not the ordinary frame moved by %d" % (name, line, eye, shift))
    if decided < DECIDED and not d:
        fail("%s: only %d of %d lines have enough detail to measure" % (name, decided, SAMPLE))
    print("%s ok: %dx%d, disparity %d (top) to %d (bottom), %d of %d lines measured without a tie"
          % (name, left.w, left.h, disps[0], disps[-1], decided, SAMPLE))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dir")
    ap.add_argument("--scale", type=int, default=4)
    ap.add_argument("--range", type=int, default=0)
    ap.add_argument("--converge", type=int, default=0)
    ap.add_argument("--expect-flat", action="store_true")
    ap.add_argument("--heights", metavar="DUMPS", help="check the buildings against the height dumps of the run")
    ap.add_argument("--sprites", metavar="LOG", type=load_sprites,
                    help="with --heights: leave out of the building check what the sprites in this tag log can reach")
    ap.add_argument("--sprite-depths", metavar="LOG",
                    help="check only the sprites: each at the depth its tag in this log gives it, or as near as the "
                         "building it shows over (--heights says where those are)")
    ap.add_argument("--delete-checked", action="store_true",
                    help="remove each frame's files (the BMP, the two PNGs, and the matching heights dump if --heights "
                         "was given) once that frame has passed, and leave the files of failing frames in place so they "
                         "can be looked at")
    ap.add_argument("--verbose", action="store_true", help="with --heights or --sprite-depths: print what misses")
    args = ap.parse_args()
    if args.sprites and not args.heights:
        ap.error("--sprites needs --heights")
    if args.sprites and args.sprite_depths:
        ap.error("--sprites is for the building check, --sprite-depths for the sprites: one at a time")
    if not os.path.isdir(args.dir):
        fail("%s is not a folder" % args.dir)
    if args.expect_flat:
        eyes = sorted(glob.glob(os.path.join(args.dir, "frame_*_[LR].png")))
        if eyes:
            fail("%s: there are eye pictures" % os.path.basename(eyes[0]))
        plain = len(glob.glob(os.path.join(args.dir, "frame_*.bmp")))
        if not plain:
            fail("no frames in %s" % args.dir)
        print("ok: %d frames, no eye pictures" % plain)
        Cleaner(args).passed()
        return
    lefts = sorted(glob.glob(os.path.join(args.dir, "frame_*_L.png")))
    if len(glob.glob(os.path.join(args.dir, "frame_*_R.png"))) > len(lefts):
        fail("%s has right eye pictures without a left one" % args.dir)
    if not lefts:
        fail("no eye pictures in %s" % args.dir)
    load, count = load_dumps(args.heights) if args.heights else None, collections.Counter()
    cleaner = Cleaner(args)
    if args.sprite_depths:
        check_sprite_depths(args, lefts, load, cleaner)
        cleaner.passed()
        return
    for path in lefts:
        before = misses(count)
        check_frame(path, args, load, count)
        cleaner.frame(os.path.basename(path)[len("frame_"):-len("_L.png")], misses(count) > before)
    if not load:
        cleaner.passed()
        return
    raised, right = count["raised"], count["raised, right"]
    print("buildings: %d stretches off the ground's depth, %d of them (%.1f%%) where they belong, %d at the ground's depth; "
          "%d level with the ground, %d right; %d without detail; largest step %d sub-pixels"
          % (raised, right, 100 * right / max(raised, 1), count["at the ground's depth"], count["level with the ground"],
             count["level with the ground, right"], count["undecided"], count["largest step"]))
    lines, missed = count["ground lines"], count["ground lines missed"]
    print("ground beside them: %d lines, %d not where they belong" % (lines, missed))
    if missed > (1 - HIT) * lines:
        fail("too many ground lines are not where they belong")
    if raised < MEASURED:
        fail("only %d stretches of buildings to measure" % raised)
    if right < (HIT_BARE if args.sprites else HIT) * raised:
        fail("%d of %d stretches of buildings are not where they belong" % (raised - right, raised))
    cleaner.passed()


if __name__ == "__main__":
    main()
