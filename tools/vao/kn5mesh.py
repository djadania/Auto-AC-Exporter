"""Read every mesh of a kn5: name, vertex count, positions, normals, uvs, indices, material, node chain.
Also the materials (name, shader, alphaTested, txDiffuse) and the raw texture blobs."""
import struct


def read(path, want_geometry=True):
    d = open(path, 'rb').read()
    o = [6]

    def i32():
        v = struct.unpack_from('<i', d, o[0])[0]; o[0] += 4; return v

    def rs():
        l = i32(); s = d[o[0]:o[0] + l].decode('latin1'); o[0] += l; return s

    ver = i32()
    if ver > 5:
        o[0] += 4
    textures = {}
    for _ in range(i32()):
        o[0] += 4
        tname = rs()
        size = i32()
        textures[tname] = d[o[0]:o[0] + size]
        o[0] += size
    materials = []
    for _ in range(i32()):
        name = rs(); shader = rs()
        blend = d[o[0]]; alpha_tested = d[o[0] + 1]
        o[0] += 2
        if ver > 4:
            o[0] += 4
        props = {}
        for _ in range(i32()):
            k = rs()
            props[k] = struct.unpack_from('<f', d, o[0])[0]
            o[0] += 40
        slots = {}
        for _ in range(i32()):
            k = rs(); o[0] += 4; slots[k] = rs()
        materials.append({'name': name, 'shader': shader, 'blend': blend,
                          'alphaTested': alpha_tested, 'props': props, 'slots': slots})

    meshes = []

    def node(chain):
        t = i32(); name = rs(); ch = i32(); o[0] += 1
        if t == 1:
            m = struct.unpack_from('<16f', d, o[0]); o[0] += 64
            chain = chain + [m]
        elif t == 2:
            o[0] += 3
            vc = i32()
            vstart = o[0]
            o[0] += vc * 44
            ic = i32()
            istart = o[0]
            o[0] += ic * 2
            mat = i32(); layer = i32()
            o[0] += 8
            sphere = struct.unpack_from('<4f', d, o[0]); o[0] += 16
            o[0] += 1
            mesh = {'name': name, 'type': 2, 'vc': vc, 'sphere': sphere, 'material': mat, 'chain': chain}
            if want_geometry:
                raw = [struct.unpack_from('<8f', d, vstart + i * 44) for i in range(vc)]
                mesh['pos'] = [r[0:3] for r in raw]
                mesh['nrm'] = [r[3:6] for r in raw]
                mesh['uv'] = [r[6:8] for r in raw]
                mesh['idx'] = struct.unpack_from('<%dH' % ic, d, istart)
            meshes.append(mesh)
        elif t == 3:
            o[0] += 3
            for _ in range(i32()):
                rs(); o[0] += 64
            vc = i32(); o[0] += vc * 76
            ic = i32(); o[0] += ic * 2
            o[0] += 4 + 4 + 8
            meshes.append({'name': name, 'type': 3, 'vc': vc, 'chain': chain})
        else:
            raise ValueError('node type %d' % t)
        for _ in range(ch):
            node(chain)

    node([])
    return meshes, materials, textures
