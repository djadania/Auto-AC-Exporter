"""Check a turning part is pivoted ON ITSELF, not a body correction away from itself.

    python test_proppivot.py

WHY. A needle, a spinner and a steering wheel each hang off a node that AC turns, and the node
has to sit at the part's own hub. Two candidates are available: the fixture list's own mount and
the matched mesh's placement. Both arrive in Automation's own space and units - the caller adds
BODY's lift and Z shift to whichever comes back - but the mesh branch SUBTRACTED those two first,
as though the placement were already in AC's space. That drops the pivot by the body lift and
pushes it forward by bodyShiftZ, and the part then swings around a point that far away instead of
turning on the spot.

MEASURED IN TWO EXPORTED MODELS, which is what the numbers below are:

    bus, ARROW_RPM      28.2 cm out   lift 13.6, shift 25.3   (sqrt of those two is 28.7)
    bus, STEER_HR       24.2 cm out   the same
    2000R, STEER_HR     14.9 cm out   lift 13.6, no shift - exactly the lift, on a second car

Reported as a tacho needle sitting beside its dial rather than on it - at 1500 rpm that marker
turns 109 degrees, so a 28 cm arm swings the blade right off the face.

The datum test that chose between the two candidates could not settle either car (the bus reads
a 1.6 cm gap against a 13.6 cm lift, the 2000R 21.3 against 13.6), so both fell to a branch
written for a third car. It is replaced here by asking the part: when the two candidates disagree
by more than a template offset, the one nearer the geometry wins.
"""
import io
import os

HERE = os.path.dirname(os.path.abspath(__file__))
CPP = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Kn5Writer.cpp')

#: Both cars, every figure read out of that car's own geometry_report.txt and model.kn5.
#: Positions are in Automation's own space - the space the vertices are in - in metres.
CARS = [
    dict(car='Maharashtra Grand Cruiser', part='ARROW_RPM',
         #: fixture list entry 103: lateral 70.45, forward 570.93, up 135.71
         from_list=(0.7045, 1.3571, 5.7093),
         #: mesh placement 150: lateral 70.45, up 137.31, forward 570.93
         from_mesh=(0.7045, 1.3731, 5.7093),
         #: where the needle's own vertices are, read back out of the exported model
         geometry=(0.7244, 1.3517, 5.7061),
         lift=0.136013, shift=-0.253396, shipped_miss=0.282, on_part=True),
    dict(car='Maharashtra Grand Cruiser', part='STEER_HR',
         #: fixture list entry 95: lateral 77.45, forward 542.395, up 142.601
         from_list=(0.7745, 1.42601, 5.42395),
         #: mesh placement 142: lateral 77.45, up 144.20, forward 542.39
         from_mesh=(0.7745, 1.4420, 5.4239),
         #: the wheel's own rim, out of the model: 39 cm across and 11 cm thick, so its middle
         #: really is its hub
         geometry=(0.7745, 1.4016, 5.4553),
         lift=0.136013, shift=-0.253396, shipped_miss=0.242, on_part=True),
    #: THE 2000R IS HERE FOR THE ARITHMETIC ONLY. Its steering marker points at a mirrored
    #: DEFORMATION fixture measuring 90 x 55 x 8 cm - whatever that is, it is not a wheel, so
    #: the middle of it says nothing about where a hub belongs. What it can still show is that
    #: the old rule's miss is exactly the body lift, on a second car and a different part.
    dict(car='Bweb 2000R Max Turbo', part='STEER_HR',
         from_list=(0.7943, 0.13077, 1.18845),
         from_mesh=(0.7943, 0.3442, 1.1880),
         geometry=(0.6673, 0.2844, 1.1709),
         lift=0.136096, shift=0.0, shipped_miss=0.149, on_part=False),
]

#: A pivot further than this from the middle of the part is not a pivot. A needle's hub sits at
#: one end of its blade and a wheel's mesh may carry its column, so a few cm is ordinary.
ON_THE_PART = 0.05


def distance(a, b):
    return sum((a[k] - b[k]) ** 2 for k in range(3)) ** 0.5


def chosen(from_list, from_mesh, geometry, lists_agree):
    """The shipped rule, mirrored. Returns (pivot, which)."""
    if distance(from_list, from_mesh) > lists_agree:
        if distance(from_mesh, geometry) < distance(from_list, geometry):
            return from_mesh, 'mesh placement'
    return from_list, 'fixture list'


def old_rule(from_list, from_mesh, lift, shift, datum_gap_agrees):
    """What shipped before: the mesh placement with BODY's offsets taken off it."""
    if not datum_gap_agrees:
        return (from_mesh[0], from_mesh[1] - lift, from_mesh[2] - shift)
    return from_list


def cpp_constant(name):
    source = io.open(CPP, encoding='utf-8-sig').read()
    import re
    found = re.search(r'const float %s = ([\d.]+)f;' % name, source)
    if found is None:
        raise SystemExit('FAIL: %s is not in Kn5Writer.cpp any more' % name)
    return float(found.group(1))


def main():
    source = io.open(CPP, encoding='utf-8-sig').read()
    lists_agree = cpp_constant('LISTS_AGREE')
    fails = 0

    def check(ok, text):
        nonlocal fails
        fails += not ok
        print('  %-4s %s' % ('ok' if ok else 'FAIL', text))

    print('the writer')
    check('out[1] = my - bodyOffsetY;' not in source,
          'the mesh placement is no longer lowered by the body lift')
    check('out[2] = mz - geometry.bodyShiftZ;' not in source,
          'nor moved forward by bodyShiftZ - both candidates are in one space')
    check('PartsCentre(pieces, centre)' in source,
          'and the part itself is asked when the two candidates disagree')

    for row in CARS:
        print('\n%s, %s' % (row['car'], row['part']))
        pivot, which = chosen(row['from_list'], row['from_mesh'], row['geometry'], lists_agree)
        miss = distance(pivot, row['geometry'])

        old = old_rule(row['from_list'], row['from_mesh'], row['lift'], row['shift'], False)
        old_miss = distance(old, row['geometry'])

        check(abs(old_miss - row['shipped_miss']) < 0.02,
              'the old rule put the pivot %.1f cm away, which is what the model measures (%.1f)'
              % (old_miss * 100, row['shipped_miss'] * 100))
        check(miss < old_miss,
              'the new one takes the %s, %.1f cm away' % (which, miss * 100))
        if row['on_part']:
            check(miss <= ON_THE_PART,
                  'which is on the part (%.1f cm, and %.0f cm is the most a hub can honestly be)'
                  % (miss * 100, ON_THE_PART * 100))
        else:
            print('  --   %.1f cm from the middle of a part that is not a wheel - see the note'
                  % (miss * 100))

    print('\nthe rule itself')
    #: The gauge car, whose hubs land on the fixture list exactly: the two candidates sit a few
    #: mm apart, and the exact one has to keep winning or that car regresses by those mm.
    near_list = (1.0, 1.0, 1.0)
    near_mesh = (1.004, 1.0, 1.0)
    pivot, which = chosen(near_list, near_mesh, (1.002, 1.0, 1.0), lists_agree)
    check(which == 'fixture list',
          'two candidates 4 mm apart: the fixture list still wins, even sitting further from the'
          ' middle of the part')

    #: The Rolypoly, whose fixture list is 73 cm out: the geometry has to overrule it.
    far_list = (1.0, 0.27, 1.0)
    far_mesh = (1.0, 1.0, 1.0)
    pivot, which = chosen(far_list, far_mesh, (1.0, 1.01, 1.0), lists_agree)
    check(which == 'mesh placement',
          'a fixture list 73 cm from the geometry loses to a placement sitting on it')

    #: and a part with no geometry at all cannot be measured - the historical default stands
    check(chosen((1.0, 1.0, 1.0), (1.0, 2.0, 1.0), (1.0, 1.0, 1.0), lists_agree)[1]
          == 'fixture list',
          'with the geometry on the list, the list wins')

    print('\n%s' % ('all checks passed' if fails == 0 else 'FAILED %d check(s)' % fails))
    return 1 if fails else 0


if __name__ == '__main__':
    raise SystemExit(main())
