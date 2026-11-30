"""What shader and what numbers a kn5 actually gives each material.

    python matdump.py "Deus Can Am"            # every material in one exported car
    python matdump.py "Deus Can Am" steel      # only materials matching a substring
    python matdump.py --stock ks_toyota_ae86   # the same for a stock Kunos car

A material that looks wrong in game is a shader plus seven numbers plus a set of texture
slots, and guessing which of those is at fault from a screenshot does not work. The point of
this is to put ours and Kunos' side by side in the same format so the difference is readable
rather than inferred.
"""
import glob
import os
import struct
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import localpaths  # noqa: E402

EXPORTS = localpaths.EXPORTS
STOCK = 'D:/SteamLibrary/steamapps/common/assettocorsa/content/cars'


class Reader(object):
    def __init__(self, data):
        self.d = data
        self.p = 0

    def i32(self):
        v = struct.unpack_from('<i', self.d, self.p)[0]
        self.p += 4
        return v

    def i16(self):
        v = struct.unpack_from('<h', self.d, self.p)[0]
        self.p += 2
        return v

    def f32(self):
        v = struct.unpack_from('<f', self.d, self.p)[0]
        self.p += 4
        return v

    def s(self):
        n = self.i32()
        v = self.d[self.p:self.p + n].decode('utf-8', 'ignore')
        self.p += n
        return v

    def skip(self, n):
        self.p += n


def materials(path):
    """Name, shader, blend/alpha flags, float properties and texture slots."""
    data = open(path, 'rb').read()
    r = Reader(data)

    if data[:6] != b'sc6969':
        raise ValueError('not a kn5')

    r.skip(6)
    version = r.i32()
    if version > 5:
        r.i32()

    #: textures are name + blob; only the names matter here
    texnames = []
    for _ in range(r.i32()):
        r.i32()
        texnames.append(r.s())
        r.skip(r.i32())

    out = []
    for _ in range(r.i32()):
        m = {'name': r.s(), 'shader': r.s(), 'blend': r.i16()}
        m['alpha'] = r.i32() if version > 4 else None

        props = {}
        for _ in range(r.i32()):
            k = r.s()
            props[k] = r.f32()
            #: each property carries a fixed 36-byte tail AC does not read back
            r.skip(36)
        m['props'] = props

        slots = {}
        for _ in range(r.i32()):
            k = r.s()
            r.i32()
            slots[k] = r.s()
        m['slots'] = slots
        out.append(m)

    return out, texnames


def emissives(path):
    """Each material's ksEmissive and its nine trailing floats.

    A kn5 property is a float, then a vec2, a vec3 and a vec4, and AC reads each property from
    the slot of ITS OWN TYPE. ksEmissive is a colour, so it lives in the vec3 - entries 2 to 4
    of the tail - and a value written into the leading float is read as black. `materials`
    above keeps only that leading float, which is why this exists.
    """
    data = open(path, 'rb').read()
    r = Reader(data)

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

    out = []
    for _ in range(r.i32()):
        name = r.s()
        r.s()
        r.i16()
        if version > 4:
            r.i32()

        found = None
        for _p in range(r.i32()):
            k = r.s()
            lead = r.f32()
            tail = [r.f32() for _ in range(9)]
            if k == 'ksEmissive':
                found = [lead] + tail

        for _t in range(r.i32()):
            r.s()
            r.i32()
            r.s()

        if found is not None:
            out.append((name, found))

    return out


#: The seven numbers that decide how a surface reads, in the order the exporter writes them.
ORDER = ['ksAmbient', 'ksDiffuse', 'ksSpecular', 'ksSpecularEXP',
         'fresnelC', 'fresnelEXP', 'fresnelMaxLevel']


def show(path, needle):
    mats, texnames = materials(path)
    print(os.path.basename(os.path.dirname(path)))
    print('  %d materials, %d textures' % (len(mats), len(texnames)))

    for m in mats:
        if needle and needle.lower() not in m['name'].lower():
            continue

        print()
        print('  %s' % m['name'])
        print('    shader %-24s blend %s  alphaTested %s'
              % (m['shader'], m['blend'], m['alpha']))

        seven = '  '.join('%s %.3f' % (k.replace('ks', '').replace('fresnel', 'fr'),
                                       m['props'][k])
                          for k in ORDER if k in m['props'])
        if seven:
            print('    %s' % seven)

        rest = [k for k in sorted(m['props']) if k not in ORDER]
        if rest:
            print('    %s' % '  '.join('%s %.3f' % (k, m['props'][k]) for k in rest))

        for k in sorted(m['slots']):
            if m['slots'][k]:
                print('    %-16s %s' % (k, m['slots'][k]))


def main():
    args = [a for a in sys.argv[1:]]
    root = EXPORTS

    if '--stock' in args:
        args.remove('--stock')
        root = STOCK

    needle = args[1] if len(args) > 1 else None
    want = args[0] if args else ''

    hits = [d for d in sorted(os.listdir(root)) if want.lower() in d.lower()]
    if not hits:
        print('no car matching %r under %s' % (want, root))
        return

    for d in hits:
        for kn5 in sorted(glob.glob(os.path.join(root, d, '*.kn5'))):
            if os.path.basename(kn5).startswith('lod'):
                continue
            show(kn5, needle)


if __name__ == '__main__':
    main()
