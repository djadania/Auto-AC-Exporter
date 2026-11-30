"""Check that the caliper is opened to fit its disc, so the disc no longer runs through it.

    python test_caliperfit.py

WHY. Reported 2026-09-22 and again 2026-09-26: the disc "clips through the caliper at certain
points in the rotation". A probe in the game showed AC turns DISC_xx exactly about its own axis and
the rotor is round, flat and centred - so it is not the spin, it is the fit. Automation's pads sit
0.5 to 5.7 mm apart around a disc 9 to 26 mm thick, off its centre, and the discs are vented, so
vane after vane sweeps through the pads and the caliper body as the wheel turns.

RebaseCorners now splits each caliper at the gap between its pads, moves each half out until its
pad face stands clear of the disc, leaves the bracket in the bore where it bolts on, and drops the
faces that would still run through the disc. This mirrors that - its constants read out of the C++
- on every installed export, and measures what the spinning disc passes through before and after.
"""
import glob
import io
import math
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
MANAGER = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'ExportManager.cpp')
CARS = 'D:/SteamLibrary/steamapps/common/assettocorsa/content/cars'


def corner_meshes(path, corner):
    """Each mesh of one corner's wheel, disc and upright, in that corner's own frame."""
    d = open(path, 'rb').read()
    at = [6]

    def i32():
        v = struct.unpack_from('<i', d, at[0])[0]
        at[0] += 4
        return v

    def st():
        n = i32()
        v = d[at[0]:at[0] + n].decode('utf-8', 'replace')
        at[0] += n
        return v

    def take(n):
        v = d[at[0]:at[0] + n]
        at[0] += n
        return v

    ver = i32()
    if ver > 5:
        i32()
    for _ in range(i32()):
        i32(); st(); take(i32())
    for _ in range(i32()):
        st(); st(); take(2)
        if ver > 4:
            i32()
        for _ in range(i32()):
            st(); take(40)
        for _ in range(i32()):
            st(); i32(); st()

    found = []

    def node(owner):
        kind = i32(); name = st(); kids = i32(); take(1)
        here = owner
        if kind == 1:
            take(64)
            if name in ('WHEEL_' + corner, 'DISC_' + corner, 'SUSP_' + corner):
                here = name
        else:
            take(3)
            if kind == 3:
                for _ in range(i32()):
                    st(); take(64)
            count = i32()
            stride = 44 if kind == 2 else 76
            blob = take(count * stride)
            n = i32()
            idx = list(struct.unpack_from('<%dH' % n, take(n * 2)))
            i32()
            take(29 if kind == 2 else 12)
            if owner is not None:
                found.append(dict(name=name, pts=[struct.unpack_from('<3f', blob, k * stride)
                                                  for k in range(count)], idx=idx))
        for _ in range(kids):
            node(here)

    node(None)
    return found


def constants():
    cpp = io.open(MANAGER, encoding='utf-8-sig').read()
    block = cpp[cpp.index('//THE CALIPER, OPENED TO FIT ITS DISC.'):]
    block = block[:block.index('\n}\n')]
    return {k: float(v) for k, v in re.findall(r'const float ([A-Z]+) = ([0-9.]+)f;', block)}, block, cpp


def fit(meshes, K):
    """The mirror of the C++: returns (moved calipers, low, high, split) or None."""
    disc = [p for m in meshes if 'DISC' in m['name'].upper() for p in m['pts']]
    cal = [m for m in meshes if 'CALIPER' in m['name'].upper()]
    if not disc or not cal:
        return None
    dlo, dhi = min(p[0] for p in disc), max(p[0] for p in disc)
    rin = min(math.hypot(p[1], p[2]) for p in disc)
    rout = max(math.hypot(p[1], p[2]) for p in disc)
    xs = sorted(p[0] for m in cal for p in m['pts'] if rin < math.hypot(p[1], p[2]) < rout)
    if len(xs) < 20:
        return None
    import bisect
    best = None
    for a, b in zip(xs, xs[1:]):
        mid = (a + b) / 2
        if not b > a or mid < dlo or mid > dhi:
            continue
        below = bisect.bisect_right(xs, a) - bisect.bisect_left(xs, a - K['PADREACH'])
        above = bisect.bisect_right(xs, b + K['PADREACH']) - bisect.bisect_left(xs, b)
        if below < 10 or above < 10:
            continue
        if best is None or b - a > best[1] - best[0]:
            best = (a, b)
    if best is None:
        return None
    glo, ghi = best
    split = (glo + ghi) / 2
    low = min(0.0, (dlo - K['CLEAR']) - glo)
    high = max(0.0, (dhi + K['CLEAR']) - ghi)
    if -low > K['MOST'] or high > K['MOST'] or (low == 0 and high == 0):
        return None
    out, dropped = [], 0
    for m in cal:
        pts = []
        for p in m['pts']:
            if math.hypot(p[1], p[2]) < rin - K['KEEP']:
                pts.append(p)
                continue
            pts.append((p[0] + (low if p[0] < split else high), p[1], p[2]))
        kept = []
        for t in range(0, len(m['idx']) - 2, 3):
            tri = [pts[m['idx'][t + k]] for k in range(3)]
            probes = [tuple(sum(v[k] for v in tri) / 3 for k in range(3))]
            for i in range(3):
                a, b = tri[i], tri[(i + 1) % 3]
                probes.append(tuple((a[k] + b[k]) / 2 for k in range(3)))
            if any(rin < math.hypot(q[1], q[2]) < rout and dlo + K['SKIN'] < q[0] < dhi - K['SKIN']
                   for q in probes):
                dropped += 1
                continue
            kept.extend(m['idx'][t:t + 3])
        out.append(dict(name=m['name'], pts=pts, idx=kept, old=m['pts']))
    return dict(cal=out, low=low, high=high, split=split, dlo=dlo, dhi=dhi, rin=rin, rout=rout,
                dropped=dropped, gap=ghi - glo)


def inside(cal, dlo, dhi, rin, rout, depths=None):
    """How much caliper surface lies inside the spinning disc - samples over every face."""
    hits = 0
    for m in cal:
        pts, idx = m['pts'], m['idx']
        for t in range(0, len(idx) - 2, 3):
            a, b, c = pts[idx[t]], pts[idx[t + 1]], pts[idx[t + 2]]
            for i in range(5):
                for j in range(5 - i):
                    u, v = i / 4.0, j / 4.0
                    w = 1 - u - v
                    p = [a[k] * w + b[k] * u + c[k] * v for k in range(3)]
                    r = math.hypot(p[1], p[2])
                    if rin < r < rout and dlo + 0.0003 < p[0] < dhi - 0.0003:
                        hits += 1
                        if depths is not None:
                            depths.append(rout - r)
    return hits


def main():
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    K, block, cpp = constants()
    print('the constants, read out of RebaseCorners: %s' % ', '.join('%s %g' % kv for kv in sorted(K.items())))
    check(set(K) == {'CLEAR', 'PADREACH', 'KEEP', 'MOST', 'SKIN'}, 'all five are there')
    check(cpp.index('//THE CALIPER, OPENED TO FIT ITS DISC.') > cpp.index('//A ROTOR IS CONCENTRIC WITH THE AXLE'),
          'it runs after the disc is recentred, so it fits the disc where it will actually spin')
    check('p.px += p.px < split ? low : high;' in block and 'rin - KEEP' in block,
          'each half moves as a whole, and the bracket in the bore stays put')
    check("low = low < 0.0f ? low : 0.0f;" in block and "high = high > 0.0f ? high : 0.0f;" in block,
          'a half only ever moves away from the disc')
    check('const AuExpKn5::Vertex& b = *tri[(k + 1) % 3];' in block and 'probe[3][0]' in block,
          'a face goes if its centre OR any edge middle is inside the disc - as mirrored here')

    print()
    print('on every installed corner')

    tried = 0
    for folder in sorted(glob.glob(os.path.join(CARS, 'Djadania*'))):
        model = os.path.join(folder, 'model.kn5')
        if not os.path.exists(model):
            continue
        for corner in ('LF', 'LR'):
            try:
                meshes = corner_meshes(model, corner)
            except Exception:                                     # noqa: BLE001
                continue
            got = fit(meshes, K)
            if got is None:
                continue
            tried += 1
            cal_before = [m for m in meshes if 'CALIPER' in m['name'].upper()]
            args = (got['dlo'], got['dhi'], got['rin'], got['rout'])
            before = inside(cal_before, *args)
            depths = []
            after = inside(got['cal'], *args, depths=depths)
            outboard = got['high'] if corner[0] == 'L' else -got['low']
            inboard = -got['low'] if corner[0] == 'L' else got['high']
            name = os.path.basename(folder)[:34]
            print('     %-34s %s  disc %4.1f mm, pads %3.1f apart: out %+4.1f / in %+5.1f mm, '
                  'inside the disc %5d -> %d'
                  % (name, corner, (got['dhi'] - got['dlo']) * 1000, got['gap'] * 1000,
                     outboard * 1000, -inboard * 1000, before, after))
            #What survives is at most a sample or two grazing the rim where the bridge arches over it,
            #against thousands before - never the pads or the body the disc used to run through
            if before == 0:
                #EXPORTED SINCE THE FIX: the exporter already opened this caliper, so there is
                #nothing inside the disc to begin with - which is the result this test exists for
                check(True, '  exported since the fix: nothing of the caliper is inside the disc')
                continue
            check(after <= 5 and all(dd <= 0.002 for dd in depths),
                  '  the disc now runs clear: %.1f%% of it gone, what is left no deeper than %.1f mm '
                  'into the rim' % (100.0 - 100.0 * after / before, max(depths or [0]) * 1000))
            check(outboard <= 0.010, '  and the half seen through the spokes moved no more than 10 mm')
            bore = [(o, n) for m in got['cal'] for o, n in zip(m['old'], m['pts'])
                    if math.hypot(o[1], o[2]) < got['rin'] - K['KEEP']]
            check(all(o == n for o, n in bore), '  the bracket in the bore did not move (%d vertices)' % len(bore))

    check(tried >= 4, 'and it found calipers to fit on enough corners to mean something (%d)' % tried)

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
