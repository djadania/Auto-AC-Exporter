"""Check that a mirror whose glass Automation leaves out gets a flat glass across the ring's opening.

    python test_mirrorglass.py

WHY. Reported 2026-11-29 on the PS Lyft: the mirrors looked broken inside. Its mirror fixture is a
bezel RING with nothing in the middle, and the exporter stood a patch of the chrome cap in for the
glass - taking triangles inside the ring's outline that faced either way, so the back of the
curved cap came with them: 41 mm deep, 83% of the opening, and the reflection drawn across that.

The glass is now built: the ring's inner edge is the opening's exact outline, laid flat in the
ring's plane behind the bezel and fanned from its middle. This compiles that code - lifted verbatim
from ExportManager.cpp between its BEGIN and END markers - and runs it on a made-up oval ring, on a
plate that must be refused, and on the Lyft's own ring out of the installed model.

It also holds the carpet fix from the same report: a black tint over a grey map darkens it rather
than shipping the map at its own brightness.
"""
import io
import math
import os
import struct
import subprocess
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import iconpreview                                                # noqa: E402

MANAGER = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'ExportManager.cpp')
WRITER = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Kn5Writer.cpp')
WORK = os.path.join(HERE, 'iconpreview_build')
LYFT = 'D:/SteamLibrary/steamapps/common/assettocorsa/content/cars/Djadania PS Lyft (27) Executive/model.kn5'
RING = 'FX_EFixtureType__EFT_MIRROR_192_3'


def glass_code():
    src = io.open(MANAGER, encoding='utf-8-sig').read()
    a = src.index('//==== MIRROR GLASS FROM THE RING - BEGIN')
    b = src.index('//==== MIRROR GLASS FROM THE RING - END ====')
    return src[a:b]


def ring_mesh(path, name):
    """A mesh's positions (world) and triangles out of a kn5."""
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

    def node(off, rot):
        kind = i32(); nm = st(); kids = i32(); take(1)
        here, hrot = off, rot
        if kind == 1:
            m = np.array(struct.unpack('<16f', take(64))).reshape(4, 4)
            M = np.eye(4); M[:3, :3] = rot; M[3, :3] = off
            W = m @ M
            hrot, here = W[:3, :3], W[3, :3]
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
            if nm == name:
                p = np.array([struct.unpack_from('<3f', blob, k * stride) for k in range(count)])
                found.append((p @ rot + off, idx))
        for _ in range(kids):
            node(here, hrot)

    node(np.zeros(3), np.eye(3))
    return found[0] if found else None


def oval_ring(cx, cy, cz, tilt_deg, outer, inner, segments, split_seam):
    """A flat oval annulus, tilted about X, with its seam's vertices duplicated as Automation does."""
    pts, tris = [], []
    t = math.radians(tilt_deg)
    for k in range(segments + (1 if split_seam else 0)):
        a = 2 * math.pi * (k % segments) / segments
        for rx, ry in (outer, inner):
            x, y = rx * math.cos(a), ry * math.sin(a)
            pts.append((cx + x, cy + y * math.cos(t), cz + y * math.sin(t)))
    rows = segments + (1 if split_seam else 0)
    for k in range(segments):
        a0, b0 = 2 * k, 2 * k + 1
        nxt = k + 1 if (split_seam or k + 1 < segments) else 0
        a1, b1 = 2 * nxt, 2 * nxt + 1
        tris += [a0, a1, b0, b0, a1, b1]
    return pts, tris


def run(tools, cases):
    if not os.path.isdir(WORK):
        os.makedirs(WORK)
    body = []
    for label, pts, tris, centre, u, v, n in cases:
        body.append('    {')
        body.append('        std::vector<float> xyz = { %s };' % ', '.join('%.6ff' % c for p in pts for c in p))
        body.append('        std::vector<unsigned short> tris = { %s };' % ', '.join(str(i) for i in tris))
        for nm, vec in (('c', centre), ('u', u), ('v', v), ('n', n)):
            body.append('        const float %s[3] = { %.6ff, %.6ff, %.6ff };' % ((nm,) + tuple(vec)))
        body.append('        std::vector<float> loop;')
        body.append('        const bool ok = RingInnerLoop(xyz, tris, c, u, v, loop);')
        body.append('        printf("CASE %s %%d %%d\\n", ok ? 1 : 0, (int)(loop.size() / 3));' % label)
        body.append('        if (ok) {')
        body.append('            for (size_t k = 0; k < loop.size(); k += 3) printf("L %f %f %f\\n", loop[k], loop[k+1], loop[k+2]);')
        body.append('            const float toward[3] = { 0.0f, 0.0f, -1.0f };')
        body.append('            std::vector<float> g; std::vector<unsigned short> gt;')
        body.append('            FlatGlassFromLoop(loop, c, u, v, n, toward, 0.002f, g, gt);')
        body.append('            for (size_t k = 0; k < g.size(); k += 3) printf("G %f %f %f\\n", g[k], g[k+1], g[k+2]);')
        body.append('            for (size_t k = 0; k < gt.size(); k += 3) printf("T %d %d %d\\n", gt[k], gt[k+1], gt[k+2]);')
        body.append('        }')
        body.append('    }')
    harness = '''#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <utility>
#include <vector>

%s

int main()
{
%s
    return 0;
}
''' % (glass_code(), '\n'.join(body))
    open(os.path.join(WORK, 'glass.cpp'), 'w', encoding='utf-8').write(harness)
    env = dict(os.environ)
    env['INCLUDE'] = tools['include']
    env['LIB'] = tools['lib']
    env['PATH'] = tools['bin'] + os.pathsep + env.get('PATH', '')
    built = subprocess.run([tools['cl'], '/nologo', '/EHsc', '/O2', '/Fe:glass.exe', 'glass.cpp'],
                           cwd=WORK, env=env, capture_output=True, text=True)
    if built.returncode != 0:
        print(built.stdout[-2500:])
        raise SystemExit('the glass code did not compile')
    out = subprocess.run([os.path.join(WORK, 'glass.exe')], cwd=WORK, capture_output=True,
                         text=True, check=True).stdout.splitlines()
    results, cur = {}, None
    for line in out:
        parts = line.split()
        if parts[0] == 'CASE':
            cur = results.setdefault(parts[1], dict(ok=parts[2] == '1', count=int(parts[3]), L=[], G=[], T=[]))
        elif cur is not None:
            cur[parts[0]].append([float(x) for x in parts[1:]])
    return results


def plane_of(pts):
    p = np.array(pts, float)
    c = p.mean(axis=0)
    _, _, vt = np.linalg.svd(p - c)
    return c, vt[0], vt[1], vt[2]


def main():
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    tools = iconpreview.find_tools()
    if tools is None:
        print('  (no C++ compiler found, so the glass code could not be run)')
        return 0

    cases = []
    ring_pts, ring_tris = oval_ring(0.95, 1.05, 0.55, 20.0, (0.12, 0.07), (0.10, 0.055), 48, True)
    c, u, v, n = plane_of(ring_pts)
    cases.append(('oval', ring_pts, ring_tris, c, u, v, n))

    disc = [(0.0, 0.0, 0.0)] + [(0.1 * math.cos(2 * math.pi * k / 24), 0.1 * math.sin(2 * math.pi * k / 24), 0.0)
                                for k in range(24)]
    disc_tris = [x for k in range(24) for x in (0, 1 + k, 1 + (k + 1) % 24)]
    cases.append(('plate', disc, disc_tris, (0, 0, 0), (1, 0, 0), (0, 1, 0), (0, 0, 1)))

    lyft = ring_mesh(LYFT, RING) if os.path.exists(LYFT) else None
    if lyft is not None:
        c, u, v, n = plane_of(lyft[0])
        cases.append(('lyft', [tuple(p) for p in lyft[0]], lyft[1], c, u, v, n))

    res = run(tools, cases)

    print('a made-up oval ring, tilted 20 degrees, its seam split as Automation splits hard edges')
    oval = res['oval']
    c, u, v, n = plane_of(ring_pts)
    L = np.array(oval['L'])
    #measured from the ring's true middle: the split seam's extra vertices pull an average sideways
    true_c = np.array([0.95, 1.05, 0.55])
    radii = [math.hypot((p - true_c) @ u, (p - true_c) @ v) for p in L]
    check(oval['ok'] and oval['count'] == 48,
          'the inner edge is found whole - %d points of 48, the welded seam not breaking it' % oval['count'])
    check(max(radii) < 0.1001 and min(radii) > 0.0549,
          'and it is the INNER one: every point between the inner radii (%.3f to %.3f m)' % (min(radii), max(radii)))
    G = np.array(oval['G'])
    depth = (G - c) @ n
    check(np.ptp(depth) < 1e-5, 'the glass is flat: %.4f mm from first to last point off its plane' % (np.ptp(depth) * 1000))
    area = 0.0
    facing_ok = True
    for a, b, cc in np.array(oval['T'], int):
        cr = np.cross(G[b] - G[a], G[cc] - G[a])
        area += 0.5 * np.linalg.norm(cr)
        facing_ok &= cr[2] < 0
    want = math.pi * 0.10 * 0.055
    check(abs(area / want - 1) < 0.01,
          'it fills the opening: %.5f m2 against the oval\'s %.5f (%.1f%%)' % (area, want, 100 * area / want))
    check(facing_ok, 'every triangle faces rearward (-z), the way a mirror is looked into')
    back = float(np.mean(depth)) - float(np.mean((L - c) @ n))
    check(abs(abs(back) - 0.002) < 1e-4, 'set %.1f mm behind the ring\'s inner edge' % (abs(back) * 1000))

    print()
    print('a plate has no opening')
    check(not res['plate']['ok'], 'a solid disc is refused rather than given a glass')

    print()
    print("the Lyft's own ring, out of the installed model")
    if 'lyft' in res:
        ly = res['lyft']
        c, u, v, n = plane_of(lyft[0])
        G = np.array(ly['G']) if ly['G'] else np.zeros((0, 3))
        check(ly['ok'] and ly['count'] >= 8, 'its inner edge traced: %d points' % ly['count'])
        if ly['ok']:
            depth = (G - c) @ n
            area = 0.0
            facing_ok = True
            for a, b, cc in np.array(ly['T'], int):
                cr = np.cross(G[b] - G[a], G[cc] - G[a])
                area += 0.5 * np.linalg.norm(cr)
                facing_ok &= cr[2] < 0
            check(np.ptp(depth) < 1e-5, 'flat, where the cut it replaces was 41 mm deep')
            check(area > 0.0191, 'covering %.4f m2 of opening, where the cut covered 0.0191 (83%%)' % area)
            check(facing_ok, 'and facing rearward')
    else:
        print('  (the Lyft is not installed, or no longer has that ring)')

    print()
    print('wired in')
    manager = io.open(MANAGER, encoding='utf-8-sig').read()
    writer = io.open(WRITER, encoding='utf-8-sig').read()
    check('RingInnerLoop(ringXyz, ringPart.indices, ring.c, ring.u, ring.v, opening)' in manager
          and 'FlatGlassFromLoop(opening, ring.c, ring.u, ring.v, ring.n, toward, 0.002f, flatXyz, flatTris);' in manager,
          'ChooseMirrors builds the glass from the ring\'s opening')
    check('the glass was cut "' in manager and 'built flat across its opening' in manager,
          'with the old cut kept as the fallback, and the report saying which was used')
    check('const unsigned char BLACK_FLOOR = 0x0D;' in writer
          and '&& !tintIsWhite && !artwork)' in writer and 'grainR / against' in writer,
          'and a black tint over a grey map darkens it to 0D0D0D instead of shipping the map as it is')

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
