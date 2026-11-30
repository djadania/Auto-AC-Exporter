"""A reader for Assetto Corsa's .kn5 model format.

Recovered from the community readers and verified by parsing real files to EXACTLY ZERO BYTES
REMAINING - which is the only check that proves a binary format is understood rather than
approximately understood. `parse` raises if anything is left over, so a silently wrong offset
cannot pass unnoticed.

The format, little-endian throughout, strings being an int32 length plus UTF-8 bytes:

    "sc6969" | version int32 | if version > 5: one more int32
    textures   count, then per texture: type int32, name, size int32, blob
    materials  count, then per material: name, shader, int16, [version > 4] int32,
               propCount, per prop: name, float, 36 bytes padding,
               slotCount, per slot: sampler, slot int32, texture name
    nodes      recursive: type int32, name, childCount int32, one byte
        type 1 dummy    16 floats, ROW MAJOR, translation in 12/13/14
        type 2 mesh     3 bytes (castShadows, isVisible, isTransparent - real files are
                        1/1/0), vertexCount, verts at 44 bytes (pos 3f, normal 3f, uv 2f,
                        tangent 3f), indexCount, uint16 indices, materialID int32, 29 bytes
        type 3 skinned  3 bytes, boneCount, per bone (name + 64 byte matrix), verts at 76
                        bytes, indices, materialID, 12 bytes

Used as a library, or run directly for a summary:

    python kn5read.py <file.kn5> [more.kn5 ...]
"""
import struct
import sys


class Kn5Error(Exception):
    pass


class Reader(object):
    def __init__(self, blob):
        self.b = blob
        self.i = 0

    def take(self, n):
        if self.i + n > len(self.b):
            raise Kn5Error('ran off the end at %d wanting %d of %d' % (self.i, n, len(self.b)))

        out = self.b[self.i:self.i + n]
        self.i += n
        return out

    def u8(self):
        return struct.unpack_from('<B', self.b, self.i - 0)[0] if False else self.take(1)[0]

    def i16(self):
        return struct.unpack('<h', self.take(2))[0]

    def i32(self):
        return struct.unpack('<i', self.take(4))[0]

    def u32(self):
        return struct.unpack('<I', self.take(4))[0]

    def f32(self):
        return struct.unpack('<f', self.take(4))[0]

    def string(self):
        n = self.i32()

        if n < 0 or self.i + n > len(self.b):
            raise Kn5Error('bad string length %d at %d' % (n, self.i))

        return self.take(n).decode('utf-8', 'replace')


class Mesh(object):
    def __init__(self, name, positions, triangles, material):
        self.name = name
        self.positions = positions
        self.triangles = triangles
        self.material = material

    def bounds(self):
        if not self.positions:
            return None

        lo = [min(p[a] for p in self.positions) for a in range(3)]
        hi = [max(p[a] for p in self.positions) for a in range(3)]
        return lo, hi


class Model(object):
    def __init__(self):
        self.version = 0
        self.textures = []
        self.materials = []
        self.meshes = []
        self.dummies = []

    @property
    def triangles(self):
        return sum(m.triangles for m in self.meshes)

    @property
    def vertices(self):
        return sum(len(m.positions) for m in self.meshes)

    def bounds(self):
        pts = [p for m in self.meshes for p in m.positions]

        if not pts:
            return None

        lo = [min(p[a] for p in pts) for a in range(3)]
        hi = [max(p[a] for p in pts) for a in range(3)]
        return lo, hi


def parse(path, keep_positions=True):
    """The whole file, or an exception. Nothing is returned half-read."""
    blob = open(path, 'rb').read()
    r = Reader(blob)

    if r.take(6) != b'sc6969':
        raise Kn5Error('not a kn5: bad magic')

    model = Model()
    model.version = r.i32()

    if model.version > 5:
        r.i32()

    for _ in range(r.i32()):
        r.i32()                                   # texture type
        name = r.string()
        size = r.i32()
        r.take(size)
        model.textures.append(name)

    for _ in range(r.i32()):
        name = r.string()
        shader = r.string()
        r.i16()

        if model.version > 4:
            r.i32()

        props = {}

        for _ in range(r.i32()):
            pname = r.string()
            props[pname] = r.f32()
            r.take(36)

        slots = []

        for _ in range(r.i32()):
            sampler = r.string()
            r.i32()
            slots.append((sampler, r.string()))

        model.materials.append({'name': name, 'shader': shader,
                                'props': props, 'slots': slots})

    def node(depth):
        kind = r.i32()
        name = r.string()
        children = r.i32()
        r.take(1)

        if kind == 1:
            m = [r.f32() for _ in range(16)]

            #: The WHOLE matrix, not just where the node sits. The basis is what says which way
            #: a node's own axes point, and AC turns STEER_HR about one of them - so reading a
            #: stock car's is the only way to learn which one without guessing.
            model.dummies.append((name, (m[12], m[13], m[14]), tuple(m)))

        elif kind in (2, 3):
            r.take(3)

            if kind == 3:
                for _ in range(r.i32()):
                    r.string()
                    r.take(64)

            stride = 44 if kind == 2 else 76
            count = r.i32()
            raw = r.take(count * stride)

            positions = []

            if keep_positions:
                for v in range(count):
                    positions.append(struct.unpack_from('<3f', raw, v * stride))

            n = r.i32()
            r.take(n * 2)
            material = r.i32()
            r.take(29 if kind == 2 else 12)

            model.meshes.append(Mesh(name, positions, n // 3, material))

        else:
            raise Kn5Error('unknown node type %d for %r' % (kind, name))

        for _ in range(children):
            node(depth + 1)

    node(0)

    #: THE WHOLE POINT OF THIS CHECK. A misread field usually still parses - it just leaves
    #: bytes over, or eats into the next record and produces plausible nonsense.
    if r.i < len(blob):
        raise Kn5Error('%d bytes left over - the parse is wrong' % (len(blob) - r.i))

    return model


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 1

    for path in sys.argv[1:]:
        try:
            m = parse(path)
        except (Kn5Error, IOError) as e:
            print('%-60s FAILED: %s' % (path[-60:], e))
            continue

        b = m.bounds()
        size = ('%.2f x %.2f x %.2f m' % tuple(b[1][a] - b[0][a] for a in range(3))) if b else '-'

        print('%-52s v%d  %5d tris  %4d meshes  %3d mats  %s'
              % (path[-52:], m.version, m.triangles, len(m.meshes), len(m.materials), size))

    return 0


if __name__ == '__main__':
    sys.exit(main())
