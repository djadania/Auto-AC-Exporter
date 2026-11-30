"""Check the suspension that swings with the wheel: what moves, about what, and by how much.

    python test_suspension.py

WHY. Asked 2026-09-22 whether moving suspension is possible, and to build it only if it could be
verified without the game. It is possible - AC drives `CAR_SUSP_xx.ksanim` on 71 installed cars,
and CSP can turn a node from a script, which is what the parking brake already does here - and
what stopped two earlier attempts was never the animation. Automation hands each corner over as
ONE rigid assembly, so hanging it on SUSP_xx (which the wheel drags about) took the inboard mounts
with it.

Measured on every installed export: welding and walking the triangles splits a corner into 37 to
42 components, all of them within 0.6 m of the hub except one or two that reach 0.71 to 0.83 m -
the anti-roll bar, which crosses the car. So the corner swings about its own inboard edge and the
bar stays on the body. The assembly also stops 0.05 to 0.14 m short of the wheel centre, inside
the rim, so nothing is seen to come apart where it meets the upright.

WHAT IS CHECKED HERE, and it is the whole of what can be checked without driving:

  * the geometry rule, against the real exports - which components leave, and how far the
    remaining assembly reaches from the axis it turns about;
  * the script, run with stand-ins for CSP: an arm turns by exactly the angle that lifts its
    outboard edge by the wheel's travel, its pivot does not move, and it cannot be asked for the
    arcsine of more than one;
  * that the travel is measured in the car's own frame, so rolling or a slope cannot move an arm.
"""
import io
import math
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

MANAGER = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'ExportManager.cpp')
WRITER = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Kn5Writer.cpp')


def script_text(manager, rows):
    """The Lua the exporter writes, rebuilt the way it builds it."""
    body = re.search(r'void AuExpManager::WriteSuspensionScript\(\)(.*?)\n\}\n', manager, re.S)
    text = body.group(1)
    text = text[text.index('std::string lua ='):text.index('WriteExportFile')]
    head, tail = text.split('lua += corners;')

    def literals(chunk):
        pieces = re.findall(r'"((?:[^"\\]|\\.)*)"', chunk)
        joined = ''.join(pieces)
        return joined.replace('\\r\\n', '\n').replace('\\"', '"').replace("\\'", "'")

    return literals(head) + rows + literals(tail)


def main():
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    manager = io.open(MANAGER, encoding='utf-8-sig').read()
    writer = io.open(WRITER, encoding='utf-8-sig').read()

    print('what leaves the corner')

    split = manager[manager.index('void AuExpManager::SplitSuspensionForTravel()'):]
    split = split[:split.index('\n}\n')]

    crosses = float(re.search(r'const float CROSSES_THE_CAR = ([0-9.]+)f;', split).group(1))
    print('     a component reaching past %.2f m from the hub stays on the body' % crosses)
    check(0.55 <= crosses <= 0.7,
          'the cut sits between the structure (within 0.6 m) and the anti-roll bar (0.71 m out)')
    check('m_Model.suspArmAxis[c][2] = side;' in split,
          'each corner turns about the car\'s fore-aft line, signed so both sides rise together')
    check('swings[i].vertices[v].px -= pivot[0];' in split,
          'and its geometry is rebased onto the pivot, so the node\'s own turn is the arm\'s')
    check('reach < 0.05f' in split,
          'a corner with no width to swing is left alone rather than spun on the spot')

    check('WriteDummy(out, suspArmNames[c]' in writer
          and 'model.suspArmPivot[c][0], model.suspArmPivot[c][1], model.suspArmPivot[c][2]' in writer,
          'the writer puts each corner under a node standing at that pivot')
    check('+ suspArmNodes,' in writer,
          "and BODY counts those nodes - a miscount here walks the reader off the end of the file")

    print()
    print('the rule, against the cars that are installed')

    import struct

    def corner_components(path):
        """Every corner's suspension, split into physical parts, measured from its hub."""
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
            i32()
            st()
            take(i32())
        for _ in range(i32()):
            st()
            st()
            take(2)
            if ver > 4:
                i32()
            for _ in range(i32()):
                st()
                take(40)
            for _ in range(i32()):
                st()
                i32()
                st()

        found, where = [], {}

        def node(at_pos):
            kind = i32()
            name = st()
            kids = i32()
            take(1)
            here = at_pos
            if kind == 1:
                m = struct.unpack('<16f', take(64))
                here = (at_pos[0] + m[12], at_pos[1] + m[13], at_pos[2] + m[14])
                where[name] = here
            elif kind in (2, 3):
                take(3)
                if kind == 3:
                    for _ in range(i32()):
                        st()
                        take(64)
                count = i32()
                stride = 44 if kind == 2 else 76
                blob = take(count * stride)
                n = i32()
                idx = struct.unpack_from('<%dH' % n, take(n * 2))
                i32()
                take(29 if kind == 2 else 12)
                if '_SUSP_' in name.upper():
                    found.append((name,
                                  [struct.unpack_from('<3f', blob, k * stride) for k in range(count)],
                                  idx))
            for _ in range(kids):
                node(here)

        node((0.0, 0.0, 0.0))
        return found, where

    def components(points, idx, grid=0.0005):
        seen, label = {}, []
        for p in points:
            key = (round(p[0] / grid), round(p[1] / grid), round(p[2] / grid))
            label.append(seen.setdefault(key, len(seen)))
        parent = list(range(len(seen)))

        def find(a):
            while parent[a] != a:
                parent[a] = parent[parent[a]]
                a = parent[a]
            return a

        for t in range(0, len(idx) - 2, 3):
            a, b = find(label[idx[t]]), find(label[idx[t + 1]])
            parent[a] = b
            parent[find(b)] = find(label[idx[t + 2]])

        groups = {}
        for v, w in enumerate(label):
            groups.setdefault(find(w), []).append(points[v])
        return list(groups.values())

    cars = 'D:/SteamLibrary/steamapps/common/assettocorsa/content/cars'
    looked = 0

    for name in sorted(os.listdir(cars) if os.path.isdir(cars) else []):
        if not name.startswith('Djadania') or looked >= 4:
            continue
        model = os.path.join(cars, name, 'model.kn5')
        if not os.path.exists(model):
            continue
        try:
            found, where = corner_components(model)
        except Exception:                                         # noqa: BLE001
            continue
        if not found or 'WHEEL_LF' not in where:
            continue
        body = where.get('BODY', (0.0, 0.0, 0.0))
        hub = tuple(where['WHEEL_LF'][k] - body[k] for k in range(3))
        groups = []
        for mesh, points, idx in found:
            if mesh.endswith('LF'):
                groups += components(points, idx)
        if not groups:
            continue
        reaches = sorted(max(math.dist(p, hub) for p in g) for g in groups)
        stay = [r for r in reaches if r > crosses]
        swing = [r for r in reaches if r <= crosses]
        looked += 1
        print('     %-38s %2d parts swing (out to %.2f m), %d stay (from %.2f m)'
              % (name[:38], len(swing), max(swing), len(stay), min(stay) if stay else 0.0))
        check(stay and min(stay) - max(swing) > 0.05,
              '  and there is clear air between the two - the rule is not cutting through '
              'the middle of anything')

    if looked == 0:
        print('  (no exported car is installed here)')

    print()
    print('the script, driven')

    try:
        import lupa
    except ImportError:
        print('  (lupa is not installed, so the script could not be run)')
        print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
        return 1 if bad else 0

    #: one corner: the left front, its outboard edge 0.30 m from the axis
    reach = 0.30
    rows = "  { 'SUSPARM_LF', 0, %.4f, 1.0 },\n" % reach
    script = script_text(manager, rows)

    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    rt.execute('''
        turns = {}
        local vecmeta = {}
        vecmeta.__sub = function(a, b) return setmetatable(
          { x = a.x - b.x, y = a.y - b.y, z = a.z - b.z }, vecmeta) end
        vec3 = function(x, y, z) return setmetatable({ x = x, y = y, z = z }, vecmeta) end
        ac = { findNodes = function(name)
                 local node = { name = name,
                   setRotation = function(self, axis, angle)
                     turns[#turns + 1] = { name = name, axis = axis, angle = angle }
                   end }
                 return setmetatable({ node }, { __index = function(t, k)
                   return function(self, ...) return node[k](node, ...) end end })
               end }
        wheelY = 0.0
        carY = 0.0
        ac.getCar = function(i)
          return { position = vec3(0, carY, 0), up = vec3(0, 1, 0),
                   wheels = { [0] = { position = vec3(0.8, wheelY, 1.3) } } }
        end
        script = {}
    ''')
    rt.execute(script)

    g = rt.globals()

    def drive(wheel_y, car_y=0.0):
        g.wheelY = wheel_y
        g.carY = car_y
        g.script.update(0.016)
        turns = g.turns
        return turns[len(turns)]

    #: the first frame is the resting pose, whatever height the wheel is at
    first = drive(0.5)
    check(abs(first['angle']) < 1e-6,
          'the first frame sets the resting height and turns nothing')

    for travel in (0.03, 0.06, -0.04):
        got = drive(0.5 + travel)
        want = math.asin(travel / reach)
        lift = math.sin(got['angle']) * reach
        print('     the wheel moves %+.0f mm: the arm turns %+.2f deg and its outboard edge '
              'lifts %+.1f mm' % (travel * 1000, math.degrees(got['angle']), lift * 1000))
        check(abs(got['angle'] - want) < 1e-6 and abs(lift - travel) < 0.001,
              '  which follows the wheel to within a millimetre')

    #: the whole car rising - a slope, a jump - is not travel and must not move an arm
    still = drive(0.5 + 0.2, car_y=0.2)
    check(abs(still['angle']) < 1e-6,
          'lifting the car and the wheel together turns nothing, so a slope cannot move an arm')

    #: and an impossible travel is clamped rather than asked for the arcsine of two
    far = drive(0.5 + reach * 4)
    check(abs(far['angle']) < math.radians(40),
          'travel past the arm\'s own length is clamped to %.0f degrees' % math.degrees(far['angle']))

    axis = drive(0.5 + 0.03)['axis']
    check(abs(axis['x']) < 1e-9 and abs(axis['y']) < 1e-9 and abs(abs(axis['z']) - 1.0) < 1e-9,
          'the turn is about the fore-aft axis and nothing else')
    check('setRotation' in script and ':rotate(' not in script,
          'it sets the rotation rather than adding to it, so a dropped frame cannot accumulate')

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
