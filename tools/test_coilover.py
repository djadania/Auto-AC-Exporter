"""Check the coilover that compresses: what is taken out of the swinging arm, and what the script
does with it, followed vertex by vertex through the wheel's travel on real geometry.

    python test_coilover.py

WHY. Reported 2026-09-26, the first time the swinging suspension was seen in game: the arms moved,
"but the spring and damper just move around instead of compressing". They were part of the rigid
assembly turning about its inboard edge. See SplitCoilover in ExportManager.cpp for how the
coilover is found and why.

WHAT IS CHECKED HERE, and it is everything short of looking at it:

  * the rule, mirrored from the C++ with its thresholds read out of the C++ source, against the
    corners of the installed exports - a spring where there is one, a damper tube where there is
    not, and nothing taken that belongs to the arm;
  * the generated script, run against a stand-in for CSP that turns nodes by EITHER sign
    convention, with the real parts baked into their node frames exactly as the writer does - and
    then every vertex followed through the wheel's travel: nothing may jump at rest, the top must
    stay on its mount, the bottom eye must stay on the arm, and the spring must stay seated
    between the two while it shortens.
"""
import io
import math
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

MANAGER = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'ExportManager.cpp')
WRITER = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Kn5Writer.cpp')
CARS = 'D:/SteamLibrary/steamapps/common/assettocorsa/content/cars'

#: cars whose corner is the full unsplit assembly on BODY, or the arm-split one on SUSPARM_xx
CANDIDATES = ['Djadania Bweb 1000r Racebweb II', 'Djadania Mars LXS', 'Djadania AVG GR3 GT3 EV',
              'Djadania Da Kar Major SR Superb', 'Djadania PS Lyft (27) Executive',
              'Djadania Mars Beret 1400', 'Djadania SHOWCAR - Bweb 1000r SUSPENSION TEST']


def read_corner(path, corner='LF'):
    """The corner's suspension parts in BODY's space, the hub, and where SUSPARM stands if any."""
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
    mats = []
    for _ in range(i32()):
        mats.append(st()); st(); take(2)
        if ver > 4:
            i32()
        for _ in range(i32()):
            st(); take(40)
        for _ in range(i32()):
            st(); i32(); st()

    found, world = [], {}

    def node(offset, below_body, skip):
        kind = i32(); name = st(); kids = i32(); take(1)
        here, inner, skipping = offset, below_body, skip
        if kind == 1:
            m = struct.unpack('<16f', take(64))
            here = (offset[0] + m[12], offset[1] + m[13], offset[2] + m[14])
            world[name] = here
            if name == 'BODY':
                inner = (0.0, 0.0, 0.0)
            elif below_body is not None:
                inner = (below_body[0] + m[12], below_body[1] + m[13], below_body[2] + m[14])
            if name.startswith(('COILTOP_', 'COILBOT_', 'SPRING_')):
                skipping = True       # already a coilover node: rotated, not ours to re-read
        else:
            take(3)
            if kind == 3:
                for _ in range(i32()):
                    st(); take(64)
            count = i32()
            stride = 44 if kind == 2 else 76
            blob = take(count * stride)
            n = i32()
            idx = struct.unpack_from('<%dH' % n, take(n * 2))
            mat = i32()
            take(29 if kind == 2 else 12)
            if ('_SUSP_' in name.upper() and name.upper().endswith(corner) and below_body is not None
                    and not skip):
                pts = [tuple(p + q for p, q in zip(struct.unpack_from('<3f', blob, k * stride), below_body))
                       for k in range(count)]
                found.append((name, mats[mat], pts, idx))
        for _ in range(kids):
            node(here, inner, skipping)

    node((0.0, 0.0, 0.0), None, False)
    body = world.get('BODY', (0.0, 0.0, 0.0))
    hub = tuple(world['WHEEL_' + corner][k] - body[k] for k in range(3)) if 'WHEEL_' + corner in world else None
    return found, hub


# ------------------------------------------------------------------------------------------------
# The rule, mirrored from SplitCoilover

def pieces_of(mesh, mat, pts, idx):
    keys, label = {}, []
    for p in pts:
        k = (int(p[0] * 2000.0 + 0.5), int(p[1] * 2000.0 + 0.5), int(p[2] * 2000.0 + 0.5))
        label.append(keys.setdefault(k, len(keys)))
    parent = list(range(len(keys)))

    def find(a):
        while parent[a] != a:
            parent[a] = parent[parent[a]]
            a = parent[a]
        return a
    for t in range(0, len(idx) - 2, 3):
        a, b, c = find(label[idx[t]]), find(label[idx[t + 1]]), find(label[idx[t + 2]])
        parent[a] = b
        parent[find(b)] = c
    groups = {}
    for t in range(0, len(idx) - 2, 3):
        groups.setdefault(find(label[idx[t]]), set()).update((idx[t], idx[t + 1], idx[t + 2]))
    return [dict(mesh=mesh, mat=mat, pts=[pts[v] for v in sorted(g)]) for g in groups.values()]


def dot(a, b):
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def sub(a, b):
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def describe(piece):
    pts = piece['pts']
    n = len(pts)
    c = tuple(sum(p[k] for p in pts) / n for k in range(3))
    m = [[sum((p[r] - c[r]) * (p[k] - c[k]) for p in pts) for k in range(3)] for r in range(3)]
    a = [0.3, 1.0, 0.2]
    for _ in range(200):
        nxt = [m[r][0] * a[0] + m[r][1] * a[1] + m[r][2] * a[2] for r in range(3)]
        ln = math.sqrt(dot(nxt, nxt))
        if ln < 1e-30:
            break
        a = [v / ln for v in nxt]
    if a[1] < 0:
        a = [-v for v in a]
    e1 = [a[1], -a[0], 0.0]
    if math.sqrt(dot(e1, e1)) < 0.3:
        e1 = [0.0, a[2], -a[1]]
    l1 = math.sqrt(dot(e1, e1))
    e1 = [v / l1 for v in e1]
    e2 = [a[1] * e1[2] - a[2] * e1[1], a[2] * e1[0] - a[0] * e1[2], a[0] * e1[1] - a[1] * e1[0]]
    hs, th, rs = [], [], []
    for p in pts:
        dd = sub(p, c)
        h = dot(dd, a)
        r = (dd[0] - h * a[0], dd[1] - h * a[1], dd[2] - h * a[2])
        hs.append(h)
        rs.append(math.sqrt(dot(r, r)))
        th.append(math.degrees(math.atan2(dot(r, e2), dot(r, e1))))
    lo, hi = min(hs), max(hs)
    covers = []
    for s in range(24):
        f = lo + (hi - lo) * s / 24.0
        t = lo + (hi - lo) * (s + 1) / 24.0
        ang = sorted(th[i] for i in range(n) if hs[i] >= f and (hs[i] < t or (s == 23 and hs[i] <= t)))
        if len(ang) < 3:
            continue
        gap = max([ang[0] + 360.0 - ang[-1]] + [ang[k] - ang[k - 1] for k in range(1, len(ang))])
        covers.append(360.0 - gap)
    covers.sort()
    piece.update(c=c, a=tuple(a), lo=lo, hi=hi, rmin=min(rs), rmax=max(rs),
                 cover=covers[len(covers) // 2] if covers else 360.0)
    return piece


def constants():
    cpp = io.open(MANAGER, encoding='utf-8-sig').read()
    body = cpp[cpp.index('void AuExpManager::SplitCoilover('):]
    body = body[:body.index('\n}\n')]
    return {k: float(v) for k, v in re.findall(r'const float ([A-Z_]+) = ([0-9.]+)f;', body)}, body


def split_coilover(pieces, K):
    spring = tube = None
    for p in pieces:
        length = p['hi'] - p['lo']
        if (length < K['LONGEST_FIRST'] or p['a'][1] < K['UPRIGHT'] or p['rmin'] < K['BORE']
                or p['rmin'] < K['HOLLOW'] * p['rmax']):
            continue
        if p['cover'] < K['HELIX']:
            if spring is None or p['rmax'] > spring['rmax']:
                spring = p
        elif tube is None or length > tube['hi'] - tube['lo']:
            tube = p
    seed = spring if spring is not None else tube
    if seed is None:
        return None
    s = seed
    out = s['rmax'] + K['CLEARANCE']
    group, top_h, bottom_h = [], -1e9, s['lo']
    for p in pieces:
        inside, ptop = True, -1e9
        for v in p['pts']:
            dd = sub(v, s['c'])
            h = dot(dd, s['a'])
            r = (dd[0] - h * s['a'][0], dd[1] - h * s['a'][1], dd[2] - h * s['a'][2])
            if math.sqrt(dot(r, r)) > out or h < s['lo'] - K['BELOW'] or h > s['hi'] + K['ABOVE']:
                inside = False
                break
            ptop = max(ptop, h)
        if inside and p is not s:
            dd = sub(p['c'], s['c'])
            h = dot(dd, s['a'])
            r = (dd[0] - h * s['a'][0], dd[1] - h * s['a'][1], dd[2] - h * s['a'][2])
            inside = math.sqrt(dot(r, r)) <= K['CENTRED'] * s['rmax']
        if not inside:
            continue
        group.append(p)
        top_h = max(top_h, ptop)
        if p is not s:
            bottom_h = min(bottom_h, dot(sub(p['c'], s['c']), s['a']))
    if top_h - bottom_h < K['SHORTEST']:
        return None
    middle = (top_h + bottom_h) / 2.0
    coil_r = (s['rmin'] + s['rmax']) / 2.0
    for p in group:
        if p is spring:
            p['to'] = 'spring'
            continue
        p['to'] = 'top' if dot(sub(p['c'], s['c']), s['a']) > middle else 'bottom'
        #what the spring sits on rides with the bottom, whatever its centre says - as SplitCoilover
        if spring is not None and p['to'] == 'top':
            for v in p['pts']:
                dd = sub(v, s['c'])
                h = dot(dd, s['a'])
                r = (dd[0] - h * s['a'][0], dd[1] - h * s['a'][1], dd[2] - h * s['a'][2])
                if abs(h - s['lo']) < K['SEAT'] and math.sqrt(dot(r, r)) > coil_r:
                    p['to'] = 'bottom'
                    break
    Y = s['a']
    Z = (-Y[2] * Y[0], -Y[2] * Y[1], 1.0 - Y[2] * Y[2])
    zl = math.sqrt(dot(Z, Z))
    Z = tuple(v / zl for v in Z)
    X = (Y[1] * Z[2] - Y[2] * Z[1], Y[2] * Z[0] - Y[0] * Z[2], Y[0] * Z[1] - Y[1] * Z[0])
    T = tuple(s['c'][k] + s['a'][k] * top_h for k in range(3))
    B = tuple(s['c'][k] + s['a'][k] * bottom_h for k in range(3))
    St = tuple(s['c'][k] + s['a'][k] * s['hi'] for k in range(3))
    return dict(group=group, seed=s, spring=spring, T=T, B=B, St=St, X=X, Y=Y, Z=Z,
                length=(s['hi'] - s['lo']) if spring is not None else 0.0)


def pivot_of(swinging, side=1.0):
    xs = [p[0] * side for piece in swinging for p in piece['pts']]
    inboard, outboard = min(xs), max(xs)
    edge = inboard + (outboard - inboard) * 0.1
    near = [p for piece in swinging for p in piece['pts'] if p[0] * side <= edge]
    pivot = (inboard * side, sum(p[1] for p in near) / len(near), sum(p[2] for p in near) / len(near))
    far = [p for piece in swinging for p in piece['pts'] if p[0] * side >= outboard - 0.02]
    reach = math.hypot(outboard - inboard, far[-1][1] - pivot[1])
    return pivot, reach


# ------------------------------------------------------------------------------------------------
# The script, against a stand-in for CSP

STANDIN = '''
SIGN = %(sign)d
local vecmeta = {}
vecmeta.__sub = function(a, b) return setmetatable({ x = a.x - b.x, y = a.y - b.y, z = a.z - b.z }, vecmeta) end
vec3 = function(x, y, z) return setmetatable({ x = x, y = y, z = z }, vecmeta) end
vec4 = function(x, y, z, w) return { x = x, y = y, z = z, w = w } end
mat4x4 = function(r1, r2, r3, r4) return { row1 = r1, row2 = r2, row3 = r3, row4 = r4 } end

NODES = {}
local function newnode(name, rows)
  local n = { name = name, m = rows }
  local raw = {}
  setmetatable(raw, { __index = function(_, k) return n.m[k] end })
  raw.set = function(self, value)
    n.m = { row1 = value.row1, row2 = value.row2, row3 = value.row3, row4 = value.row4 }
  end
  n.getTransformationRaw = function(self) return raw end
  n.setRotation = function(self, axis, angle)
    -- Rodrigues, rows are the images of the basis - SIGN picks which way "positive" turns
    local a = angle * SIGN
    local c, s = math.cos(a), math.sin(a)
    local ax, ay, az = axis.x, axis.y, axis.z
    local function rot(x, y, z)
      local d = ax * x + ay * y + az * z
      local cx, cy, cz = ay * z - az * y, az * x - ax * z, ax * y - ay * x
      return vec4(x * c + cx * s + ax * d * (1 - c), y * c + cy * s + ay * d * (1 - c),
                  z * c + cz * s + az * d * (1 - c), 0)
    end
    n.m = { row1 = rot(1, 0, 0), row2 = rot(0, 1, 0), row3 = rot(0, 0, 1), row4 = n.m.row4 }
  end
  NODES[name] = n
  return n
end
function makenode(name, x, y, z, p)
  newnode(name, { row1 = vec4(x[1], x[2], x[3], 0), row2 = vec4(y[1], y[2], y[3], 0),
                  row3 = vec4(z[1], z[2], z[3], 0), row4 = vec4(p[1], p[2], p[3], 1) })
end
ac = { findNodes = function(name)
  local n = NODES[name]
  if n == nil then return {} end
  return setmetatable({ n }, { __index = function(t, k)
    return function(self, ...) return n[k](n, ...) end end })
end }
wheelY = 0.0
ac.getCar = function(i)
  return { position = vec3(0, 0, 0), up = vec3(0, 1, 0),
           wheels = { [0] = { position = vec3(0.7, wheelY, 1.2) } } }
end
script = {}
'''


def main():
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    K, body = constants()
    print('the thresholds, read out of SplitCoilover: %s' % ', '.join('%s %g' % kv for kv in sorted(K.items())))
    check(len(K) == 11, 'all eleven are there, so this mirror is using the C++ numbers')

    print()
    print('the rule, on the installed corners')

    worked = None
    for name in CANDIDATES:
        path = os.path.join(CARS, name, 'model.kn5')
        if not os.path.exists(path):
            continue
        found, hub = read_corner(path)
        if not found or hub is None:
            continue
        pieces = []
        for mesh, mat, pts, idx in found:
            for p in pieces_of(mesh, mat, pts, idx):
                if max(math.dist(v, hub) for v in p['pts']) <= 0.6:
                    pieces.append(describe(p))
        got = split_coilover(pieces, K)
        if got is None:
            print('     %-44s no coilover' % name[:44])
            continue
        span = math.dist(got['T'], got['B'])
        kinds = {}
        for p in got['group']:
            kinds.setdefault(p['to'], []).append(p['mat'].replace('_Morphable', '').replace('MI_', ''))
        print('     %-44s %s, %.3f m mount to eye; top: %s | bottom: %s | spring: %s'
              % (name[:44], 'spring' if got['spring'] else 'damper tube only', span,
                 ', '.join(sorted(set(kinds.get('top', [])))) or '-',
                 ', '.join(sorted(set(kinds.get('bottom', [])))) or '-',
                 ', '.join(kinds.get('spring', [])) or '-'))
        check(0.15 < span < 0.6 and got['T'][1] > got['B'][1],
              '  a plausible coilover: its top above its eye, and a length a car could have')
        #The pivot and the reach are measured from the assembly's inboard tenth and its outboard
        #edge. Whatever is taken must hold neither, or the arm would be measured off the coilover.
        xs = [v[0] for p in pieces for v in p['pts']]
        inboard, outboard = min(xs), max(xs)
        band = inboard + (outboard - inboard) * 0.1
        held = [v for p in got['group'] for v in p['pts'] if v[0] <= band or v[0] >= outboard - 0.02]
        check(not held, "  and it holds neither the arm's inboard mounts nor its outboard edge (%d vertices there)"
              % len(held))
        if got['spring'] is not None:
            #THE SEAT. Whatever the spring's bottom end sits on must ride with the bottom half, or
            #the spring lifts off it as it shortens - which is what an off-axis bracket caused on
            #the LXS before parts had to be centred on the axis. A seat is a part that, at the
            #spring's bottom end, reaches out past the coil's mean radius; the damper body inside
            #the spring does not.
            sp = got['spring']
            coil_r = (sp['rmin'] + sp['rmax']) / 2.0
            seat_h = sp['lo']
            seats = []
            for q in got['group']:
                if q is sp:
                    continue
                for v in q['pts']:
                    dd = sub(v, sp['c'])
                    h = dot(dd, sp['a'])
                    r = (dd[0] - h * sp['a'][0], dd[1] - h * sp['a'][1], dd[2] - h * sp['a'][2])
                    if abs(h - seat_h) < 0.012 and math.sqrt(dot(r, r)) > coil_r:
                        seats.append(q)
                        break
            check(seats and all(q['to'] == 'bottom' for q in seats),
                  '  the spring sits on %s, and it rides with the bottom half'
                  % (', '.join(sorted(set(q['mat'].replace('_Morphable', '') for q in seats))) or 'nothing found'))
            print('       the spring it found is %s, %.0f mm long, covering %.0f degrees a slice'
                  % (got['spring']['mat'], got['length'] * 1000, got['spring']['cover']))
        if name == 'Djadania Bweb 1000r Racebweb II':
            worked = (pieces, got)

    if worked is None:
        print('  (the 1000R is not installed unsplit, so the script cannot be driven on real geometry)')
        print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
        return 1 if bad else 0

    print()
    print('the writer and the script agree with it')

    writer = io.open(WRITER, encoding='utf-8-sig').read()
    manager = io.open(MANAGER, encoding='utf-8-sig').read()
    check('+ (model.coilSpring[c].empty() ? 0 : 1);' in writer and '+ suspArmNodes,' in writer,
          'BODY counts the coilover nodes - a miscount walks the reader off the end of the file')
    check('WriteTurningDummy(out, coilNames[k][c]' in writer
          and 'RebaseIntoFrame(piece, at[k], model.coilX[c], model.coilY[c], model.coilZ[c]);' in writer,
          'each set is written under its own node, baked into that node\'s frame')
    check('SplitCoilover(c, swings, pivot);' in manager
          and manager.index('SplitCoilover(c, swings, pivot);') < manager.index('//REBASED INTO THE NODE, so the node'),
          'the coilover comes out while the parts are still in the body\'s space')
    check('if part.coil ~= nil then PlaceCoil(part.node, part.coil) end' in manager,
          'and the script places it after the arm has turned, every frame')

    print()
    print('the 1000R\'s front left, driven - every vertex followed')

    try:
        import lupa
    except ImportError:
        print('  (lupa is not installed, so the script could not be run)')
        print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
        return 1 if bad else 0

    from test_suspension import script_text

    pieces, got = worked
    group_ids = set(id(p) for p in got['group'])
    swinging = [p for p in pieces if id(p) not in group_ids]
    pivot, reach = pivot_of(swinging + got['group'])
    T, B, St, X, Y, Z = got['T'], got['B'], got['St'], got['X'], got['Y'], got['Z']
    drop = dot(sub(T, St), Y)
    rest = math.dist(T, B)
    row = ("  { 'SUSPARM_LF', 0, %.4f, 1.0, coil = { top = 'COILTOP_LF', bottom = 'COILBOT_LF', "
           "spring = 'SPRING_LF',\n      t = { %.5f, %.5f, %.5f }, b = { %.5f, %.5f, %.5f }, "
           "z = { %.5f, %.5f, %.5f },\n      drop = %.5f, length = %.5f, rest = %.5f } },\n"
           % (reach, T[0], T[1], T[2], B[0] - pivot[0], B[1] - pivot[1], B[2] - pivot[2],
              Z[0], Z[1], Z[2], drop, got['length'], rest))
    script = script_text(manager, row)

    at = {'top': T, 'bottom': B, 'spring': St}
    local = {}
    for p in got['group']:
        o = at[p['to']]
        local.setdefault(p['to'], []).extend(
            (dot(sub(v, o), X), dot(sub(v, o), Y), dot(sub(v, o), Z)) for v in p['pts'])
    original = {k: [] for k in at}
    for p in got['group']:
        original[p['to']].extend(p['pts'])

    def placed(g, name):
        m = g.NODES[name].m
        r = [(m.row1.x, m.row1.y, m.row1.z), (m.row2.x, m.row2.y, m.row2.z),
             (m.row3.x, m.row3.y, m.row3.z), (m.row4.x, m.row4.y, m.row4.z)]
        return r

    def apply(rows, v):
        return tuple(v[0] * rows[0][k] + v[1] * rows[1][k] + v[2] * rows[2][k] + rows[3][k] for k in range(3))

    names = {'top': 'COILTOP_LF', 'bottom': 'COILBOT_LF', 'spring': 'SPRING_LF'}

    for sign in (1, -1):
        rt = lupa.LuaRuntime(unpack_returned_tuples=True)
        rt.execute(STANDIN % dict(sign=sign))
        g = rt.globals()
        tab = lambda v: rt.table(*v)
        g.makenode('SUSPARM_LF', tab((1, 0, 0)), tab((0, 1, 0)), tab((0, 0, 1)), tab(pivot))
        for k in names:
            if k in local:
                g.makenode(names[k], tab(X), tab(Y), tab(Z), tab(at[k]))
        rt.execute(script)

        def drive(y):
            g.wheelY = y
            g.script.update(0.016)

        print('     CSP turning nodes the %s way round' % ('one' if sign == 1 else 'other'))

        drive(0.5)
        worst = 0.0
        for k in local:
            rows = placed(g, names[k])
            for lv, ov in zip(local[k], original[k]):
                worst = max(worst, math.dist(apply(rows, lv), ov))
        check(worst < 5e-5, '  at rest every coilover vertex is exactly where the model put it (%.4f mm)' % (worst * 1000))

        spring_top = max(local.get('spring', [(0, 0, 0)]), key=lambda v: v[1])
        spring_bottom = min(local.get('spring', [(0, 0, 0)]), key=lambda v: v[1])
        rest_seat = None

        for travel in (0.03, 0.06, -0.04):
            drive(0.5 + travel)
            arm = placed(g, 'SUSPARM_LF')
            eye = apply(arm, sub(B, pivot))            # where the ARM carries the eye
            bot = placed(g, 'COILBOT_LF')
            top = placed(g, 'COILTOP_LF') if 'top' in local else None
            glued = math.dist(bot[3], eye)
            moved = eye[1] - B[1]
            line = '  wheel %+.0f mm: the eye rises %+.1f mm with the arm and stays on it (%.4f mm)' % (
                travel * 1000, moved * 1000, glued * 1000)
            #Positions are carried to 10 microns in the script, so that is the precision here
            ok = glued < 5e-5
            if sign == 1:
                #the convention test_suspension checks the arm by: the outboard edge rises
                ok = ok and 0.2 < moved / travel < 1.0
            if top is not None:
                ok = ok and math.dist(top[3], T) < 5e-5
                aim = sub(T, eye)
                al = math.sqrt(dot(aim, aim))
                ok = ok and abs(dot(top[1], aim) / al - 1.0) < 1e-4 and abs(dot(bot[1], aim) / al - 1.0) < 1e-4
            for rows in (bot, top):
                if rows is None:
                    continue
                for i in range(3):
                    for j in range(3):
                        want = 1.0 if i == j else 0.0
                        ok = ok and abs(dot(rows[i], rows[j]) - want) < 1e-4
            if 'spring' in local:
                sp = placed(g, 'SPRING_LF')
                top_end = apply(sp, spring_top)
                bottom_end = apply(sp, spring_bottom)
                seat = math.dist(bottom_end, bot[3])  # spring's bottom against the eye
                if rest_seat is None:
                    rest_seat = math.dist(apply([X, Y, Z, St], spring_bottom), B)
                length_now = spring_top[1] * math.sqrt(dot(sp[1], sp[1])) - spring_bottom[1] * math.sqrt(dot(sp[1], sp[1]))
                ok = ok and math.dist(top_end, apply([X, Y, Z, St], spring_top)) < 5e-5 and abs(seat - rest_seat) < 5e-4
                line += ';' + chr(10) + '            spring %.0f -> %.0f mm, still seated (%.2f mm)' % (
                    got['length'] * 1000, length_now * 1000, abs(seat - rest_seat) * 1000)
            check(ok, line)

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
