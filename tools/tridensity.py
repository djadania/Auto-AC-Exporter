"""How big is a triangle, and is anyone ever going to see it?

    python tridensity.py "BASEDWORKS"       # one exported car
    python tridensity.py --stock "abarth"   # a Kunos car, to compare

A triangle count on its own does not say whether a model is over-detailed - a big car
honestly needs more triangles than a small one. Triangle SIZE does. A triangle whose edges
are a third of a millimetre cannot be resolved on any screen at any sane distance, so it is
detail nobody will ever see and it is free to remove. Detail that is genuinely carrying the
silhouette shows up as large triangles and must be kept.

Reported as a histogram of edge length, weighted BOTH ways: by count (how many triangles are
that small) and by area (how much of the visible surface they actually cover). Those two
disagree in the interesting cases, and the disagreement is the finding: a mesh can be 90%
tiny triangles that together cover 2% of the car.
"""
import glob
import math
import os
import struct
import sys

import trimap


def meshes_full(path):
    """trimap.scan, but keeping vertices and indices so triangles can be measured."""
    data = open(path, 'rb').read()
    r = trimap.Reader(data)
    if data[:6] != b'sc6969':
        raise ValueError('not a kn5')
    r.skip(6)
    version = r.i32()
    if version > 5:
        r.i32()

    for _ in range(r.i32()):
        r.i32()
        r.s()
        r.skip(r.i32())

    materials = []
    for _ in range(r.i32()):
        materials.append(r.s())
        r.s()
        r.i16()
        if version > 4:
            r.i32()
        for _ in range(r.i32()):
            r.s()
            r.f32()
            r.skip(36)
        for _ in range(r.i32()):
            r.s()
            r.i32()
            r.s()

    out = []

    def node(depth, group):
        ntype = r.i32()
        name = r.s()
        kids = r.i32()
        r.u8()
        here = group if depth > 1 else (name if depth == 1 else None)

        if ntype == 1:
            r.skip(64)
        elif ntype in (2, 3):
            r.skip(3)
            stride = 44
            if ntype == 3:
                for _ in range(r.i32()):
                    r.s()
                    r.skip(64)
                stride = 76
            count = r.i32()
            base = r.p
            verts = [struct.unpack_from('<3f', r.d, base + i * stride) for i in range(count)]
            r.skip(count * stride)
            icount = r.i32()
            idx = struct.unpack_from('<%dH' % icount, r.d, r.p)
            r.skip(icount * 2)
            mat = r.i32()
            r.skip(29 if ntype == 2 else 12)
            out.append({
                'name': name, 'group': here or '(root)',
                'material': materials[mat] if 0 <= mat < len(materials) else '?',
                'verts': verts, 'idx': idx, 'tris': icount // 3,
            })

        for _ in range(kids):
            node(depth + 1, here)

    node(0, None)
    return out


#: edge-length bands in millimetres. The first two are below what a 1080p screen resolves on
#: a car at any distance you would race at; the last is real shape.
BANDS = [(0.0, 0.5), (0.5, 1.0), (1.0, 2.0), (2.0, 5.0), (5.0, 20.0), (20.0, 1e9)]


def measure(meshes):
    """Per band: triangle count and total area, plus the same broken down by mesh."""
    counts = [0] * len(BANDS)
    areas = [0.0] * len(BANDS)
    per_mesh = []

    for m in meshes:
        v = m['verts']
        idx = m['idx']
        n = len(v)
        small = 0
        total = 0
        mesh_area = 0.0

        for t in range(0, len(idx) - 2, 3):
            a, b, c = idx[t], idx[t + 1], idx[t + 2]
            if a >= n or b >= n or c >= n:
                continue
            ax, ay, az = v[a]
            bx, by, bz = v[b]
            cx, cy, cz = v[c]
            ux, uy, uz = bx - ax, by - ay, bz - az
            wx, wy, wz = cx - ax, cy - ay, cz - az
            nx = uy * wz - uz * wy
            ny = uz * wx - ux * wz
            nz = ux * wy - uy * wx
            area = 0.5 * math.sqrt(nx * nx + ny * ny + nz * nz)

            #: characteristic edge = side of an equilateral triangle of the same area,
            #: which is stable where a longest-edge measure is not on slivers
            mm = 1000.0 * math.sqrt(max(area, 0.0) * 4.0 / 1.7320508)

            for i, (lo, hi) in enumerate(BANDS):
                if lo <= mm < hi:
                    counts[i] += 1
                    areas[i] += area
                    if i < 2:
                        small += 1
                    break
            total += 1
            mesh_area += area

        if total:
            per_mesh.append({'name': m['name'], 'group': m['group'],
                             'material': m['material'], 'tris': total,
                             'small': small, 'area': mesh_area})

    return counts, areas, per_mesh


def report(path, label):
    meshes = meshes_full(path)
    counts, areas, per_mesh = measure(meshes)
    tris = sum(counts)
    area = sum(areas)
    if not tris:
        print('%s: nothing to measure' % label)
        return

    print('%s' % label)
    print('  %s triangles over %.1f square metres of surface'
          % ('{:,}'.format(tris), area))
    print()
    print('  %-14s %12s %7s %12s %7s' % ('edge length', 'triangles', 'share', 'area m2', 'share'))
    for i, (lo, hi) in enumerate(BANDS):
        name = ('under %.1f mm' % hi) if lo == 0 else (
            'over %.0f mm' % lo if hi > 1e8 else '%.0f to %.0f mm' % (lo, hi))
        print('  %-14s %12s %6.1f%% %12.2f %6.1f%%'
              % (name, '{:,}'.format(counts[i]), 100.0 * counts[i] / tris,
                 areas[i], 100.0 * areas[i] / max(area, 1e-9)))

    invisible = counts[0] + counts[1]
    print()
    print('  %s triangles (%.0f%%) have edges under 1 mm and cover %.1f%% of the surface'
          % ('{:,}'.format(invisible), 100.0 * invisible / tris,
             100.0 * (areas[0] + areas[1]) / max(area, 1e-9)))

    worst = sorted((m for m in per_mesh if m['tris'] >= 500),
                   key=lambda m: -m['small'])[:10]
    if worst:
        print()
        print('  MESHES CARRYING THE MOST INVISIBLE DETAIL')
        print('  %-34s %9s %9s %8s %9s' % ('mesh', 'tris', 'under 1mm', 'of it', 'area cm2'))
        for m in worst:
            print('  %-34s %9s %9s %7.0f%% %9.0f'
                  % (m['name'][:34], '{:,}'.format(m['tris']), '{:,}'.format(m['small']),
                     100.0 * m['small'] / m['tris'], m['area'] * 10000.0))
    print()


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    root = trimap.STOCK if '--stock' in sys.argv else trimap.EXPORTS
    cars = sorted(glob.glob(os.path.join(root, '*')))
    if args:
        cars = [c for c in cars if args[0].lower() in os.path.basename(c).lower()]
    for car in cars[:6]:
        kn5 = trimap.main_kn5(car)
        if not kn5:
            continue
        try:
            report(kn5, os.path.basename(car))
        except Exception as problem:
            print('%s: unreadable (%s)' % (os.path.basename(car)[:40], problem))
    return 0


if __name__ == '__main__':
    sys.exit(main())
