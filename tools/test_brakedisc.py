"""Check that a brake disc spins about its own centre.

    python test_brakedisc.py

WHY. Reported 2026-09-22: on some cars the disc does not seem to turn about its centre and looks
unbalanced. It was every car. Fitting a circle to the rotor's outer edge in the plane it turns in
puts its centre 1.6 to 3.4 mm off the wheel's axis, always the same way, and always about 1.7% of
that disc's own radius - the Beret's rotor is round to a tenth of a millimetre and still 1.9 mm
off centre, so it is the placement and not the mesh. The tyre and the rim measure dead zero, so
the wheel node is right; the hub and the caliper are off by the same small amount but hang on
SUSP_xx and never turn, so only the disc shows it.

The exporter now puts each corner's rotor back on the axle (see RebaseCorners). This measures
every installed export: a car exported since the fix - its geometry report says so - has to be
concentric, and anything older is printed for comparison so the difference is visible rather than
asserted.
"""
import glob
import io
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

MANAGER = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'ExportManager.cpp')
CARS = 'D:/SteamLibrary/steamapps/common/assettocorsa/content/cars'
#: the line the fix writes into the geometry report, which is how an export is dated
MARKER = 'brake discs:'
#: and the line that says the hub now turns with its disc
HUB_MARKER = 'their hubs turn with them'
WRITER = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Kn5Writer.cpp')


def discs(path, want='DISC'):
    """Every mesh in a kn5 whose name holds `want`, as (the node it hangs on, its vertices)."""
    d = open(path, 'rb').read()
    at = [6]

    def i32():
        v = struct.unpack_from('<i', d, at[0])[0]
        at[0] += 4
        return v

    def s():
        n = i32()
        v = d[at[0]:at[0] + n].decode('utf-8', 'replace')
        at[0] += n
        return v

    def take(n):
        v = d[at[0]:at[0] + n]
        at[0] += n
        return v

    take(0)
    ver = i32()
    if ver > 5:
        i32()
    for _ in range(i32()):
        i32()
        s()
        take(i32())
    for _ in range(i32()):
        s()
        s()
        take(2)
        if ver > 4:
            i32()
        for _ in range(i32()):
            s()
            take(4)
            take(36)
        for _ in range(i32()):
            s()
            i32()
            s()

    found = []

    def node(parent=None):
        kind = i32()
        name = s()
        kids = i32()
        take(1)
        if kind == 1:
            take(64)
        elif kind in (2, 3):
            take(3)
            if kind == 3:
                for _ in range(i32()):
                    s()
                    take(64)
            count = i32()
            stride = 44 if kind == 2 else 76
            blob = take(count * stride)
            indices = i32()
            take(indices * 2)
            i32()
            take(29 if kind == 2 else 12)
            if want in name.upper() and count:
                found.append((parent, [struct.unpack_from('<3f', blob, k * stride)
                                       for k in range(count)]))
        for _ in range(kids):
            node(name if kind == 1 else parent)

    node()
    return found


def eccentricity(points):
    """How far the ring's centre is from the axis, and its radius, in the plane it turns in."""
    lo = [min(p[k] for p in points) for k in (1, 2)]
    hi = [max(p[k] for p in points) for k in (1, 2)]
    centre = [(lo[k] + hi[k]) / 2.0 for k in range(2)]
    radius = max(hi[0] - lo[0], hi[1] - lo[1]) / 2.0
    return (centre[0] ** 2 + centre[1] ** 2) ** 0.5, radius


def main():
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    print('what the exporter does about it')

    cpp = io.open(MANAGER, encoding='utf-8-sig').read()
    block = cpp[cpp.index('//A ROTOR IS CONCENTRIC WITH THE AXLE'):]
    block = block[:block.index('\n}\n')]
    #the caliper fit follows in the same function and is test_caliperfit.py's to check
    if '//THE CALIPER, OPENED TO FIT ITS DISC.' in block:
        block = block[:block.index('//THE CALIPER, OPENED TO FIT ITS DISC.')]

    check('part.name.find("DISC")' in block and 'm_Model.wheels[c]' in block,
          'the rotor is centred')
    shifted = block[block.index('const float shift[2]'):]
    check('part.name.find("HUB")' in shifted and 'CALIPER' not in shifted,
          'and its hub goes with it, turning about the same centre - the caliper never turns')
    check('part.vertices[v].py += shift[0];' in block
          and 'part.vertices[v].pz += shift[1];' in block
          and 'px' not in block.split('shift[0];')[1].split('}')[0],
          'across the plane it spins in, and not along the axle')
    check(block.count('for (int c = 0; c < 4; c++)') == 1
          and block.index('const float shift[2]') > block.index('for (size_t i = 0'),
          'one shift per corner, measured over every chunk of that corner\'s disc together')

    #THE HUB TURNS. Reported still wrong 2026-09-26 after the rotor was recentred: the rotor was
    #round, centred and flat, and the hub - Automation's disc hat, hub flange and nut - stood still
    #on SUSP_xx while the wheel and its lug nuts went round it.
    writer = io.open(WRITER, encoding='utf-8-sig').read()

    def lambda_body(name):
        at = writer.index('auto %s = [](const std::string& n)' % name)
        return writer[at:writer.index('};', at)]

    for spins, still in (('isDisc', 'isCorner'), ('isDiscMesh', 'isCornerMesh')):
        check('"HUB"' in lambda_body(spins) and '"DISC"' in lambda_body(spins)
              and '"HUB"' not in lambda_body(still) and '"CALIPER"' in lambda_body(still),
              'the writer\'s %s/%s: the hub turns on DISC_xx, only the caliper stays on SUSP_xx'
              % (spins, still))

    print()
    print('the hub is a hub, on every installed car - round, on the axle, half the disc')

    for folder in sorted(glob.glob(os.path.join(CARS, 'Djadania*'))):
        model = os.path.join(folder, 'model.kn5')
        report = os.path.join(folder, 'geometry_report.txt')
        if not os.path.exists(model):
            continue
        try:
            rotor = [pts for node, pts in discs(model) if node and node.endswith('LF')]
            hub = [(node, pts) for node, pts in discs(model, 'HUB')
                   if node and node.endswith('LF')]
        except Exception:                                         # noqa: BLE001
            continue
        if not rotor or not hub:
            continue
        disc_r = max(max((p[1] ** 2 + p[2] ** 2) ** 0.5 for p in pts) for pts in rotor)
        node, biggest = max(hub, key=lambda h: max((p[1] ** 2 + p[2] ** 2) ** 0.5 for p in h[1]))
        hub_r = max((p[1] ** 2 + p[2] ** 2) ** 0.5 for p in biggest)
        off, _r = eccentricity(biggest)
        name = os.path.basename(folder)[:40]
        print('     %-40s hub %.3f m = %.2f of the disc, %.1f mm off the axle, on %s'
              % (name, hub_r, hub_r / disc_r, off * 1000, node))
        check(0.35 < hub_r / disc_r < 0.7 and off < 0.06 * disc_r,
              '  so it is part of what spins - not an upright, which would reach well past it')
        dated = os.path.exists(report) and HUB_MARKER in io.open(
            report, encoding='utf-8', errors='replace').read()
        if dated:
            check(node.startswith('DISC_'), '  exported since the fix, and it turns with the disc')

    print()
    print('and what the installed cars measure')

    fixed, old = [], []

    for folder in sorted(glob.glob(os.path.join(CARS, 'Djadania*'))):
        model = os.path.join(folder, 'model.kn5')
        report = os.path.join(folder, 'geometry_report.txt')
        if not os.path.exists(model):
            continue
        try:
            found = [points for _node, points in discs(model)]
        except Exception:                                         # noqa: BLE001
            continue
        if not found:
            continue
        worst = max(eccentricity(one) for one in found)
        share = worst[0] / worst[1] * 100.0 if worst[1] > 0 else 0.0
        dated = os.path.exists(report) and MARKER in io.open(
            report, encoding='utf-8', errors='replace').read()
        (fixed if dated else old).append((share, worst[0], os.path.basename(folder)))

    for share, off, name in sorted(old, reverse=True)[:6]:
        print('     %-42s %.1f mm off, %.1f%% of the radius   (exported before the fix)'
              % (name[:42], off * 1000, share))

    if old:
        print('     ... %d cars exported before the fix, worst %.1f%% of the radius'
              % (len(old), max(s for s, _o, _n in old)))
        check(max(s for s, _o, _n in old) > 1.0,
              'the fault is real and measurable on the cars that are installed')

    for share, off, name in sorted(fixed, reverse=True):
        print('     %-42s %.2f mm off, %.2f%% of the radius' % (name[:42], off * 1000, share))
        check(share < 0.5, '%s: exported since the fix, and its rotor is on the axle' % name[:38])

    if not fixed:
        print('  (nothing has been exported since the fix yet - re-export a car and this '
              'starts checking it)')

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
