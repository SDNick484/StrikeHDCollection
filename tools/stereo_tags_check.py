"""Check the sprite tags (src/runtime/sprtag.c) against the sprite table the renderer reads.

usage: stereo_tags_check.py LOG [--min-frames N]
       stereo_tags_check.py LOG --resumed LOG2

LOG is what ds_test (or the game) writes with DS_SPRTAG=1 (tag sprites without the
host asking for it) and DS_SPRTAG_LOG=LOG:

    DS_SPRTAG=1 DS_SPRTAG_LOG=desert.log build/ds_test rom/desert_strike.bin 20000 inputs.txt outdir

tools/make_inputs.py makes inputs that fly around. The log holds every sprite table
entry the renderer walks in every frame, with its tag or "none".

The first form fails when fewer than 99.9 percent of the visible sprites on the playfield
have a tag, when a tag places its part away from the sprite that carries it, when the
parts of an object do not have the same ground point, when a shadow in Desert or Jungle
Strike has a height, or when the run has too few playfield frames.
The second form compares a run resumed from a save state (LOG2, ds_test --load) with the
run the state came from: the first few resumed frames may lack tags, but no frame may have
different ones. ds_test --load starts with an empty tag table, so this does not show that
old tags are rejected; tests/stereo/test_sprtag.c does.
"""
import argparse
import collections
import sys

MIN_SHARE = 99.9
# The middle of a sprite is this close, in pixels, to where the game placed the part it
# belongs to. The real distances stay below 80; a tag of another object is often farther.
MAX_OFFSET = 96
# A resumed run has all its tags again after this many frames.
RELOAD_FRAMES = 4

Spr = collections.namedtuple("Spr", "index x y w h tile vis tag shape")     # shape: opaque pixels, or None in old logs
Tag = collections.namedtuple("Tag", "obj part gx gy h shadow screen")


def frames(path):
    """Yields (frame number, playfield, sprite table address, game, [Spr])."""
    cur = None
    with open(path) as f:
        for line in f:
            p = line.split()
            if p[0] == "frame":
                if cur:
                    yield cur
                cur = (int(p[1]), int(p[3]), int(p[5], 16), p[6], [])
            else:
                tag = None
                if p[8] != "none":
                    tag = Tag(int(p[8], 16), int(p[9], 16), *map(int, p[10:15]))
                shape = p[15 if tag else 9:]
                cur[4].append(Spr(*map(int, p[1:6]), int(p[6], 16), int(p[7]), tag, shape[0] if shape else None))
    if cur:
        yield cur


def check(path, min_frames):
    count = collections.Counter()
    tables, errors, far = set(), [], (0, 0)

    def error(frame, text):
        count["errors"] += 1
        if len(errors) < 10:
            errors.append(f"frame {frame}: {text}")

    for num, play, table, game, sprites in frames(path):
        tables.add(table)
        if not play:
            continue
        count["frames"] += 1
        parts, objects = {}, collections.defaultdict(list)
        for s in sprites:
            count["all"] += 1
            count["all tagged"] += s.tag is not None
            count["visible"] += s.vis
            count["visible tagged"] += s.vis and s.tag is not None
            t = s.tag
            if not t:
                continue
            # Not the hidden ones: outside the picture the 9-bit x position wraps.
            if s.vis:
                dx, dy = abs(s.x + s.w // 2 - t.gx), abs(s.y + s.h // 2 - (t.gy - t.h))
                far = max(far[0], dx), max(far[1], dy)
                if max(dx, dy) > MAX_OFFSET:
                    error(num, f"entry {s.index}: {dx}, {dy} pixels from its part {t.part:06X}")
            count["shadow"] += t.shadow
            count["flying"] += not t.shadow and t.h > 0
            count["screen"] += t.screen
            if t.shadow and t.h and game != "urban":
                error(num, f"entry {s.index}: a shadow with height {t.h}")
            if parts.setdefault((t.obj, t.part), t) != t:
                error(num, f"entry {s.index}: part {t.part:06X} has two different tags")
        for t in parts.values():
            objects[t.obj].append(t)
        for obj, ts in objects.items():
            if len(ts) < 2:
                continue
            count["objects with parts"] += 1
            if len({(t.gx, t.gy) for t in ts}) > 1:
                error(num, f"object {obj:06X}: ground points {[(t.gx, t.gy, t.h, t.shadow) for t in ts]}")

    share = 100.0 * count["visible tagged"] / count["visible"] if count["visible"] else 0.0
    print(f"{path}: {count['frames']} playfield frames, sprite table at "
          + ", ".join(f"${t:04X}" for t in sorted(tables)))
    print(f"  visible sprites with a tag: {count['visible tagged']}/{count['visible']} ({share:.3f}%), "
          f"all entries: {count['all tagged']}/{count['all']}")
    print(f"  farthest visible sprite from its part (x, y): {far}")
    print(f"  shadow {count['shadow']}, above the ground {count['flying']}, screen space {count['screen']}")
    print(f"  objects with several parts (each on one ground point): {count['objects with parts']}")
    for e in errors:
        print("  " + e)
    bad = []
    if count["frames"] < min_frames:
        bad.append(f"only {count['frames']} playfield frames, {min_frames} wanted")
    if share < MIN_SHARE:
        bad.append(f"{share:.3f}% of visible sprites tagged, {MIN_SHARE}% wanted")
    if count["errors"]:
        bad.append(f"{count['errors']} wrong tags")
    return bad


def check_resumed(path, resumed):
    after = {num: sprites for num, _, _, _, sprites in frames(resumed)}
    count = collections.Counter()
    late = None
    first = min(after) if after else 0
    for num, play, _, _, sprites in frames(path):
        if num not in after or not play:
            continue
        count["frames"] += 1
        if [s._replace(tag=None) for s in sprites] != [s._replace(tag=None) for s in after[num]]:
            return [f"frame {num}: the two runs draw different sprites"]
        for a, b in zip(sprites, after[num]):
            if b.tag and b.tag != a.tag:
                return [f"frame {num}: entry {a.index} has {b.tag}, {a.tag} in the uninterrupted run"]
            count["same"] += b.tag is not None
            if a.tag and not b.tag:
                count["missing"] += 1
                late = num
    print(f"{resumed}: {count['frames']} playfield frames compared from frame {first}, none with a wrong tag")
    print(f"  tags missing after the load: {count['missing']}"
          + (f", the last in frame {late}" if late is not None else ""))
    if not count["frames"]:
        return ["no playfield frame in both runs"]
    if not count["same"]:
        return ["the resumed run has no tags"]
    if late is not None and late >= first + RELOAD_FRAMES:
        return [f"tags still missing {late - first} frames after the load"]
    return []


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("log")
    ap.add_argument("--min-frames", type=int, default=3000)
    ap.add_argument("--resumed", metavar="LOG2")
    a = ap.parse_args()
    try:
        bad = check_resumed(a.log, a.resumed) if a.resumed else check(a.log, a.min_frames)
    except OSError as e:
        bad = [str(e)]
    print("FAILED: " + "; ".join(bad) if bad else "OK")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
