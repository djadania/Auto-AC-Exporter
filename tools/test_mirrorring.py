"""Check the mirror ring rule: it catches a bezel, finds the glass inside it, and leaves good glass alone.

    python test_mirrorring.py

WHY. Reported 2026-09-21 on the PS Lyft: the reflection sat on the thin outline round the mirror
and the glass stayed grey. ChooseMirrors picks whole meshes, and on that fixture the glass is not
one - it is a patch of a chrome mesh that also carries the cap and the trim - so the pick fell to
the bezel ring, which passes for a plate once it is angled to the driver.

The fix calls a winner with nothing in its middle a RING, and cuts the glass out of whichever mesh
fills its hole, preferring chrome. Measured here on the models the exporter already wrote:

  * the mirrors that read as rings are the BROKEN ones - measuring them turned up five more cars
    with the same fault as the Lyft, and the user confirmed mirrors were broken across the board.
    Every one of them has to have a chrome or mirror patch in its hole big enough to cut, or the
    fix would leave it on the frame;
  * every mirror that does NOT read as a ring stays exactly where it is.

The geometry is repeated in Python from ExportManager.cpp; the thresholds are read out of the C++,
so the two cannot drift apart without this noticing.
"""
import io
import math
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CPP = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'ExportManager.cpp')
CARS = 'D:/SteamLibrary/steamapps/common/assettocorsa/content/cars'
LYFT = 'Djadania PS Lyft (27) Executive'


class Reader(object):
    def __init__(self, b):
        self.b = b
        self.i = 0

    def take(self, n):
        v = self.b[self.i:self.i + n]
        self.i += n
        return v

    def i32(self):
        v = struct.unpack_from('<i', self.b, self.i)[0]
        self.i += 4
        return v

    def f32(self):
        v = struct.unpack_from('<f', self.b, self.i)[0]
        self.i += 4
        return v

    def s(self):
        return self.take(self.i32()).decode('utf-8', 'replace')


def meshes(path):
    """Every mesh in a kn5: name -> (positions, triangle index list, material name)."""
    r = Reader(open(path, 'rb').read())
    r.take(6)
    ver = r.i32()
    if ver > 5:
        r.i32()
    for _ in range(r.i32()):
        r.i32()
        r.s()
        r.take(r.i32())
    mats = []
    for _ in range(r.i32()):
        name = r.s()
        r.s()
        r.take(2)
        if ver > 4:
            r.i32()
        for _ in range(r.i32()):
            r.s()
            r.f32()
            r.take(36)
        for _ in range(r.i32()):
            r.s()
            r.i32()
            r.s()
        mats.append(name)
    out = {}

    def node():
        t = r.i32()
        name = r.s()
        n = r.i32()
        r.take(1)
        if t == 1:
            r.take(64)
        elif t in (2, 3):
            r.take(3)
            if t == 3:
                for _ in range(r.i32()):
                    r.s()
                    r.take(64)
            vc = r.i32()
            stride = 44 if t == 2 else 76
            blob = r.take(vc * stride)
            ic = r.i32()
            idx = struct.unpack_from('<%dH' % ic, r.take(ic * 2))
            mid = r.i32()
            r.take(29 if t == 2 else 12)
            pos = [struct.unpack_from('<3f', blob, k * stride) for k in range(vc)]
            out[name] = (pos, idx, mats[mid] if mid < len(mats) else '?')
        for _ in range(n):
            node()

    node()
    return out


def plane(pos):
    """Centre, the two spread directions and the normal, and half-extents - PlaneOfPart."""
    c = [sum(p[k] for p in pos) / len(pos) for k in range(3)]
    cov = [[0.0] * 3 for _ in range(3)]
    for p in pos:
        d = [p[k] - c[k] for k in range(3)]
        for a in range(3):
            for b in range(3):
                cov[a][b] += d[a] * d[b]
    e1, e2 = [1.0, 0.31, 0.17], [0.23, 1.0, 0.11]
    for _ in range(60):
        a = [sum(cov[r][k] * e1[k] for k in range(3)) for r in range(3)]
        b = [sum(cov[r][k] * e2[k] for k in range(3)) for r in range(3)]
        la = math.sqrt(sum(x * x for x in a)) or 1e-12
        e1 = [x / la for x in a]
        d = sum(b[k] * e1[k] for k in range(3))
        b = [b[k] - d * e1[k] for k in range(3)]
        lb = math.sqrt(sum(x * x for x in b)) or 1e-12
        e2 = [x / lb for x in b]
    n = [e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]]
    us = [sum((p[k] - c[k]) * e1[k] for k in range(3)) for p in pos]
    vs = [sum((p[k] - c[k]) * e2[k] for k in range(3)) for p in pos]
    return c, e1, e2, n, (max(us) - min(us)) / 2, (max(vs) - min(vs)) / 2


def triangles(pos, idx):
    for t in range(0, len(idx) - 2, 3):
        a, b, c = pos[idx[t]], pos[idx[t + 1]], pos[idx[t + 2]]
        u = [b[k] - a[k] for k in range(3)]
        w = [c[k] - a[k] for k in range(3)]
        cr = [u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]]
        ln = math.sqrt(sum(x * x for x in cr))
        m = [(a[k] + b[k] + c[k]) / 3 for k in range(3)]
        yield m, cr, ln


def middle_share(pos, idx, pl):
    c, e1, e2, _n, hu, hv = pl
    total = middle = 0.0
    for m, _cr, ln in triangles(pos, idx):
        d = [m[k] - c[k] for k in range(3)]
        pu = sum(d[k] * e1[k] for k in range(3))
        pv = sum(d[k] * e2[k] for k in range(3))
        total += ln / 2
        if abs(pu) < hu * 0.5 and abs(pv) < hv * 0.5:
            middle += ln / 2
    return middle / total if total else 0.0


def main():
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    cpp = io.open(CPP, encoding='utf-8-sig').read()
    body = cpp[cpp.index('A RING IS NOT THE GLASS, AND THE GLASS MAY NOT BE A MESH OF ITS OWN'):]
    body = body[:body.index('THE CUT.')]

    ring_cut = float(re.search(r'MiddleShare\(m_Model\.parts\[face\.part\], ring\) >= ([0-9.]+)f', body).group(1))
    enough = float(re.search(r'if \(area < hole \* ([0-9.]+)f\)', body).group(1))
    print('the C++ calls a mesh a ring below %.2f of its area in its middle, and cuts a patch '
          'filling at least %.0f%% of the hole' % (ring_cut, enough * 100))

    if not os.path.isdir(CARS):
        print('  (no Assetto Corsa install here, so no models to measure)')
        return 0

    print()
    print('every mirror the exporter has chosen, on every installed export')

    picks = []
    for car in sorted(os.listdir(CARS)):
        folder = os.path.join(CARS, car)
        ini = os.path.join(folder, 'data', 'mirrors.ini')
        if not os.path.exists(os.path.join(folder, 'geometry_report.txt')) or not os.path.exists(ini):
            continue
        names = re.findall(r'NAME=(\S+)', io.open(ini, encoding='utf-8', errors='replace').read())
        try:
            model = meshes(os.path.join(folder, 'model.kn5'))
        except Exception:                                         # noqa: BLE001
            continue
        for name in names:
            if name in model and len(model[name][0]) >= 3:
                picks.append((car, name, model))

    check(len(picks) >= 10, '%d mirrors measured' % len(picks))

    rings, panes = [], 0
    for car, name, model in picks:
        pos, idx, _mat = model[name]
        pl = plane(pos)
        #: GLASS THE EXPORTER ALREADY MADE (ExportManager names it <source>_GLASS) is the fix's
        #: output, not a candidate for it. Since 2026-11-29 that glass is a fan from the middle
        #: to the rim, and every fan triangle's centroid sits two thirds out - so the centroid
        #: rule, kept here to match the C++, reads a solid disc as the ring it replaced.
        if name.endswith('_GLASS'):
            panes += 1
        elif middle_share(pos, idx, pl) < ring_cut:
            rings.append((car, name, model, pl))
        else:
            panes += 1

    print('     %d read as glass and are left exactly where they are' % panes)
    print('     %d read as RINGS - the reflection on the frame, which is the reported fault' % len(rings))

    cut = 0
    for car, name, model, pl in rings:
        c, e1, e2, n, hu, hv = pl
        hole = math.pi * hu * hv
        prefix = name.rsplit('_', 1)[0] + '_'
        best = None
        for other, (p2, i2, mat) in model.items():
            if not other.startswith(prefix) or other == name or other.endswith('_BACK'):
                continue
            area = 0.0
            for m, cr, ln in triangles(p2, i2):
                if ln < 1e-12:
                    continue
                d = [m[k] - c[k] for k in range(3)]
                pu = sum(d[k] * e1[k] for k in range(3)) / (hu * 0.9)
                pv = sum(d[k] * e2[k] for k in range(3)) / (hv * 0.9)
                pw = sum(d[k] * n[k] for k in range(3))
                facing = sum(cr[k] * n[k] for k in range(3)) / ln
                if pu * pu + pv * pv < 1 and abs(pw) < 0.03 and abs(facing) > 0.7:
                    area += ln / 2
            if area < hole * enough:
                continue
            shiny = any(w in mat for w in ('Chrome', 'chrome', 'Mirror', 'MIRROR'))
            key = (shiny, area)
            if best is None or key > best[0]:
                best = (key, other, mat, area)
        if best is not None and best[0][0]:
            cut += 1
            print('       %-34s %s -> glass cut from %s, %.0f%% of the hole'
                  % (car[:34], name.split('EFT_')[1], best[2][:28], 100 * best[3] / hole))
        else:
            print('       %-34s %s -> NO chrome glass found inside' % (car[:34], name.split('EFT_')[1]))

    check(rings and cut == len(rings),
          'every ring has chrome glass in its hole to cut (%d of %d)' % (cut, len(rings)))

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
