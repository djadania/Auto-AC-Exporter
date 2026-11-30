"""Check an exported collider.kn5 against the car it belongs to, as NUMBERS.

WHY THIS EXISTS. The collision shell was got wrong three times running, and every round was
diagnosed from a screenshot of Content Manager's showroom - which shows that something is wrong
and almost nothing about what. The round that finally moved was the one that read the file back
and compared it with the geometry report's own bodywork line:

    bodywork in AC   y  0.187 .. 1.296    z -2.184 .. 1.955
    collider written y -0.032 .. 1.117    z -2.352 .. 2.034

Eighteen centimetres into the road, visible in one line. Look here before looking at the game.

    python checkcollider.py [path to an exported car]

Defaults to the most recently written car under the Automation export folder.
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'acTweaker'))

import kn5read                                                        # noqa: E402
import paths                                                          # noqa: E402

#: What the installed fleet ships, from 871 collider.kn5 files. A car far outside this is worth
#: a second look even if it renders plausibly.
FLEET = {'median': 96, 'p10': 56, 'p90': 176}


def newest_export():
    root = os.path.join(paths.documents(), 'Assetto Corsa Export')

    if not os.path.isdir(root):
        return None

    cars = [os.path.join(root, d) for d in os.listdir(root)
            if os.path.isfile(os.path.join(root, d, 'collider.kn5'))]

    return max(cars, key=os.path.getmtime) if cars else None


def bodywork_from_report(car):
    """The report already states where the bodywork ends up in AC's space. Use its answer
    rather than re-deriving one, so the two cannot disagree about what is being compared."""
    path = os.path.join(car, 'geometry_report.txt')

    if not os.path.isfile(path):
        return None

    text = open(path, encoding='utf-8', errors='replace').read()
    m = re.search(r'BODYWORK ends up y ([-\d.e]+)\.\.([-\d.e]+)\s+z ([-\d.e]+)\.\.([-\d.e]+)', text)

    if not m:
        return None

    return [float(g) for g in m.groups()]


def main():
    car = sys.argv[1] if len(sys.argv) > 1 else newest_export()

    if not car or not os.path.isdir(car):
        print('No exported car found. Pass one as an argument.')
        return 1

    print('car: %s\n' % os.path.basename(car))

    model = kn5read.parse(os.path.join(car, 'collider.kn5'))
    lo, hi = model.bounds()

    print('collider: %d triangles, %d vertices   (fleet median %d, p10 %d, p90 %d)'
          % (model.triangles, model.vertices, FLEET['median'], FLEET['p10'], FLEET['p90']))
    print('  x %7.3f .. %7.3f   y %7.3f .. %7.3f   z %7.3f .. %7.3f'
          % (lo[0], hi[0], lo[1], hi[1], lo[2], hi[2]))

    fails = 0
    body = bodywork_from_report(car)

    if body:
        by0, by1, bz0, bz1 = body
        print('\nbodywork: y %7.3f .. %7.3f   z %7.3f .. %7.3f' % (by0, by1, bz0, bz1))
        print('  floor   collider %+.3f against bodywork %+.3f  (%+.3f m)'
              % (lo[1], by0, lo[1] - by0))
        print('  roof    collider %+.3f against bodywork %+.3f  (%+.3f m)'
              % (hi[1], by1, hi[1] - by1))

        #: THE ONE THAT MATTERS. A shell below the road holds the car off the ground, which is
        #: the fault this whole exercise started from.
        if lo[1] < -0.01:
            print('\n  FAIL: the shell goes BELOW THE ROAD (y %.3f)' % lo[1])
            fails += 1

        if abs(lo[1] - by0) > 0.15:
            print('\n  FAIL: the floor is %.3f m from the bodywork - a space mismatch looks '
                  'like this' % (lo[1] - by0))
            fails += 1

        if hi[1] < by1 - 0.25:
            print('\n  FAIL: the roof is %.3f m below the bodywork' % (by1 - hi[1]))
            fails += 1

    #: The shape, as a profile. A car narrows towards both ends and is tallest around the
    #: cabin; anything that jumps around between neighbouring stations is not a car.
    pos = model.meshes[0].positions
    ring = model.vertices // max(1, len(set(round(p[2], 4) for p in pos)))

    print('\nstations (z, width, height) - a car tapers at both ends:')

    seen = []

    for p in pos:
        key = round(p[2], 4)

        if key not in [s[0] for s in seen]:
            seen.append((key, []))

    for z, pts in seen:
        for p in pos:
            if round(p[2], 4) == z:
                pts.append(p)

    for z, pts in sorted(seen):
        xs = [p[0] for p in pts]
        ys = [p[1] for p in pts]
        print('  z %7.3f   width %5.3f   height %5.3f   y %6.3f..%6.3f'
              % (z, max(xs) - min(xs), max(ys) - min(ys), min(ys), max(ys)))

    if not (FLEET['p10'] <= model.triangles <= FLEET['p90'] * 2):
        print('\n  NOTE: %d triangles is outside the range the fleet uses' % model.triangles)

    print('\n%s' % ('FAILED %d check(s)' % fails if fails else 'all checks passed'))
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
