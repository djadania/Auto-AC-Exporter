"""Where a car's triangles actually are.

    python trimap.py                          # every exported car, one line each
    python trimap.py "BASEDWORKS"             # the full breakdown for one car
    python trimap.py --stock                  # the same for stock Kunos cars, to compare

A total is not actionable. "1.3 million triangles" tells you the car is too heavy; it does
not tell you whether that is the body, the interior, the wheels or eight hundred bolt heads,
and those have completely different answers. This breaks the count down by top-level group,
by material and by individual mesh, so the reduction work can start from evidence.

TWO-SIDED SURFACES ARE COUNTED SEPARATELY. The exporter duplicates them as `*_BACK` meshes
with reversed winding, which doubles a mesh's cost and is invisible from outside. Knowing
that share matters because turning the option off is the single cheapest reduction available
and it needs no new code at all.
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

    def u8(self):
        v = self.d[self.p]
        self.p += 1
        return v

    def s(self):
        n = self.i32()
        v = self.d[self.p:self.p + n].decode('utf-8', 'ignore')
        self.p += n
        return v

    def skip(self, n):
        self.p += n


def scan(path):
    """Every mesh in a kn5: name, material, triangles, and its top-level group."""
    data = open(path, 'rb').read()
    r = Reader(data)

    if data[:6] != b'sc6969':
        raise ValueError('not a kn5')

    r.skip(6)
    version = r.i32()
    if version > 5:
        r.i32()

    textures = 0
    texture_bytes = 0
    for _ in range(r.i32()):
        r.i32()
        r.s()
        n = r.i32()
        r.skip(n)
        textures += 1
        texture_bytes += n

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

    meshes = []
    nodes = []

    def node(depth, group):
        ntype = r.i32()
        name = r.s()
        kids = r.i32()
        r.u8()
        nodes.append({'name': name, 'depth': depth, 'type': ntype})

        #: the first node below the root names the group a mesh belongs to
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
            r.skip(count * stride)
            icount = r.i32()
            r.skip(icount * 2)
            mat = r.i32()
            r.skip(29 if ntype == 2 else 12)
            meshes.append({
                'name': name,
                'material': materials[mat] if 0 <= mat < len(materials) else '?',
                'tris': icount // 3,
                'verts': count,
                'group': here or '(root)',
                'back': name.endswith('_BACK'),
            })

        for _ in range(kids):
            node(depth + 1, here)

    node(0, None)
    return meshes, textures, texture_bytes, nodes


#: Nodes AC addresses by name, which therefore have to sit where it looks for them - all
#: direct children of the car root, except the floor pan we generate inside BODY.
#:
#: COCKPIT_HR IS DEPTH 1, AND THIS FILE PREVIOUSLY SAID 2. That came from reading our own
#: writer's intent rather than from any car, which is circular: it made our own layout the
#: standard. Measured since across 55 stock Kunos cars, COCKPIT_HR is a root child in 55 of
#: 55 - they have no BODY container at all. Check a convention against the fleet, not
#: against the code that implements it.
EXPECTED_DEPTH = {
    'BODY': 1,
    'COCKPIT_HR': 1,
    'BODY_FLOOR': 2,
    'HUB_LF': 1, 'HUB_RF': 1, 'HUB_LR': 1, 'HUB_RR': 1,
    'SUSP_LF': 1, 'SUSP_RF': 1, 'SUSP_LR': 1, 'SUSP_RR': 1,
}

#: not every car has these - an open car has no interior, and the floor pan is a setting.
#: Absent is fine; in the WRONG PLACE never is.
OPTIONAL = ('COCKPIT_HR', 'BODY_FLOOR')


def misplaced(nodes):
    """Structural nodes that are missing, or nested somewhere they should not be.

    A NODE THAT OVER-DECLARES ITS CHILDREN STILL PARSES TO THE LAST BYTE. It swallows
    whatever follows it instead, so the file stays well formed and the car still loads -
    only some of it is now drawn at the wrong node's position. That is how COCKPIT_HR came
    to contain HUB_LF and HUB_RF, with both front wheels rendered down at the cockpit, and
    the whole-file parse check said nothing because nothing was wrong with the bytes.

    Reading each structural name back and asking WHERE IT ENDED UP is the check that
    catches it, and it costs one walk of a tree that is already being walked."""
    #: OUR CARS ONLY. These names are this exporter's convention, not AC's: Kunos ship no
    #: BODY container and no HUB nodes at all, so running this over the stock fleet reported
    #: "BODY MISSING" and four "HUB_* MISSING" on a perfectly good Porsche. A check that
    #: cries wolf on correct files is worse than no check. Our root is always model.fbx.
    if not nodes or nodes[0]['name'] != 'FBX: model.fbx':
        return []

    where = {}
    for n in nodes:
        where.setdefault(n['name'], n['depth'])

    out = []
    for name, depth in sorted(EXPECTED_DEPTH.items()):
        if name not in where:
            #: a car with no interior has no COCKPIT_HR, and that is correct
            if name not in OPTIONAL:
                out.append('%s MISSING' % name)
        elif where[name] != depth:
            out.append('%s at depth %d, expected %d' % (name, where[name], depth))
    return out


def totals(meshes):
    tris = sum(m['tris'] for m in meshes)
    back = sum(m['tris'] for m in meshes if m['back'])
    return tris, back


def by(meshes, key):
    out = {}
    for m in meshes:
        out[m[key]] = out.get(m[key], 0) + m['tris']
    return sorted(out.items(), key=lambda kv: -kv[1])


def lods(car):
    """What lods.ini claims, and whether those files exist."""
    path = os.path.join(car, 'data', 'lods.ini')
    if not os.path.isfile(path):
        return None
    found = []
    current = None
    for line in open(path, encoding='utf-8', errors='ignore'):
        line = line.split(';')[0].strip()
        if line.startswith('['):
            current = {'section': line.strip('[]')}
            found.append(current)
        elif '=' in line and current is not None:
            k, v = line.split('=', 1)
            current[k.strip().upper()] = v.strip()
    return found


def duplicate_names(meshes, nodes):
    """Mesh names used more than once.

    kn5 allows it and AC renders it fine, so this is invisible until something tries to
    POINT at a mesh by name - brakes.ini's [DISCS_GRAPHICS], mirrors.ini, lights.ini, and the
    LOD lists, none of which can address one of two meshes spelt the same. Content Manager
    renames them itself (F_TYRE_0___$unique:0) and REWRITES model.kn5 in place to do it, so
    the installed car silently stops matching the export.

    One captured wheel and one suspension assembly are copied to both sides, which is where
    these came from: 14 duplicated names on a car with no suspension meshes, 31 with them.
    """
    if not nodes or nodes[0]['name'] != 'FBX: model.fbx':
        return []

    seen = {}
    for m in meshes:
        seen[m['name']] = seen.get(m['name'], 0) + 1
    return sorted('%s used by %d meshes' % (k, v) for k, v in seen.items() if v > 1)


def ladder_problems(car, base_tris=None):
    """Everything wrong with a car's LOD ladder that can be seen from the files.

    Two faults, and neither announces itself in game - the car just runs slower or
    disappears at some distance nobody thinks to test:

    A LEVEL HEAVIER THAN THE ONE BEFORE IT. Measured on the Longtail: LOD C came out at
    94,509 against LOD B's 51,796 while covering a LONGER range, so AC drew more of the car
    at 45-201 m than at 15-45 m. Cause is meshoptimizer specifically - handed the interior at
    a 0.66% target it returned it 100% unchanged and logged nothing, while CM's own CockpitLr
    stage took the same meshes to 10.85% happily. MeshLab and Blender both order the ladder
    correctly, so the check is for the tool, not for the car.

    A GAP IN THE DISTANCES. Turning a broken level off is the sane response to the above, but
    dropping [LOD_2] leaves LOD_1 ending at 45 and LOD_3 starting at 201, and AC is then
    asked what to draw at 100 m with nothing declared for it. Whoever disables a level has to
    stretch its neighbour over the hole.
    """
    entries = lods(car)
    if not entries:
        return []

    out = []
    steps = []

    for e in entries:
        if 'FILE' not in e or 'IN' not in e or 'OUT' not in e:
            continue
        path = os.path.join(car, e['FILE'])
        tris = None
        if os.path.isfile(path):
            try:
                lm, _t, _b, _n = scan(path)
                tris = sum(x['tris'] for x in lm)
            except Exception:
                out.append('%s: %s will not parse' % (e['section'], e['FILE']))
        else:
            out.append('%s: %s IS MISSING' % (e['section'], e['FILE']))
        try:
            steps.append((float(e['IN']), float(e['OUT']), e['section'], e['FILE'], tris))
        except ValueError:
            pass

    steps.sort()

    for i in range(len(steps) - 1):
        gap = steps[i + 1][0] - steps[i][1]
        if abs(gap) > 0.001:
            out.append('%s ends at %g but %s starts at %g - %s of %g m'
                       % (steps[i][2], steps[i][1], steps[i + 1][2], steps[i + 1][0],
                          'GAP' if gap > 0 else 'overlap', abs(gap)))

    #: heaviest first is the whole point of a ladder
    for i in range(len(steps) - 1):
        a, b = steps[i], steps[i + 1]
        if a[4] and b[4] and b[4] > a[4]:
            out.append('%s is HEAVIER than %s (%s vs %s tris) at a greater distance'
                       % (b[2], a[2], '{:,}'.format(b[4]), '{:,}'.format(a[4])))

    if steps and base_tris:
        first = steps[0]
        if first[4] and first[4] > base_tris:
            out.append('%s is heavier than the base model' % first[2])

    return out


def main_kn5(car):
    """The car's own model, which is not always called model.kn5.

    The exporter writes model.kn5; Kunos name it after the car and put the LOD ladder
    beside it as <name>_LOD_B.kn5 and so on. Pick the biggest kn5 that is neither a
    collider nor a LOD, which is right for both conventions.
    """
    best, size = None, -1
    for f in glob.glob(os.path.join(car, '*.kn5')):
        low = os.path.basename(f).lower()
        if 'collider' in low or '_lod_' in low or low.endswith('_lod.kn5'):
            continue
        n = os.path.getsize(f)
        if n > size:
            best, size = f, n
    return best


def lod_files(car):
    """The LOD ladder beside the model, in order."""
    out = []
    for f in sorted(glob.glob(os.path.join(car, '*.kn5'))):
        low = os.path.basename(f).lower()
        if '_lod_' in low or low.endswith('_lod.kn5'):
            out.append(f)
    return out


def summary(car):
    name = os.path.basename(car)
    kn5 = main_kn5(car)
    if kn5 is None:
        return None
    meshes, textures, texture_bytes, nodes = scan(kn5)
    tris, back = totals(meshes)
    return {
        'name': name, 'tris': tris, 'back': back, 'meshes': len(meshes),
        'textures': textures, 'texture_mb': texture_bytes / 1048576.0,
        'size_mb': os.path.getsize(kn5) / 1048576.0, 'data': meshes, 'path': car,
        'misplaced': misplaced(nodes), 'ladder': ladder_problems(car, tris),
        'dupes': duplicate_names(meshes, nodes),
    }


def one_line(s):
    return ('%-44s %9s tris  %6s two-sided (%2.0f%%)  %4d meshes  %6.1f MB'
            % (s['name'][:44], '{:,}'.format(s['tris']), '{:,}'.format(s['back']),
               100.0 * s['back'] / max(s['tris'], 1), s['meshes'], s['size_mb']))


def detail(s):
    print(one_line(s))
    print()

    if s['misplaced']:
        print('  NODE TREE IS WRONG')
        for problem in s['misplaced']:
            print('    %s' % problem)
        print()

    if s['dupes']:
        print('  DUPLICATE MESH NAMES (%d)' % len(s['dupes']))
        for problem in s['dupes'][:10]:
            print('    %s' % problem)
        print()

    if s['ladder']:
        print('  LOD LADDER IS WRONG')
        for problem in s['ladder']:
            print('    %s' % problem)
        print()

    real = s['tris'] - s['back']
    print('  %s triangles: %s once-sided, %s duplicated for two-sided surfaces'
          % ('{:,}'.format(s['tris']), '{:,}'.format(real), '{:,}'.format(s['back'])))
    print('  %d textures, %.1f MB of them, %.1f MB of kn5 in total'
          % (s['textures'], s['texture_mb'], s['size_mb']))
    print()

    print('  BY GROUP')
    for group, n in by(s['data'], 'group')[:12]:
        print('    %-40s %9s  %4.1f%%'
              % (group[:40], '{:,}'.format(n), 100.0 * n / max(s['tris'], 1)))

    print()
    print('  BY MATERIAL (top 12)')
    for mat, n in by(s['data'], 'material')[:12]:
        print('    %-40s %9s  %4.1f%%'
              % (mat[:40], '{:,}'.format(n), 100.0 * n / max(s['tris'], 1)))

    print()
    print('  BIGGEST MESHES (top 12)')
    for m in sorted(s['data'], key=lambda m: -m['tris'])[:12]:
        print('    %-40s %9s  %s'
              % (m['name'][:40], '{:,}'.format(m['tris']), m['material'][:22]))

    print()
    ladder = lod_files(s['path'])
    if ladder:
        print('  LOD FILES BESIDE THE MODEL')
        for f in ladder:
            try:
                lm, _t, _b, _n = scan(f)
                n = sum(x['tris'] for x in lm)
                print('    %-34s %9s  %4.0f%% of LOD 0'
                      % (os.path.basename(f)[:34], '{:,}'.format(n),
                         100.0 * n / max(s['tris'], 1)))
            except Exception as problem:
                print('    %-34s unreadable (%s)' % (os.path.basename(f)[:34], problem))
        print()

    found = lods(s['path'])
    if not found:
        print('  LODS: no lods.ini')
    else:
        print('  LODS')
        for entry in found:
            if 'FILE' not in entry:
                continue
            there = os.path.isfile(os.path.join(s['path'], entry['FILE']))
            count = ''
            if there:
                try:
                    lm, _t, _b, _n = scan(os.path.join(s['path'], entry['FILE']))
                    count = '%s tris' % '{:,}'.format(sum(x['tris'] for x in lm))
                except Exception:
                    count = 'unreadable'
            print('    %-22s %-26s %s'
                  % (entry['section'], entry['FILE'],
                     count if there else 'FILE MISSING'))


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    root = STOCK if '--stock' in sys.argv else EXPORTS

    cars = sorted(glob.glob(os.path.join(root, '*')))
    if args:
        cars = [c for c in cars if args[0].lower() in os.path.basename(c).lower()]

    made = []
    broken = []
    for car in cars:
        try:
            s = summary(car)
        except Exception as problem:
            #: REPORTED, NOT SWALLOWED. A kn5 that will not parse is a kn5 that is wrong,
            #: and hiding that behind "no cars found" is how a malformed export got shipped
            #: and looked fine: the exporter had promised a node it did not write, so every
            #: node after it was read at the wrong offset. This walk is the cheapest check
            #: there is that a written car is structurally sound - let it speak.
            broken.append((os.path.basename(car), problem))
            s = None
        if s:
            made.append(s)

    for name, problem in broken:
        print('MALFORMED  %-40s %s' % (name[:40], str(problem)[:70]))
    if broken:
        print()

    if not made:
        print('no readable cars found')
        return 1

    if len(made) == 1:
        detail(made[0])
        return 0

    made.sort(key=lambda s: -s['tris'])
    for s in made:
        print(one_line(s))
        for problem in s['misplaced']:
            print('    NODE TREE: %s' % problem)
        for problem in s['ladder']:
            print('    LOD LADDER: %s' % problem)
        if s['dupes']:
            print('    DUPLICATE MESH NAMES: %d' % len(s['dupes']))

    print()
    values = sorted(s['tris'] for s in made)
    mid = values[len(values) // 2]
    print('%d cars, median %s triangles, heaviest %s'
          % (len(made), '{:,}'.format(mid), '{:,}'.format(values[-1])))
    return 0


if __name__ == '__main__':
    sys.exit(main())
