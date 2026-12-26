"""Check the eye pictures written by --shot-every while stereo 3D is on.

usage: python -I tools/stereo_check.py DIR --scale S --range R --converge C
       python -I tools/stereo_check.py DIR --expect-flat

DIR holds frame_NNNNNN.bmp (the ordinary frame) and, for playfield frames,
frame_NNNNNN_L.bmp and frame_NNNNNN_R.bmp. R is the disparity between the
bottom and the top line in sub-pixels, C the convergence in percent
(src/stereo/stereo_depth.h). Needs Pillow. Prints one line for each frame and
stops at the first failure.
"""
import argparse
import glob
import operator
import os
import sys
from array import array

from PIL import Image

LINES = 224
SAMPLE = 16             # lines checked in each frame, spread from top to bottom
SEARCH = 64             # offsets tried either way, in sub-pixels (more when R is larger)
MATCH = 0.90            # share of the overlapping pixels that must be equal
EDGE_AREA = 100         # game pixels: a smaller strip at an edge may well be plain ground
DECIDED = 4             # sampled lines that must pin down one offset, or the check proves little


def fail(msg):
    print("FAIL " + msg)
    sys.exit(1)


def ground_disp(rng, converge, line):
    """stereo_ground_disp, from the range on."""
    last = LINES - 1
    num = rng * ((last - line) * 100 - converge * last)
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
        # one bytes object for each column, for the column test
        turned = rgb.transpose(Image.Transpose.TRANSPOSE).tobytes()
        self.cols = [turned[x * self.h * 3:(x + 1) * self.h * 3] for x in range(self.w)]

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


def one_colour(col):
    return col == col[:3] * (len(col) // 3)


def check_columns(name, eye, pic):
    for x, col in enumerate(pic.cols):
        if one_colour(col):
            fail("%s: eye %s column %d is a single colour over all lines" % (name, eye, x))


def check_edges(name, eye, pic, args):
    """Without a margin, a line moved by s uncovers s sub-pixels of backdrop at
    one edge. The backdrop can have the colour of the ground, so look at all of
    that area together: real map has some detail in it."""
    for side in ("left", "right"):
        seen = set()
        area = 0
        for y in range(pic.h):
            s = eye_shift(ground_disp(args.range, args.converge, y // args.scale), eye)
            row = pic.row(y)
            strip = row[:max(s, 0)] if side == "left" else row[pic.w + min(s, 0):]
            area += len(strip)
            seen.update(strip)
        if len(seen) == 1 and area >= EDGE_AREA * args.scale ** 2:
            fail("%s: eye %s shows bare backdrop at the %s edge" % (name, eye, side))


def check_frame(path, args):
    base = path[:-len("_L.bmp")]
    name = os.path.basename(base)
    for other in (base + "_R.bmp", base + ".bmp"):
        if not os.path.exists(other):
            fail("%s: %s is missing" % (name, os.path.basename(other)))
    left, right, plain = Picture(path), Picture(base + "_R.bmp"), Picture(base + ".bmp")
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
        check_columns(name, eye, pic)

    if args.range == 0:
        for y in range(left.h):
            want = enlarge(plain.row(y // grow), grow)
            if left.row(y) != right.row(y):
                fail("%s line %d: the eyes differ" % (name, y // scale))
            if left.row(y) != want:
                fail("%s line %d: the eyes are not the ordinary frame enlarged" % (name, y // scale))
        print("%s ok: %dx%d, flat, equal to the ordinary frame" % (name, left.w, left.h))
        return

    reach = max(SEARCH, args.range + scale)
    decided = 0
    disps = []
    for i in range(SAMPLE):
        line = i * (LINES - 1) // (SAMPLE - 1)
        want = ground_disp(args.range, args.converge, line)
        disps.append(want)
        a, b = left.row(line * scale), right.row(line * scale)
        score = {o: match(a, b, o) for o in range(-reach, reach + 1)}
        best = max(score, key=score.get)
        if score[want] < MATCH or score[want] < score[best]:
            fail("%s line %d: disparity is %d (%.1f%% match), expected %d (%.1f%%)"
                 % (name, line, best, score[best] * 100, want, score[want] * 100))
        # on a flat stretch of ground several offsets match equally well
        decided += list(score.values()).count(score[want]) == 1
        # each eye must also carry its own half of the disparity
        src = enlarge(plain.row(line * scale // grow), grow)
        for eye, row in (("L", a), ("R", b)):
            shift = eye_shift(want, eye)
            if match(src, row, shift) < MATCH:
                fail("%s line %d: eye %s is not the ordinary frame moved by %d" % (name, line, eye, shift))
    for eye, pic in (("L", left), ("R", right)):
        check_edges(name, eye, pic, args)
    if decided < DECIDED:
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
    args = ap.parse_args()
    if not os.path.isdir(args.dir):
        fail("%s is not a folder" % args.dir)
    if args.expect_flat:
        eyes = sorted(glob.glob(os.path.join(args.dir, "frame_*_[LR].bmp")))
        if eyes:
            fail("%s: there are eye pictures" % os.path.basename(eyes[0]))
        plain = len(glob.glob(os.path.join(args.dir, "frame_*.bmp")))
        if not plain:
            fail("no frames in %s" % args.dir)
        print("ok: %d frames, no eye pictures" % plain)
        return
    lefts = sorted(glob.glob(os.path.join(args.dir, "frame_*_L.bmp")))
    if len(glob.glob(os.path.join(args.dir, "frame_*_R.bmp"))) > len(lefts):
        fail("%s has right eye pictures without a left one" % args.dir)
    if not lefts:
        fail("no eye pictures in %s" % args.dir)
    for path in lefts:
        check_frame(path, args)


if __name__ == "__main__":
    main()
