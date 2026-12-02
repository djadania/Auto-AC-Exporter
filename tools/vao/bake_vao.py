"""PROTOTYPE (2026-12-01): bake per-vertex ambient occlusion for one installed car and write a
CSP .vao-patch. Confirmed loading in game on the Z-Line. The AC path below is the dev machine's;
the real thing belongs in the exporter, baked at export time - see docs/STATE.md.

    python bake_vao.py "<car folder name>" [--install]

Format, reverse-engineered from CSP's own car patches (extension/vao-patches-cars/*.vao-patch):
a zip holding Patch_v4.data and Config.ini. Patch_v4.data is a list of records:
    int32 nameLength, name bytes, int32 kind (1, then the same record again with 3),
    float32 x3 = the mesh's FIRST VERTEX position as stored in the kn5,
    int32 vertexCount, vertexCount bytes of occlusion (255 = open).
"""
import io, math, os, struct, sys, time, zipfile
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import kn5mesh

AC = r'D:\SteamLibrary\steamapps\common\assettocorsa'
VOXEL = 0.015      # metres
REACH = 0.40       # how far a ray looks for an occluder
RAYS = 64
STRENGTH = 0.85    # 1 - STRENGTH*occlusion; never fully black


def world_matrix(chain):
    t = np.identity(4)
    for m in reversed(chain):
        t = t @ np.array(m, dtype=np.float64).reshape(4, 4)
    return t


def hemisphere(k):
    """Cosine-weighted directions around +z, deterministic (golden spiral)."""
    out = []
    for i in range(k):
        u = (i + 0.5) / k
        r = math.sqrt(u)
        phi = i * 2.399963229728653
        out.append((r * math.cos(phi), r * math.sin(phi), math.sqrt(max(0.0, 1 - u))))
    return np.array(out)


def alpha_of(blob):
    """Alpha channel of a DDS as a (h, w) uint8 array, or None if it has none worth reading."""
    if not blob or blob[:4] != b'DDS ':
        return None
    h, w = struct.unpack_from('<II', blob, 12)
    flags = struct.unpack_from('<I', blob, 80)[0]
    four = blob[84:88]
    if not flags & 4:
        bits = struct.unpack_from('<I', blob, 88)[0]
        if bits != 32:
            return None
        px = np.frombuffer(blob, dtype=np.uint8, count=w * h * 4, offset=128).reshape(h, w, 4)
        return px[:, :, 3].copy()
    if four != b'DXT5':
        return None
    bw, bh = (w + 3) // 4, (h + 3) // 4
    blocks = np.frombuffer(blob, dtype=np.uint8, count=bw * bh * 16, offset=128).reshape(bh * bw, 16)
    a0 = blocks[:, 0].astype(np.int32); a1 = blocks[:, 1].astype(np.int32)
    bits = np.zeros(len(blocks), dtype=np.uint64)
    for k in range(6):
        bits |= blocks[:, 2 + k].astype(np.uint64) << np.uint64(8 * k)
    lv = np.zeros((len(blocks), 8), dtype=np.int32)
    lv[:, 0] = a0; lv[:, 1] = a1
    eight = a0 > a1
    for k in range(1, 7):
        lv[:, k + 1] = np.where(eight, ((7 - k) * a0 + k * a1) // 7,
                                ((5 - k) * a0 + k * a1) // 5 if k <= 4 else (0 if k == 5 else 255))
    out = np.zeros((bh * 4, bw * 4), dtype=np.uint8)
    for t in range(16):
        sel = ((bits >> np.uint64(3 * t)) & np.uint64(7)).astype(np.int64)
        val = lv[np.arange(len(blocks)), sel]
        out[(t // 4)::4, (t % 4)::4] = val.reshape(bh, bw)
    return out[:h, :w]


def main():
    car = sys.argv[1]
    install = '--install' in sys.argv
    folder = os.path.join(AC, 'content', 'cars', car)
    kn5s = sorted((os.path.getsize(os.path.join(folder, f)), f) for f in os.listdir(folder)
                  if f.endswith('.kn5') and f != 'collider.kn5')
    kn5 = os.path.join(folder, kn5s[-1][1])
    t0 = time.time()
    meshes, materials, textures = kn5mesh.read(kn5)
    meshes = [m for m in meshes if m['type'] == 2 and m['vc'] > 0]

    # THE CUT-OUTS: an alpha-tested material is see-through wherever its diffuse alpha is below
    # the cutoff, and a hole must not cast occlusion as if it were solid panel.
    # As AC decides it: discarded where alpha is BELOW ksAlphaRef. Our paint keeps alpha 0
    # everywhere with ksAlphaRef 0, so it is never cut. Blended glass lets light through, so it
    # occludes nothing at all.
    cut = {}
    clear = set()
    for i, mat in enumerate(materials):
        if mat['blend'] == 1:
            clear.add(i)
            continue
        # The _AT shaders cut at a fixed third (the exporter's cutoff 0.3333) on any material
        # flagged alpha-tested, whatever ksAlphaRef says - every material here has it at 0.
        ref = 85.0
        if mat['alphaTested']:
            a = alpha_of(textures.get(mat['slots'].get('txDiffuse')))
            # A UNIFORM alpha cuts nothing: our paint keeps 0 everywhere and is plainly solid.
            # Only a mask with holes beside solid is a cut-out.
            if a is not None and (a < ref).any() and (a >= ref).any():
                cut[i] = (a, ref)
    print('%d materials carry a cut-out mask, %d are see-through glass' % (len(cut), len(clear)))
    print('%d meshes, %d vertices, read in %.1fs' % (len(meshes), sum(m['vc'] for m in meshes), time.time() - t0))

    # world-space positions and normals
    for m in meshes:
        T = world_matrix(m['chain'])
        p = np.array(m['pos'], dtype=np.float64)
        n = np.array(m['nrm'], dtype=np.float64)
        m['wp'] = (np.hstack([p, np.ones((len(p), 1))]) @ T)[:, :3]
        wn = n @ T[:3, :3]
        ln = np.linalg.norm(wn, axis=1, keepdims=True)
        m['wn'] = wn / np.maximum(ln, 1e-9)
        m['uvarr'] = np.array(m['uv'], dtype=np.float64)

    allp = np.vstack([m['wp'] for m in meshes])
    lo = allp.min(axis=0) - REACH
    hi = allp.max(axis=0) + REACH
    dims = np.ceil((hi - lo) / VOXEL).astype(int) + 1
    grid = np.zeros(dims, dtype=bool)
    print('grid', dims, '%.0f M voxels' % (dims.prod() / 1e6))

    # voxelise every triangle by sampling it densely enough to leave no gaps
    t0 = time.time()
    for m in meshes:
        idx = np.array(m['idx'], dtype=np.int64).reshape(-1, 3)
        if len(idx) == 0:
            continue
        a, b, c = m['wp'][idx[:, 0]], m['wp'][idx[:, 1]], m['wp'][idx[:, 2]]
        edge = np.maximum(np.linalg.norm(b - a, axis=1), np.maximum(np.linalg.norm(c - a, axis=1), np.linalg.norm(c - b, axis=1)))
        steps = np.clip(np.ceil(edge / (VOXEL * 0.7)).astype(int), 1, 200)
        for s in np.unique(steps):
            sel = steps == s
            g = np.arange(s + 1) / s
            uu, vv = np.meshgrid(g, g)
            keep = (uu + vv) <= 1.0 + 1e-9
            uu, vv = uu[keep], vv[keep]
            A, B, C = a[sel], b[sel], c[sel]
            pts = (A[:, None, :] * (1 - uu - vv)[None, :, None] + B[:, None, :] * uu[None, :, None]
                   + C[:, None, :] * vv[None, :, None]).reshape(-1, 3)
            if m['material'] in clear:
                continue
            mask, ref = cut.get(m['material'], (None, 0))
            if mask is not None:
                uvs = m['uvarr']
                ua, ub, uc = uvs[idx[sel, 0]], uvs[idx[sel, 1]], uvs[idx[sel, 2]]
                uvp = (ua[:, None, :] * (1 - uu - vv)[None, :, None] + ub[:, None, :] * uu[None, :, None]
                       + uc[:, None, :] * vv[None, :, None]).reshape(-1, 2)
                mh, mw = mask.shape
                tx = np.floor(np.mod(uvp[:, 0], 1.0) * mw).astype(int) % mw
                ty = np.floor(np.mod(uvp[:, 1], 1.0) * mh).astype(int) % mh
                pts = pts[mask[ty, tx] >= ref]
                if len(pts) == 0:
                    continue
            cell = np.floor((pts - lo) / VOXEL).astype(int)
            grid[cell[:, 0], cell[:, 1], cell[:, 2]] = True
    print('voxelised in %.1fs, %d filled' % (time.time() - t0, int(grid.sum())))

    dirs = hemisphere(RAYS)
    steps = np.arange(0.5 * VOXEL, REACH, VOXEL)

    t0 = time.time()
    for m in meshes:
        P, N = m['wp'], m['wn']
        # tangent frame per vertex
        helper = np.where(np.abs(N[:, 1:2]) < 0.9, np.array([[0, 1, 0]]), np.array([[1, 0, 0]]))
        T1 = np.cross(helper, N); T1 /= np.maximum(np.linalg.norm(T1, axis=1, keepdims=True), 1e-9)
        T2 = np.cross(N, T1)
        O = P + N * (2.0 * VOXEL)   # lifted off its own surface first
        # DISTANCE-WEIGHTED: each ray contributes by how close its first hit is, (1 - d/R)^2,
        # so geometry at the edge of reach fades in instead of switching on - the hard
        # yes/no version striped neighbouring vertices in shade.
        total = np.zeros(len(P))
        for k, d in enumerate(dirs):
            D = T1 * d[0] + T2 * d[1] + N * d[2]
            first = np.full(len(P), np.inf)
            for s in steps:
                q = np.floor((O + D * s - lo) / VOXEL).astype(int)
                np.clip(q, 0, dims - 1, out=q)
                h = grid[q[:, 0], q[:, 1], q[:, 2]] & np.isinf(first)
                first[h] = s
            w = np.where(np.isinf(first), 0.0, (1.0 - first / REACH) ** 2)
            total += w
        m['occl'] = total / RAYS
    print('occlusion in %.1fs' % (time.time() - t0))

    # SMOOTHED ACROSS THE WHOLE CAR, three passes. Occlusion is per vertex, so a big flat
    # triangle has only three samples, and a panel split into several meshes (one per material
    # piece) kept a hard step at every seam. Vertices are welded by position over ALL meshes,
    # so the smoothing runs straight across those seams and uv splits. The back copies sit a
    # millimetre inside and weld only with each other.
    t0 = time.time()
    offs = np.cumsum([0] + [len(m['wp']) for m in meshes])
    allP = np.vstack([m['wp'] for m in meshes])
    occl = np.concatenate([m['occl'] for m in meshes])
    key = np.round(allP / 0.0005).astype(np.int64)
    _, weld = np.unique(key, axis=0, return_inverse=True)
    weld = weld.reshape(-1)
    nw = weld.max() + 1
    ea, eb = [], []
    for m, base in zip(meshes, offs[:-1]):
        idx = np.array(m['idx'], dtype=np.int64).reshape(-1, 3) + base
        if len(idx):
            ea.append(np.concatenate([idx[:, 0], idx[:, 1], idx[:, 2]]))
            eb.append(np.concatenate([idx[:, 1], idx[:, 2], idx[:, 0]]))
    wa, wb = weld[np.concatenate(ea)], weld[np.concatenate(eb)]
    cntw = np.maximum(np.bincount(weld, minlength=nw), 1)
    val = np.bincount(weld, weights=occl, minlength=nw) / cntw
    for _ in range(3):
        acc = val.copy(); cnt = np.ones(nw)
        np.add.at(acc, wa, val[wb]); np.add.at(cnt, wa, 1)
        np.add.at(acc, wb, val[wa]); np.add.at(cnt, wb, 1)
        val = acc / cnt
    occl = val[weld]
    for m, base in zip(meshes, offs[:-1]):
        o = occl[base:base + len(m['wp'])]
        # The weighted sum runs lower than a plain hit count, so it is scaled back up to the
        # same overall strength the hit-count version had (which matched Kunos' patches).
        m['ao'] = np.clip(np.round((1.0 - STRENGTH * np.minimum(o * 1.8, 1.0)) * 255), 0, 255).astype(np.uint8)
    print('smoothed in %.1fs' % (time.time() - t0))

    allao = np.concatenate([m['ao'] for m in meshes])
    print('mean occlusion value %.0f (255 = open); Kunos patches average 150-210' % allao.mean())

    data = io.BytesIO()
    for m in meshes:
        name = m['name'].encode('latin1')
        first = m['pos'][0]
        for kind in (1, 3):
            data.write(struct.pack('<i', len(name)) + name + struct.pack('<i3fi', kind, first[0], first[1], first[2], m['vc']))
            data.write(m['ao'].tobytes())

    out = os.path.join(os.path.dirname(os.path.abspath(__file__)), car + '.vao-patch')
    with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('Patch_v4.data', data.getvalue())
        z.writestr('Config.ini', '; generated by the Automation AC exporter test baker\n')
    print('wrote', out, os.path.getsize(out), 'bytes')

    if install:
        target = os.path.join(AC, 'extension', 'vao-patches-cars', car + '.vao-patch')
        with open(out, 'rb') as f, open(target, 'wb') as g:
            g.write(f.read())
        print('installed', target)


if __name__ == '__main__':
    main()
