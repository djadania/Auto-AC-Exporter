"""Check a hinged panel turns about its long edge, and that odd shapes are refused.

    python test_hingeaxis.py

WHY. A `~prop:` marker names its axis by the COLOURED ARROW in Automation's fixture editor, and
that gizmo is the FIXTURE's own frame. This exporter maps the letter onto the CAR's axes, which
the gauges settled and which is exactly true only while a fixture is square to the car. A
dashboard is. A door on the side of a bus, yawed 90 degrees, is not - so the bus's doors came out
opening sideways with one letter and lying flat like a shelf with the other. Both letters name
horizontal axes of the car; neither names the hinge.

THE PANEL KNOWS. A door is a flat rectangle hung on an edge, and it is always the LONG one: a bus
leaf 2.36 m tall by 0.91 wide hinges on the 2.36, a tailgate wider than it is tall hinges on its
width. That needs nothing from the fixture's rotation - which is the fragile part, since it
depends entirely on how the fixture was built and placed - and nothing from the marker either.

WHAT IS ASSERTED. That the rule finds the long edge of the bus's real door (read out of the
exported model when it is here, and from its measured dimensions when it is not); that it REFUSES
anything that is not a flat rectangle, falling back to the marker's own axis; and that the refusal
thresholds are the ones the C++ ships.
"""
import io
import math
import os
import re
import struct
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import localpaths  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
WRITER = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Kn5Writer.cpp')

#: The bus's door, measured out of its own exported model: 1254 vertices whose long edge is
#: vertical in the car. The model is not in the repo, so the panel is rebuilt here at the same
#: size and orientation, and the real one is used instead when that export is on this machine.
BUS_DOOR = dict(long_edge=2.36, across=0.91, thick=0.04)
BUS_MODEL = os.path.join(localpaths.EXPORTS, 'Djadania Maharashtra Grand Cruiser', 'model.kn5')


def cpp_number(pattern, what):
    source = io.open(WRITER, encoding='utf-8-sig').read()
    found = re.search(pattern, source)
    if found is None:
        raise SystemExit('FAIL: %s is not in Kn5Writer.cpp any more' % what)
    return float(found.group(1))


def hinge_of(points, flat_ratio, long_ratio):
    """HingeAxisOfPanel, mirrored: the panel's own three directions, longest first.

    All three come from ONE decomposition. Taking the long edge and then measuring the other
    two along any old perpendicular pair is what made a door mounted at 45 degrees read as
    0.67 by 0.67 instead of 0.91 by 0.04 - not flat, refused, for being mounted at an angle.
    """
    n = len(points)
    mean = [sum(p[a] for p in points) / n for a in range(3)]
    cov = [[sum((p[a] - mean[a]) * (p[b] - mean[b]) for p in points) for b in range(3)]
           for a in range(3)]

    #: numpy is not a dependency of these tools, so Jacobi by hand, as the C++ does it
    a = [row[:] for row in cov]
    v = [[1.0 if i == j else 0.0 for j in range(3)] for i in range(3)]

    for _ in range(24):
        p, q = 0, 1
        biggest = abs(a[0][1])

        if abs(a[0][2]) > biggest:
            biggest, p, q = abs(a[0][2]), 0, 2
        if abs(a[1][2]) > biggest:
            biggest, p, q = abs(a[1][2]), 1, 2
        if biggest < 1e-14:
            break

        theta = 0.5 * math.atan2(2.0 * a[p][q], a[q][q] - a[p][p])
        c, s = math.cos(theta), math.sin(theta)

        for k in range(3):
            akp, akq = a[k][p], a[k][q]
            a[k][p], a[k][q] = c * akp - s * akq, s * akp + c * akq

        for k in range(3):
            apk, aqk = a[p][k], a[q][k]
            a[p][k], a[q][k] = c * apk - s * aqk, s * apk + c * aqk
            vkp, vkq = v[k][p], v[k][q]
            v[k][p], v[k][q] = c * vkp - s * vkq, s * vkp + c * vkq

    order = sorted(range(3), key=lambda i: -a[i][i])
    axis = [v[k][order[0]] for k in range(3)]

    extents = []

    for d in range(3):
        direction = [v[k][order[d]] for k in range(3)]
        along = [sum(p[k] * direction[k] for k in range(3)) for p in points]
        extents.append(max(along) - min(along))

    if extents[2] > extents[1] * flat_ratio or extents[0] < extents[1] * long_ratio:
        return None, extents

    if axis[1] < -0.01 or (abs(axis[1]) <= 0.01 and axis[2] < 0.0):
        axis = [-x for x in axis]

    return axis, extents


def slab(long_edge, across, thick, turn=0.0):
    """A rectangular panel's corners and edge midpoints, optionally yawed, with its long edge
    UP - the shape of a door."""
    points = []
    steps = (-0.5, -0.25, 0.0, 0.25, 0.5)

    for a in steps:
        for b in steps:
            for c in (-0.5, 0.5):
                x, y, z = c * thick, a * long_edge, b * across
                points.append((x * math.cos(turn) - z * math.sin(turn), y,
                               x * math.sin(turn) + z * math.cos(turn)))

    return points


def door_from_model():
    """The bus's real door, if that export is on this machine."""
    if not os.path.isfile(BUS_MODEL):
        return None

    sys.path.insert(0, HERE)
    import kn5read

    blob = open(BUS_MODEL, 'rb').read()
    r = kn5read.Reader(blob)

    if r.take(6) != b'sc6969':
        return None

    version = r.i32()

    if version > 5:
        r.i32()

    for _ in range(r.i32()):
        r.i32()
        r.string()
        r.take(r.i32())

    for _ in range(r.i32()):
        r.string()
        r.string()
        r.i16()

        if version > 4:
            r.i32()

        for _ in range(r.i32()):
            r.string()
            r.f32()
            r.take(36)

        for _ in range(r.i32()):
            r.string()
            r.i32()
            r.string()

    points = []
    basis = []

    def node(parents):
        kind = r.i32()
        name = r.string()
        children = r.i32()
        r.take(1)

        if kind == 1:
            m = [r.f32() for _ in range(16)]

            if name == 'PBRAKE':
                basis.extend([(m[0], m[1], m[2]), (m[4], m[5], m[6]), (m[8], m[9], m[10])])
        elif kind in (2, 3):
            r.take(3)

            if kind == 3:
                for _ in range(r.i32()):
                    r.string()
                    r.take(64)

            stride = 44 if kind == 2 else 76
            count = r.i32()
            raw = r.take(count * stride)

            if parents and parents[-1] == 'PBRAKE' and count:
                points.extend(struct.unpack_from('<3f', raw, v * stride) for v in range(count))

            r.take(r.i32() * 2)
            r.i32()
            r.take(29 if kind == 2 else 12)

        for _ in range(children):
            node(parents + [name])

    node([])
    return (points, basis) if points and len(basis) == 3 else None


def main():
    flat = cpp_number(r'thin > across \* ([\d.]+)f', 'the flatness threshold')
    longer = cpp_number(r'longEdge < across \* ([\d.]+)f', 'the long-edge threshold')
    fails = 0

    def check(ok, text):
        nonlocal fails
        fails += not ok
        print('  %-4s %s' % ('ok' if ok else 'FAIL', text))

    print('the bus door, at the size its own model measures')

    for turn in (0.0, math.pi / 2, math.pi / 4):
        axis, extents = hinge_of(slab(BUS_DOOR['long_edge'], BUS_DOOR['across'],
                                      BUS_DOOR['thick'], turn), flat, longer)
        ok = axis is not None and abs(axis[1]) > 0.99
        fails += not ok
        print('  %-4s yawed %3.0f degrees: hinge (%+.2f, %+.2f, %+.2f), %.2f m along it'
              % ('ok' if ok else 'FAIL', math.degrees(turn),
                 axis[0] if axis else 0, axis[1] if axis else 0, axis[2] if axis else 0,
                 extents[0]))

    #: THE POINT OF THE WHOLE RULE: the answer does not move when the fixture does.
    print('  --   the fixture\'s own rotation never enters into it, which is what makes this'
          ' survive however a fixture was built')

    real = door_from_model()

    if real:
        points, basis = real
        axis, extents = hinge_of(points, flat, longer)
        #: THE NODE'S FRAME IS NOT THE CAR'S. The vertices under a turning node are expressed
        #: in that node's own axes, so the answer has to come back through its basis before it
        #: can be called vertical - as a combination OF those axes, not a projection onto them.
        #: The door is upright in the world, which is what says which of the two is right.
        in_car = [sum(axis[k] * basis[k][j] for k in range(3)) for j in range(3)]
        check(axis is not None and abs(in_car[1]) > 0.99,
              "the real door's %d vertices: hinge (%+.2f, %+.2f, %+.2f) in the car, %.2f x"
              ' %.2f x %.2f m' % (len(points), in_car[0], in_car[1], in_car[2],
                                  extents[0], extents[1], extents[2]))
    else:
        print('  --   that export is not on this machine, so the measured size above stands')

    print('\na tailgate - wider than it is tall - hinges on its width')
    axis, extents = hinge_of(slab(1.40, 0.70, 0.04), flat, longer)
    check(axis is not None and extents[0] > extents[1],
          'hinge along the %.2f m edge, not the %.2f' % (extents[0], extents[1]))

    print('\nand what it refuses, falling back to the marker')
    axis, extents = hinge_of(slab(1.00, 0.95, 0.03), flat, longer)
    check(axis is None, 'a panel within 5% of square has no long edge to speak of')

    axis, extents = hinge_of(slab(0.40, 0.30, 0.25), flat, longer)
    check(axis is None, 'a part 25 cm thick is not a panel')

    axis, extents = hinge_of(slab(1.20, 1.00, 0.30), flat, longer)
    check(axis is None, 'nor is a slab that is a third as thick as it is wide')

    print('\nthe thresholds, read out of the C++')
    check(0.0 < flat <= 0.35,
          'flat means thinner than %.0f%% of its width' % (flat * 100))
    check(1.05 <= longer <= 1.5,
          'and long means at least %.2f times its width' % longer)

    print('\n%s' % ('all checks passed' if fails == 0 else 'FAILED %d check(s)' % fails))
    return 1 if fails else 0


if __name__ == '__main__':
    raise SystemExit(main())
