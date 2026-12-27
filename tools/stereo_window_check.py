"""Check a window screenshot (--screen-shot) taken while stereo 3D is on: one
picture for each eye, side by side, with the overlays the same in both halves.

usage: python -I tools/stereo_window_check.py SHOT [--picture X Y W H]
           [--flat | --hud-box X Y W H] [--eyes PREFIX [--swapped]]
       python -I tools/stereo_window_check.py SHOT --plain PLAIN [--picture X Y W H]
           [--hud-box X Y W H]

All rectangles are in pixels of one half, which is half the window wide.

--picture   where the game picture is. Without it: a 4:3 picture as large as
            the half allows (widescreen off, TV shape).
--flat      both halves must be the same everywhere (no depth on show).
--hud-box   a panel the host draws. Its solid pixels must be the same in both
            halves, while the playfield right around it differs. The panels
            let some of the playfield through, so the other pixels may differ
            by that much (--see-through, in percent) and no more.
--eyes      the eye pictures --shot-every saved in the same tick, without
            "_L.png" and "_R.png": the left half must show the left eye.
--swapped   ... or the right eye, with 3D Swap Eyes on.
--plain     a screenshot of the same tick with stereo off, in a window half as
            wide. SHOT must be at 3D Depth 0. Each half must look like PLAIN,
            in the HUD box if there is one. Use scaling = 3 in both, and
            minimap = 0, whose markers blink on the wall clock.

--screen-shot T is tick T, counted from 0, taken after game frame T + 1 is drawn:
for --eyes, use the capture numbered one more than the screenshot's tick (in a
run that has not paused or rewound).

Without --eyes, exchanged halves are not noticed. Without --plain, overlays
that are too dark or too bright in both halves alike (blended twice) are not.

Needs Pillow. Prints one line, or stops at the first failure.
"""
import argparse
import sys

from PIL import Image, ImageChops, ImageStat

BLACK = 8               # brightest level that still counts as black
REACH = 4               # how near the content must come to the picture's edges
CUT = 28                # the panels' top left and bottom right corners are cut off: up to this much is playfield
AROUND = 24             # width of the ring checked around the HUD box
DIFFER = 0.02           # share of pixels that must differ where there is depth
OWN_EYE = 0.8           # share of the pixels that tell the eyes apart which must match the right one
SOLID = 40              # solid overlay pixels a HUD box must have at least
ROUNDING = 4            # levels a half at depth 0 may be off the ordinary window ...
STRAY = 0.001           # ... and the share of pixels that may be further off (edges scaled by the software renderer)
# colours of solid text and bars (draw_hud in src/host/main.c, src/host/menu.c)
INK = ((196, 164, 98), (232, 226, 210), (118, 150, 64), (242, 178, 58), (214, 74, 52), (150, 148, 132))


def fail(msg):
    print("FAIL " + msg)
    sys.exit(1)


def worst(diff):
    """The largest channel of each pixel, as one 8-bit picture."""
    r, g, b = diff.split()
    return ImageChops.lighter(ImageChops.lighter(r, g), b)


def over(img, level):
    """255 where a pixel of an 8-bit picture is above level."""
    return img.point([255 if v > level else 0 for v in range(256)])


def count(mask):
    return mask.histogram()[255]


def box_of(x, y, w, h):
    return (x, y, x + w, y + h)


def default_picture(w, h):
    pw, ph = w, w * 3 // 4
    if ph > h:
        pw, ph = h * 4 // 3, h
    return [(w - pw) // 2, (h - ph) // 2, pw, ph]


def check_outside(left, right, pic, flat):
    """Around the picture: the same in both halves, and black at the centre line
    (menus have a background of their own there)."""
    w, h = left.size
    x, y, pw, ph = pic
    diff = over(worst(ImageChops.difference(left, right)), 0)
    # the edges fall between pixels, so leave one pixel of room
    diff.paste(0, (max(x - 1, 0), max(y - 1, 0), min(x + pw + 1, w), min(y + ph + 1, h)))
    if diff.getbbox():
        fail("the halves differ outside the picture, in %s" % (diff.getbbox(),))
    if x > 1 and not flat:
        for name, half, col in (("left", left, w - 1), ("right", right, 0)):
            if over(worst(half.crop((col, 0, col + 1, h))), BLACK).getbbox():
                fail("the %s half is not black at the centre line" % name)


def check_reach(left, right, pic):
    """Each half holds a whole picture, not a part of one or a smaller one."""
    x, y, pw, ph = pic
    for name, half in (("left", left), ("right", right)):
        lit = over(worst(half.crop(box_of(*pic))), BLACK).getbbox()
        if not lit:
            fail("the %s half has no picture" % name)
        if lit[0] > REACH or lit[1] > REACH or lit[2] < pw - REACH or lit[3] < ph - REACH:
            fail("the %s half's picture covers %s of the expected %dx%d" % (name, lit, pw, ph))


def ink_mask(img, colour):
    r, g, b = ImageChops.difference(img, Image.new("RGB", img.size, colour)).split()
    return over(ImageChops.invert(worst(Image.merge("RGB", (r, g, b)))), 253)   # within one level


def check_hud(left, right, pic, hud, see_through):
    a, b = left.crop(box_of(*hud)), right.crop(box_of(*hud))
    solid = 0
    for colour in INK:
        ma, mb = ink_mask(a, colour), ink_mask(b, colour)
        if ImageChops.difference(ma, mb).getbbox():
            fail("HUD box: pixels of colour %s are not the same in both halves" % (colour,))
        solid += count(ma)
    if solid < SOLID:
        fail("HUD box: only %d solid overlay pixels, is there a panel?" % solid)
    diff = worst(ImageChops.difference(a, b))
    diff.paste(0, (0, 0, CUT, CUT))
    diff.paste(0, (diff.width - CUT, diff.height - CUT, diff.width, diff.height))
    most = diff.getextrema()[1]
    if most > 255 * see_through / 100 + 2:
        fail("HUD box: the halves differ by up to %d levels" % most)
    x, y, w, h = hud
    px, py, pw, ph = pic
    ring = (max(x - AROUND, px), max(y - AROUND, py), min(x + w + AROUND, px + pw), min(y + h + AROUND, py + ph))
    around = over(worst(ImageChops.difference(left, right)), 0)
    around.paste(0, box_of(*hud))
    area = (ring[2] - ring[0]) * (ring[3] - ring[1])
    area -= max(min(x + w, ring[2]) - max(x, ring[0]), 0) * max(min(y + h, ring[3]) - max(y, ring[1]), 0)
    share = count(around.crop(ring)) / max(area, 1)
    if share < DIFFER:
        fail("the playfield around the HUD box is the same in both halves (%.1f%% differs)" % (share * 100))
    return "%d solid HUD pixels equal, up to %d levels through the panel, %.0f%% differs around it" % (solid, most, share * 100)


def check_eyes(left, right, pic, prefix, swapped):
    """Each half shows its own eye. Where the two eyes differ, most pixels must
    be nearer to that eye (overlays cover some, and the scaling is not Pillow's)."""
    size = (pic[2], pic[3])
    eyes = []
    for tag in ("_L.png", "_R.png"):
        with Image.open(prefix + tag) as im:
            eyes.append(im.convert("RGB").resize(size, Image.Resampling.BILINEAR))
    if swapped:
        eyes.reverse()
    differ = over(worst(ImageChops.difference(*eyes)), 32)
    out = []
    for name, half, own, other in (("left", left, eyes[0], eyes[1]), ("right", right, eyes[1], eyes[0])):
        shown = half.crop(box_of(*pic))
        near, far = (worst(ImageChops.difference(shown, e)) for e in (own, other))
        nearer = ImageChops.darker(over(ImageChops.subtract(far, near), 0), differ)
        share = count(nearer) / max(count(differ), 1)
        if share < OWN_EYE:
            fail("the %s half is not its eye's picture (%.0f%% of the pixels are nearer to it)" % (name, share * 100))
        out.append("%.0f%%" % (share * 100))
    return "nearer to its own eye in " + " and ".join(out)


def check_plain(left, right, path, box):
    """Each half at depth 0 against the ordinary window: overlays go through
    one more texture, which may cost a level or two of rounding and no more."""
    with Image.open(path) as im:
        plain = im.convert("RGB")
    if plain.size != left.size:
        fail("%s is %dx%d, a half is %dx%d" % ((path,) + plain.size + left.size))
    area = box_of(*box) if box else (0, 0) + left.size
    out = []
    for name, half in (("left", left), ("right", right)):
        diff = worst(ImageChops.difference(half, plain)).crop(area)
        share = count(over(diff, ROUNDING)) / (diff.width * diff.height)
        if share > STRAY:
            fail("the %s half is not the ordinary window: %.2f%% of the pixels are off by more than %d levels, the worst by %d"
                 % (name, share * 100, ROUNDING, diff.getextrema()[1]))
        out.append("%.3f%%" % (share * 100))
    return "off the ordinary window in %s and %s of the pixels" % tuple(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("shot")
    rect = {"type": int, "nargs": 4, "metavar": ("X", "Y", "W", "H")}
    ap.add_argument("--picture", **rect)
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument("--flat", action="store_true")
    mode.add_argument("--hud-box", **rect)
    ap.add_argument("--see-through", type=float, default=34)
    ap.add_argument("--eyes", metavar="PREFIX")
    ap.add_argument("--swapped", action="store_true")
    ap.add_argument("--plain", metavar="PLAIN")
    args = ap.parse_args()
    if args.plain and (args.eyes or args.flat):
        ap.error("--plain goes with --hud-box and --picture only")
    with Image.open(args.shot) as im:
        img = im.convert("RGB")
    half = img.width // 2
    left, right = img.crop((0, 0, half, img.height)), img.crop((half, 0, half * 2, img.height))
    if img.width % 2 and worst(img.crop((half * 2, 0, img.width, img.height))).getextrema()[1]:
        fail("the spare column at the right is not black")
    pic = args.picture or default_picture(half, img.height)
    if pic[0] < 0 or pic[1] < 0 or pic[0] + pic[2] > half or pic[1] + pic[3] > img.height:
        fail("the picture %s does not fit in a half of %dx%d" % (pic, half, img.height))
    notes = []
    check_outside(left, right, pic, args.flat or args.plain)
    diff = over(worst(ImageChops.difference(left, right)), 0)
    if args.flat or args.plain:
        if diff.getbbox():
            fail("the halves differ in %s, %d pixels" % (diff.getbbox(), count(diff)))
        if not over(worst(left), BLACK).getbbox():
            fail("the window is black")
        notes.append("identical halves")
    else:
        check_reach(left, right, pic)
        share = count(diff) / (pic[2] * pic[3])
        if share < DIFFER:
            fail("the halves show the same picture (%.1f%% differs)" % (share * 100))
        notes.append("%.0f%% of the picture differs" % (share * 100))
    if args.plain:
        notes.append(check_plain(left, right, args.plain, args.hud_box))
    elif args.hud_box:
        notes.append(check_hud(left, right, pic, args.hud_box, args.see_through))
    if args.eyes:
        notes.append(check_eyes(left, right, pic, args.eyes, args.swapped))
    print("ok: %dx%d, picture %dx%d at %d,%d of each half, %s"
          % (img.width, img.height, pic[2], pic[3], pic[0], pic[1], ", ".join(notes)))


if __name__ == "__main__":
    main()
