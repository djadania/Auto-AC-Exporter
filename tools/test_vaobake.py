"""The vertex AO baker (acExporter/VaoBake.cpp), compiled on its own and run on real and made-up cars.

    python tools/test_vaobake.py

  - a floor with a block on it: floor vertices beside the block come out darker than ones far
    from it, the block's top stays open, and nothing is black;
  - a roof over a floor, cut in half by a stamp-style mask in its NORMAL map's alpha (as
    ksPerPixelMultiMap_AT tests it): the floor under the cut half is open, under the solid half
    shaded - the case the Python prototype got wrong;
  - the patch is a zip Python can read (deflate, so CSP's reader can too), whose records name
    every mesh with its vertex count and its first vertex exactly as stored;
  - the newest real export on this machine, when there is one, against its own model.kn5.

Skips (and passes) when Visual Studio's compiler is not installed.
"""
import glob
import io
import os
import struct
import subprocess
import sys
import tempfile
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, 'acExporter', 'acExporter')
VCVARS = glob.glob(r'C:\Program Files*\Microsoft Visual Studio\*\*\VC\Auxiliary\Build\vcvars64.bat')
sys.path.insert(0, os.path.join(ROOT, 'tools', 'vao'))
import kn5mesh  # noqa: E402

FAILS = []


def check(cond, what):
    print(('ok   ' if cond else 'FAIL ') + what)
    if not cond:
        FAILS.append(what)


DRIVER = r'''
#include "VaoBake.h"
#include <cstdio>
#include <string>
int wmain(int argc, wchar_t** argv) {
    AuExpVao::Result r;
    const bool ok = AuExpVao::BakeKn5(argv[1], argv[2], r);
    printf("%d %d %d %d %d %.2f %.3f %s\n", ok ? 1 : 0, r.meshes, r.vertices, r.cutMaterials,
        r.glassMaterials, r.meanOpen, r.seconds, r.error.c_str());
    return ok ? 0 : 1;
}
'''


def build(work):
    with open(os.path.join(work, 'stdafx.h'), 'w') as f:
        f.write('#pragma once\n')
    with open(os.path.join(work, 'driver.cpp'), 'w') as f:
        f.write(DRIVER)
    exe = os.path.join(work, 'vao.exe')
    cmd = '"%s" >nul && cl /nologo /O2 /EHsc /std:c++17 /I"%s" /I"%s" "%s" "%s" /Fe"%s" /Fo"%s\\\\"' % (
        VCVARS[0], work, SRC, os.path.join(work, 'driver.cpp'), os.path.join(SRC, 'VaoBake.cpp'), exe, work)
    out = subprocess.run(cmd, shell=True, capture_output=True, text=True, cwd=work)
    if out.returncode != 0:
        print(out.stdout[-3000:], out.stderr[-2000:])
        raise SystemExit('FAIL: VaoBake.cpp did not compile')
    return exe


# ------------------------------------------------------------------ a minimal kn5 writer

def s(text):
    b = text.encode('latin1')
    return struct.pack('<i', len(b)) + b


def dds_bgra(w, h, alpha):
    head = bytearray(128)
    head[0:4] = b'DDS '
    struct.pack_into('<IIIIIII', head, 4, 124, 0x100F, h, w, w * 4, 0, 1)
    struct.pack_into('<II', head, 76, 32, 0x41)
    struct.pack_into('<IIIII', head, 88, 32, 0xFF0000, 0xFF00, 0xFF, 0xFF000000)
    struct.pack_into('<I', head, 108, 0x1000)
    body = bytearray()
    for y in range(h):
        for x in range(w):
            body += bytes((255, 128, 128, alpha(x, y)))
    return bytes(head) + bytes(body)


def grid(name, x0, x1, z0, z1, y, n, material, up=True):
    """An n x n vertex quad grid at height y, facing up (or down)."""
    verts, idx = [], []
    for j in range(n):
        for i in range(n):
            u, v = i / (n - 1.0), j / (n - 1.0)
            verts.append(((x0 + (x1 - x0) * u, y, z0 + (z1 - z0) * v), (0, 1 if up else -1, 0), (u, v)))
    for j in range(n - 1):
        for i in range(n - 1):
            a, b, c, d = j * n + i, j * n + i + 1, (j + 1) * n + i, (j + 1) * n + i + 1
            idx += ([a, c, b, b, c, d] if up else [a, b, c, b, d, c])
    return name, verts, idx, material


def box(name, x0, x1, y0, y1, z0, z1, material):
    verts, idx = [], []
    faces = [((0, 1, 0), [(x0, y1, z0), (x0, y1, z1), (x1, y1, z0), (x1, y1, z1)]),
             ((1, 0, 0), [(x1, y0, z0), (x1, y1, z0), (x1, y0, z1), (x1, y1, z1)]),
             ((-1, 0, 0), [(x0, y0, z0), (x0, y0, z1), (x0, y1, z0), (x0, y1, z1)]),
             ((0, 0, 1), [(x0, y0, z1), (x1, y0, z1), (x0, y1, z1), (x1, y1, z1)]),
             ((0, 0, -1), [(x0, y0, z0), (x0, y1, z0), (x1, y0, z0), (x1, y1, z0)])]
    for n, quad in faces:
        base = len(verts)
        for p in quad:
            verts.append((p, n, (0, 0)))
        idx += [base, base + 1, base + 2, base + 2, base + 1, base + 3]
    return name, verts, idx, material


def kn5(path, materials, textures, meshes):
    out = bytearray(b'sc6969' + struct.pack('<i', 5))
    out += struct.pack('<i', len(textures))
    for name, blob in textures:
        out += struct.pack('<i', 1) + s(name) + struct.pack('<i', len(blob)) + blob
    out += struct.pack('<i', len(materials))
    for name, shader, blend, tested, slots in materials:
        out += s(name) + s(shader) + bytes((blend, tested)) + struct.pack('<i', 0) + struct.pack('<i', 0)
        out += struct.pack('<i', len(slots))
        for k, (slot, tex) in enumerate(slots):
            out += s(slot) + struct.pack('<i', k) + s(tex)
    out += struct.pack('<i', 1) + s('root') + struct.pack('<i', len(meshes)) + b'\x01'
    out += struct.pack('<16f', 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1)
    for name, verts, idx, material in meshes:
        out += struct.pack('<i', 2) + s(name) + struct.pack('<i', 0) + b'\x01' + b'\x01\x01\x00'
        out += struct.pack('<i', len(verts))
        for p, n, uv in verts:
            out += struct.pack('<11f', p[0], p[1], p[2], n[0], n[1], n[2], uv[0], uv[1], 1, 0, 0)
        out += struct.pack('<i', len(idx)) + struct.pack('<%dH' % len(idx), *idx)
        out += struct.pack('<ii', material, 0) + struct.pack('<2f', 0, 1000) + struct.pack('<4f', 0, 0, 0, 5) + b'\x01'
    with open(path, 'wb') as f:
        f.write(out)


def read_patch(path):
    z = zipfile.ZipFile(path)
    names = z.namelist()
    data = z.read('Patch_v4.data')
    records, o = [], 0
    while o < len(data):
        n = struct.unpack_from('<i', data, o)[0]; o += 4
        name = data[o:o + n].decode('latin1'); o += n
        kind, x, y, zz, vc = struct.unpack_from('<i3fi', data, o); o += 20
        records.append((name, kind, (x, y, zz), list(data[o:o + vc]))); o += vc
    return names, [i.compress_type for i in z.infolist()], records


def bake(exe, kn5_path, patch):
    out = subprocess.run([exe, kn5_path, patch], capture_output=True, text=True)
    parts = out.stdout.split(None, 7)
    return out.returncode, parts


def main():
    if not VCVARS:
        print('skipped: no Visual Studio compiler')
        return 0
    work = tempfile.mkdtemp(prefix='test-vao-')
    exe = build(work)

    # ---- floor and a block
    path = os.path.join(work, 'block.kn5')
    mats = [('paint', 'ksPerPixel', 0, 0, [])]
    floor = grid('floor', -1, 1, -1, 1, 0.0, 41, 0)
    block = box('block', -0.15, 0.15, 0.0, 0.3, -0.15, 0.15, 0)
    kn5(path, mats, [], [floor, block])
    code, parts = bake(exe, path, os.path.join(work, 'block.vao-patch'))
    check(code == 0 and parts[0] == '1', 'bakes a made-up car (%s)' % ' '.join(parts))
    names, types, records = read_patch(os.path.join(work, 'block.vao-patch'))
    check(names == ['Patch_v4.data', 'Config.ini'] and set(types) == {8},
          'the patch is a zip of Patch_v4.data and Config.ini, deflate - as CSP\'s own')
    check([(r[0], r[1]) for r in records] == [('floor', 1), ('floor', 3), ('block', 1), ('block', 3)],
          'one record per mesh, kind 1 then the same again as kind 3')
    check(records[0][2] == tuple(struct.unpack('<3f', struct.pack('<3f', *floor[1][0][0])))
          and len(records[0][3]) == len(floor[1]),
          'each record carries its first vertex exactly as stored, and a byte per vertex')
    ao = records[0][3]
    near = ao[20 * 41 + 24]     # just beside the block (x = +0.2)
    far = ao[2 * 41 + 2]        # a corner
    check(near < far - 25, 'the floor beside the block is shaded (%d) against far from it (%d)' % (near, far))
    check(far >= 245, 'open floor stays open (%d)' % far)
    check(min(ao) > 255 * 0.15 - 1, 'nothing is black - the darkest is %d' % min(ao))

    # ---- a big panel on four vertices, its corners buried in posts (Longtail's doors,
    # 2026-12-02): shaded from the corners alone it went near black. The face is open, so the
    # corners must come out light - the face samples carry them.
    path = os.path.join(work, 'panel.kn5')
    mats = [('paint', 'ksPerPixel', 0, 0, [])]
    panel = grid('panel', -1, 1, -1, 1, 0.0, 2, 0)
    posts = [box('post%d' % i, x - 0.1, x + 0.1, -0.1, 0.1, z - 0.1, z + 0.1, 0)
             for i, (x, z) in enumerate(((-1, -1), (1, -1), (-1, 1), (1, 1)))]
    kn5(path, mats, [], [panel] + posts)
    code, parts = bake(exe, path, os.path.join(work, 'panel.vao-patch'))
    names, types, records = read_patch(os.path.join(work, 'panel.vao-patch'))
    corners = list(records[0][3]) if code == 0 else []
    check(len(corners) == 4 and min(corners) >= 150,
          'a large open panel with buried corners stays light (%s), not corner-dark' % corners)

    # ---- a roof cut in half through its normal map's alpha
    path = os.path.join(work, 'roof.kn5')
    nm = dds_bgra(16, 16, lambda x, y: 0 if x < 8 else 255)     # u < 0.5 is a hole
    mats = [('floor', 'ksPerPixel', 0, 0, []),
            ('roof', 'ksPerPixelMultiMap_AT', 0, 1, [('txDiffuse', 'flat.dds'), ('txNormal', 'cut.dds')])]
    texs = [('flat.dds', dds_bgra(4, 4, lambda x, y: 0)), ('cut.dds', nm)]
    floor = grid('floor', -1, 1, -0.5, 0.5, 0.0, 41, 0)
    roof = grid('roof', -1, 1, -0.5, 0.5, 0.08, 41, 1, up=False)
    kn5(path, mats, texs, [floor, roof])
    code, parts = bake(exe, path, os.path.join(work, 'roof.vao-patch'))
    check(code == 0 and parts[3] == '1', 'the roof\'s normal-map alpha is read as a cut-out (%s cut material)' % parts[3])
    ao = read_patch(os.path.join(work, 'roof.vao-patch'))[2][0][3]
    under_hole = ao[20 * 41 + 8]     # x = -0.6
    under_roof = ao[20 * 41 + 32]    # x = +0.6
    check(under_hole > under_roof + 60,
          'the floor under the cut half is open (%d), under the solid half shaded (%d)' % (under_hole, under_roof))

    # ---- the newest real export on this machine
    found = sorted(glob.glob(r'D:\SteamLibrary\steamapps\common\assettocorsa\content\cars\*\geometry_report.txt'),
                   key=os.path.getmtime)
    if found:
        car = os.path.dirname(found[-1])
        model = os.path.join(car, 'model.kn5')
        patch = os.path.join(work, 'real.vao-patch')
        code, parts = bake(exe, model, patch)
        check(code == 0, 'bakes %s in %ss (%s meshes, %s vertices, %s cut-out and %s glass materials)'
              % (os.path.basename(car), parts[6], parts[1], parts[2], parts[3], parts[4]))
        meshes, _, _ = kn5mesh.read(model)
        meshes = [m for m in meshes if m['type'] == 2 and m['vc'] > 0]
        recs = read_patch(patch)[2]
        ones = [r for r in recs if r[1] == 1]
        check(len(ones) == len(meshes) and all(
            r[0] == m['name'] and len(r[3]) == m['vc']
            and r[2] == tuple(struct.unpack('<3f', struct.pack('<3f', *m['pos'][0])))
            for r, m in zip(ones, meshes)), 'every mesh of the real car matches its record')
        mean = float(parts[5])
        #: The prototype's own patch for the Z-Line averaged 100 and was approved in game;
        #: Kunos' run 150-210, but their cars carry far less hidden inner geometry.
        check(70 <= mean <= 220, 'mean %.0f (255 = open), in the range the prototype was approved at (~100)' % mean)
    else:
        print('     (no real export found - skipped)')

    print()
    print('%d failed' % len(FAILS) if FAILS else 'all passed')
    return 1 if FAILS else 0


if __name__ == '__main__':
    sys.exit(main())
