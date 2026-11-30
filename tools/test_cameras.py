"""Check the F6 camera set frames the car it was measured from, whatever size that car is.

    python test_cameras.py

WHY. 123 of the 125 library cars ship a data/cameras.ini and ours shipped none, so F6 had
nothing of the car's own to cycle. That was reported as broken external cameras on a 12 m bus,
where it compounds a second thing that CANNOT be fixed from a car: AC places both of its CHASE
views globally, in system/cfg/chase_cam.ini, 3.0 m and 3.9 m behind the origin. A bus's origin
is the middle of its wheelbase, so 3 m behind is inside the passenger compartment, and no key in
any of the 125 cars moves it. A camera mounted ON the car is ours to place, which is what this
file is for.

WHAT IS ASSERTED. That every view is derived from the body rather than fixed - the same rule
run over a bus and a hatchback has to put the chase view outside both - and that the vectors
AC reads are well formed, since a camera whose FORWARD and UP are not perpendicular rolls.
"""
import io
import math
import os
import re

HERE = os.path.dirname(os.path.abspath(__file__))
CPP = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'ExportManager.cpp')

#: AC's own chase cameras, from system/cfg/chase_cam.ini. Not ours to change - the reason the
#: set below carries a chase view at all.
AC_CHASE = [(3.0, 1.4), (3.9, 1.9)]

#: The library's own conventions, over its 771 cameras: FOV 60 on 80% of them, EXPOSURE 33 at
#: the median.
FLEET_FOV, FLEET_EXPOSURE = 60, 33

#: Two real cars, measured from their own geometry reports: the body in AC's space as
#: (half width, floor, roof, tail, nose, driver eye z).
CARS = [
    dict(car='Maharashtra Grand Cruiser (12 m bus)',
         half_width=1.251, floor=0.136, roof=3.436, tail=-6.05, nose=6.05, eye_z=4.5784),
    dict(car='Bweb 1000r Racebweb II (a hatchback)',
         half_width=0.83, floor=0.100, roof=1.231, tail=-1.95, nose=1.96, eye_z=-0.2538),
]


def cpp_number(pattern, what):
    """A constant out of the writer, so this test cannot drift from what ships."""
    source = io.open(CPP, encoding='utf-8-sig').read()
    found = re.search(pattern, source)
    if found is None:
        raise SystemExit('FAIL: %s is not in ExportManager.cpp any more' % what)
    return float(found.group(1))


def views(body, behind, above):
    """The writer's own placement, mirrored. Returns (note, position, target)."""
    half, floor, roof = body['half_width'], body['floor'], body['roof']
    tail, nose, eye = body['tail'], body['nose'], body['eye_z']
    length, height = nose - tail, roof - floor
    aim_y = floor + height * 0.55
    aim_z = (nose + tail) * 0.5

    return [
        ('roof, looking ahead', (0.0, roof + 0.08, eye), (0.0, aim_y, nose + length)),
        ('front wing', (half - 0.15, floor + height * 0.45, nose - 0.45),
         (half - 0.15, floor + height * 0.45, nose + length)),
        ('low at the nose', (0.0, floor + 0.25, nose - 0.10),
         (0.0, floor + 0.25, nose + length)),
        ('behind and above, the chase view',
         (0.0, roof + height * above, tail - length * behind), (0.0, aim_y, aim_z)),
        ('from the side', (half + 2.0 + length * 0.25, floor + height * 0.70,
                           aim_z + length * 0.20), (0.0, aim_y, aim_z)),
    ]


def vectors(position, target):
    """FORWARD and UP as the writer builds them: the look direction, and world up squared
    against it."""
    look = [target[k] - position[k] for k in range(3)]
    length = math.sqrt(sum(v * v for v in look))
    look = [v / length for v in look]

    up = [-look[0] * look[1], 1.0 - look[1] * look[1], -look[2] * look[1]]
    scale = math.sqrt(sum(v * v for v in up))

    return look, [v / scale for v in up]


def main():
    behind = cpp_number(r'tail - length \* ([\d.]+)f', 'the chase setback')
    above = cpp_number(r'roof \+ height \* ([\d.]+)f,\s*\r?\n?\s*tail', 'the chase height')
    fov = cpp_number(r'FOV=(\d+)', 'FOV')
    exposure = cpp_number(r'EXPOSURE=(\d+)', 'EXPOSURE')
    fails = 0

    def check(ok, text):
        nonlocal fails
        fails += not ok
        print('  %-4s %s' % ('ok' if ok else 'FAIL', text))

    print("the library's conventions")
    check(fov == FLEET_FOV, 'FOV %d, which 80%% of the library\'s 771 cameras use' % fov)
    check(exposure == FLEET_EXPOSURE, 'EXPOSURE %d, the library median' % exposure)

    for body in CARS:
        print('\n%s' % body['car'])
        length = body['nose'] - body['tail']
        placed = views(body, behind, above)

        check(len(placed) >= 4, '%d views, against the library\'s median of 6' % len(placed))

        for note, position, target in placed:
            look, up = vectors(position, target)
            unit = abs(math.sqrt(sum(v * v for v in look)) - 1.0) < 1e-6
            square = abs(sum(look[k] * up[k] for k in range(3))) < 1e-6
            upright = up[1] > 0.0

            ok = unit and square and upright
            fails += not ok
            print('  %-4s %-34s at (%+.2f, %+.2f, %+.2f)'
                  % ('ok' if ok else 'FAIL', note, position[0], position[1], position[2]))

            if not ok:
                print('       FORWARD unit %s, perpendicular %s, UP upright %s'
                      % (unit, square, upright))

        #: THE ONE THAT MATTERS on a long car: the chase view has to clear the bodywork, which
        #: is exactly what AC's own global one fails to do here.
        chase = [v for v in placed if 'chase' in v[0]][0]
        gap = body['tail'] - chase[1][2]
        check(gap > 1.0,
              'the chase view sits %.1f m behind the tail, and %.1f m above the roof'
              % (gap, chase[1][1] - body['roof']))

        for distance, height in AC_CHASE:
            inside = -distance > body['tail'] and height < body['roof']
            print('  --   AC\'s own chase at %.1f m / %.1f m is %s this car'
                  % (distance, height, 'INSIDE' if inside else 'clear of'))

        #: and the mounted views have to stay ON the car, not float beside it
        for note, position, _ in placed:
            if 'side' in note or 'chase' in note:
                continue
            on_car = (body['tail'] - 0.5 <= position[2] <= body['nose'] + 0.5
                      and abs(position[0]) <= body['half_width'] + 0.1
                      and body['floor'] - 0.1 <= position[1] <= body['roof'] + 0.5)
            check(on_car, '%s is mounted on the body, not floating beside it' % note)

    print('\nand the two that are deliberately off the car')
    bus = views(CARS[0], behind, above)
    side = [v for v in bus if 'side' in v[0]][0]
    check(side[1][0] > CARS[0]['half_width'],
          'the side view stands %.1f m clear of a body %.1f m wide'
          % (side[1][0] - CARS[0]['half_width'], CARS[0]['half_width'] * 2))

    print('\n%s' % ('all checks passed' if fails == 0 else 'FAILED %d check(s)' % fails))
    return 1 if fails else 0


if __name__ == '__main__':
    raise SystemExit(main())
