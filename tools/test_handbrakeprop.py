"""Check a `parkingbrake` marker reaches a node, and that something turns it.

    python test_handbrakeprop.py

WHY. BeamNG reads `parkingbrake` off a `~prop:` marker and moves the part with the lever. The
bus this was written for carries six of them - its three pairs of doors - and the exporter knew
nothing about the function, so all six markers did nothing at all.

AC has no channel for it either: `extra_animations.ini` spins a part at a fixed rate and
`analog_instruments.ini` turns one from rpm, speed, fuel, water, oil or boost. So the part gets a
node of its own, as a spinner does, and `extension/handbrake.lua` turns that node from
`car.handbrake` - the field the parking-brake warning lamp already reads.

THREE HALVES HAVE TO AGREE, which is what this holds together: the script claims slot names, the
writer's table defines them, and the generated Lua names the nodes. Any two of them drifting apart
gives a part that is lifted out of the body and then never moved - a silent failure, since the car
still loads and the door simply sits there.
"""
import io
import os
import re

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources', 'acExporter.lua')
WRITER = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Kn5Writer.cpp')
WRITER_H = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Kn5Writer.h')
MANAGER = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'ExportManager.cpp')

#: The bus's own six markers, verbatim from its description - three pairs of doors, each pair
#: opening opposite ways.
BUS = '''
~prop:8,parkingbrake,0,-90,0,0,0,0.2,0,1,0,1~
~prop:9,parkingbrake,0,90,0,0,0,0.2,0,1,0,1~
~prop:13,parkingbrake,0,-90,0,0,0,0.2,0,1,0,1~
~prop:14,parkingbrake,0,90,0,0,0,0.2,0,1,0,1~
~prop:15,parkingbrake,0,-90,0,0,0,0.2,0,1,0,1~
~prop:16,parkingbrake,0,90,0,0,0,0.2,0,1,0,1~
'''

STUB = '''
function MakeCar(description)
    local cc = { CarInfo = { TrimInfo = { Description = description, Fixtures = {} } } }

    --Enough fixtures for the markers above to resolve against, each a table whose fields 2, 3
    --and 4 are its position - the shape PropFixturePivot reads.
    for i = 1, 40 do
        cc.CarInfo.TrimInfo.Fixtures[i] = { "INTERIOR", i * 10.0, 100.0, 50.0, 0, 0, 0 }
    end

    return cc
end
'''


def cpp_slots():
    """The node names the writer has slots for, read out of its own table."""
    source = io.open(WRITER, encoding='utf-8-sig').read()
    table = re.search(r'PropSlots\[AuExpKn5::PropSlotCount\]\s*=\s*\{(.*?)\n\};', source, re.S)
    if table is None:
        raise SystemExit('FAIL: the slot table is not in Kn5Writer.cpp any more')
    return re.findall(r'\{\s*"(\w+)",\s*"(\w+)"\s*\}', table.group(1))


def main():
    fails = 0

    def check(ok, text):
        nonlocal fails
        fails += not ok
        print('  %-4s %s' % ('ok' if ok else 'FAIL', text))

    slots = cpp_slots()
    brake_slots = [s for s in slots if s[0].startswith('PROP_PBRAKE')]

    print('the writer')
    declared = re.search(r'PropSlotCount = (\d+);',
                         io.open(WRITER_H, encoding='utf-8-sig').read())
    check(declared is not None and int(declared.group(1)) == len(slots),
          'PropSlotCount says %s and the table holds %d - a mismatch would write past the end'
          % (declared.group(1) if declared else '?', len(slots)))
    check(len(brake_slots) >= 6,
          '%d parking-brake slots, and a bus needs six' % len(brake_slots))

    #: ---- the script, run for real
    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    rt.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    rt.execute(io.open(LUA, encoding='utf-8').read())
    rt.execute(STUB)

    markers = rt.globals().PropMarkers(rt.globals().MakeCar(BUS))
    found = [markers[i] for i in range(1, len(markers) + 1)]

    print('\nthe bus\'s six markers, through the exporter\'s own reader')
    check(len(found) == 6, 'all six are read (%d)' % len(found))
    check(all(m.name == 'parkingbrake' for m in found),
          'each one is a parkingbrake')

    objects = [m.object for m in found]
    check(all(o is not None for o in objects),
          'each one claimed a node: %s' % ', '.join(str(o) for o in objects))
    check(len(set(objects)) == len(objects),
          'and no two claimed the same one, which is what put two spinners on one node before')

    names = set(name for _, name in brake_slots)
    check(all(o in names for o in objects),
          'every name claimed is one the writer has a slot for')

    slot_keys = set(key for key, _ in brake_slots)
    check(all(('PROP_' + m.slot) in slot_keys for m in found),
          'and every channel key matches too - the DLL reads PROP_<slot>_TURN by that name')

    #: THE ONE THAT WOULD HAVE CAUGHT THE ORIGINAL BUG: a swing must NOT be sent, or the writer
    #: produces a .ksanim for a part that a script is already turning.
    source = io.open(LUA, encoding='utf-8').read()
    check('PROP_%s_TURN' in source, 'the turn travels on its own key')
    turn_block = re.search(r'if PROP_HANDBRAKE\[marker\.name\] ~= nil then(.*?)end', source, re.S)
    check(turn_block is not None and 'SWING' not in turn_block.group(1),
          'and not as a swing, which is what makes the writer produce an animation file')

    #: ---- the generated Lua
    print('\nthe script the DLL writes')
    manager = io.open(MANAGER, encoding='utf-8-sig').read()
    body = re.search(r'void AuExpManager::WriteHandbrakeParts\(\)(.*?)\n\}\n', manager, re.S)

    if body is None:
        print('  FAIL: WriteHandbrakeParts is not in ExportManager.cpp')
        return 1

    #: REBUILT THE WAY THE EXPORTER BUILDS IT. Only the literals between `std::string lua =`
    #: and the WriteExportFile call are script - the filename beside them and the Format
    #: template above are not - and `lua += parts` in the middle is where the table's rows go,
    #: so one row is put there to stand for a car with one part.
    text = body.group(1)
    text = text[text.index('std::string lua ='):text.index('WriteExportFile')]
    head, tail = text.split('lua += parts;')

    def literals(chunk):
        pieces = re.findall(r'"((?:[^"\\]|\\.)*)"', chunk)
        joined = ''.join(pieces)
        return joined.replace('\\r\\n', '\n').replace('\\"', '"').replace("\\'", "'")

    script = literals(head) + "  { 'PBRAKE', -90.0, 0.2, 0.0, 0.0 },\n" + literals(tail)

    check('car.handbrake' in script, 'it reads car.handbrake, the lever itself')
    check('setOrientation' in script,
          'and sets an orientation rather than rotating - a relative turn would accumulate')
    check('ac.findNodes' in script, 'looking the nodes up by name')

    #: IT HAS TO BE LUA. A generated script that does not parse is a silent failure: CSP drops
    #: it and the car still loads.
    sandbox = lupa.LuaRuntime(unpack_returned_tuples=True)
    sandbox.execute('''
        ac = { findNodes = function() return {
                 getLook = function() return nil end,
                 getUp = function() return nil end,
                 getPosition = function() return { x = 0, y = 0, z = 0 } end } end }
        vec3 = function(x, y, z) return { x = x, y = y, z = z } end
        script = {}
        car = nil
    ''')

    try:
        sandbox.execute(script)
        check(True, 'and it compiles and runs as Lua')
    except Exception as problem:
        check(False, 'it does not compile: %s' % str(problem)[:120])

    check(sandbox.globals().script.update is not None,
          'leaving script.update behind, which is what CSP calls')

    #: A DOOR TAKES TIME. The lever is a button, so it goes 0 to 1 between two frames and the
    #: part jumped open with it - reported as doors that moved suddenly rather than swinging.
    check('TRAVEL_SECONDS' in script and 'dt / TRAVEL_SECONDS' in script,
          'the position travels at a fixed rate rather than following the lever instantly')
    check('math.min(pulled' in script and 'math.max(pulled' in script,
          'and stops when it gets there, in both directions')

    #: A LEVER'S TIME, not a door's. 1.5 s was reported as far too slow for a handbrake.
    travel = re.search(r'local TRAVEL_SECONDS = ([\d.]+)', script)
    check(travel is not None and float(travel.group(1)) <= 0.35,
          'the whole sweep takes %s s, which is a lever being pulled' % travel.group(1))

    #: THE LEAF TURNS ABOUT A POINT HALF ITS WIDTH INSIDE THE CAR. Shown against BeamNG
    #: 2026-10-22: the bus's leaves end square to the body, each at the edge of its own frame,
    #: running from the skin inward. Turning about their own middle and sliding the marker's 0.2 m
    #: left every leaf 0.23 m short of its frame, half outside the bus.
    check('setPosition' in script and 'part.offset.x - back.x' in script,
          'the node is moved by its offset less the turned offset - a turn about the offset point')
    check('local back = turned(part.offset, part.look, part.turn * at)' in script,
          'and the offset turns with the part at every step, so the whole sweep is one clean turn')

    #: THE PAIR, DRIVEN OPEN. The front doorway of the installed bus, as the model has it: both
    #: leaves on the car's right at x -1.25, 0.90 m wide, middles at z 4.98 and 4.14, axis straight
    #: up, the front leaf turning +90 and the rear -90 (the way the user confirmed is right). The
    #: exporter writes each one's turning point half a leaf INSIDE the car: +0.45 in x.
    pair = lupa.LuaRuntime(unpack_returned_tuples=True)
    pair.execute(r"""
        vec3 = function(x, y, z) return { x = x, y = y, z = z } end
        placed, turnedTo = {}, {}
        local function node(name, z)
          return { name = name,
            getLook = function(self) return vec3(0, 1, 0) end,
            getUp = function(self) return vec3(1, 0, 0) end,
            getPosition = function(self) return vec3(-1.25, 0.89, z) end,
            setOrientation = function(self, look, up) turnedTo[name] = up end,
            setPosition = function(self, p) placed[name] = p end }
        end
        local homes = { FRONT = 4.98, REAR = 4.14 }
        ac = { findNodes = function(name)
          local n = node(name, homes[name])
          return setmetatable({ n }, { __index = function(t, k)
            return function(self, ...) return n[k](n, ...) end end })
        end }
        script = {}
        car = { handbrake = 1 }
    """)
    pair_script = (literals(head)
                   + "  { 'FRONT', 90.0, 0.45, 0.0, 0.0 },\n"
                   + "  { 'REAR', -90.0, 0.45, 0.0, 0.0 },\n"
                   + literals(tail))

    def leaf_ends(g, name, home_z):
        """Where the leaf's two vertical edges are: its node's place, and its own across
        direction (along the bus at rest) turned the way the node was turned. The node's up
        starts along +X, so the turn the script applied is read off the up it set."""
        p = g.placed[name]
        up = g.turnedTo[name]
        # the turn about +Y that took (1,0,0) to `up` takes (0,0,1) to (up.z ... ) - rotate the
        # across direction by the same angle
        import math
        ang = math.atan2(-up['z'], up['x'])
        ax, az = math.sin(ang), math.cos(ang)
        return [(p['x'] + s * 0.45 * ax, p['z'] + s * 0.45 * az) for s in (-1, 1)]

    try:
        pair.execute(pair_script)
        g = pair.globals()
        worst_out = 0.0
        for _ in range(40):
            g.script.update(0.02)
            for name, hz in (('FRONT', 4.98), ('REAR', 4.14)):
                if name in g.placed:
                    for x, _z in leaf_ends(g, name, hz):
                        worst_out = max(worst_out, -1.25 - x)
        front = leaf_ends(g, 'FRONT', 4.98)
        rear = leaf_ends(g, 'REAR', 4.14)
        fz = [z for _x, z in front]
        rz = [z for _x, z in rear]
        fx = sorted(x for x, _z in front)
        rx = sorted(x for x, _z in rear)
        print('     fully open: the front leaf stands at z %.3f..%.3f, x %.2f..%.2f; the rear at z '
              '%.3f..%.3f, x %.2f..%.2f' % (min(fz), max(fz), fx[0], fx[1], min(rz), max(rz), rx[0], rx[1]))
        check(abs(min(fz) - 5.43) < 0.01 and abs(max(fz) - 5.43) < 0.01
              and abs(min(rz) - 3.69) < 0.01 and abs(max(rz) - 3.69) < 0.01,
              'each leaf ends square to the bus at the edge of its OWN frame - the pair apart')
        check(abs(fx[0] + 1.25) < 0.01 and abs(fx[1] + 0.35) < 0.01
              and abs(rx[0] + 1.25) < 0.01 and abs(rx[1] + 0.35) < 0.01,
              'running from the skin inward, as BeamNG shows them')
        print('     on the way, a free edge swings out past the skin by at most %.2f m' % worst_out)
        check(worst_out < 0.2,
              'and mid-swing it pokes out no further than the geometry says it must (under 0.2 m)')
    except Exception as problem:                                  # noqa: BLE001
        check(False, 'the pair could not be driven: %s' % str(problem)[:160])
    check('offsets = PARTS[i][3] ~= 0' in script,
          'and a part whose panel could not be measured turns about its own origin, as before')

    #: the offset is MEASURED: half the panel's width, along its normal turned into the car
    manager = io.open(MANAGER, encoding='utf-8-sig').read()
    check('const float half = m_Geometry.propPanel[p][1] * 0.5f;' in manager
          and '-half * out[0], -half * out[1], -half * out[2]' in manager,
          "half the panel's measured width, along its normal pointed INTO the car")

    #: AND THE MARKER'S SIGN IS KEPT. It was thrown away, so every slide went the same way
    #: whatever the marker asked for; positive is outward along the face before the turn, and a
    #: negative marker slides the other way.
    lua = io.open(LUA, encoding='utf-8').read()
    check('slide = value' in lua and 'slideSize = size' in lua,
          "the slide keeps the marker's own sign rather than only its size")

    #: A DOOR IS FLAT AND MUST NOT TURN ABOUT ITS FACE. The writer measures a flat part and
    #: spins it about its own normal, which is right for a needle and a fan blade and exactly
    #: wrong for a hinged panel - the bus's doors came out opening sideways.
    writer = io.open(WRITER, encoding='utf-8-sig').read()
    flat = re.search(r'const bool flatTurnsAboutNormal\s*=(.*?);', writer, re.S)
    check(flat is not None and 'PROP_PBRAKE' in flat.group(1),
          'a parking-brake part is excluded from turning about its own face')
    check(flat is not None and 'ACTIVE_WING' in flat.group(1),
          'and the wing still is too, which is what that rule was written for')

    #: THE AXIS IS MEASURED FROM THE PANEL, and ONLY for these parts. A marker names its axis by
    #: the coloured arrow in Automation's fixture editor, which is the FIXTURE's own frame; this
    #: exporter maps that letter onto the CAR's axes, and the two agree only while a fixture is
    #: square to the car. A door on the side of a bus is not, so neither letter named its hinge.
    #: See test_hingeaxis.py for the rule that replaced it.
    panel = re.search(r'const bool hingedPanel\s*=(.*?);', writer, re.S)
    check(panel is not None and 'PROP_PBRAKE' in panel.group(1),
          "a parking-brake part's axis comes off its own geometry")
    check(panel is not None and 'ACTIVE_WING' not in panel.group(1),
          'and nothing else does - the wing is not caught by it')
    check('HingeAxisOfPanel(panel, hinge, extents, facing)' in writer,
          "measured as the panel's long edge, which is where a hinge is")

    guard = re.search(r'if \(!propParts\[p\]\.empty\(\) && !hingedPanel\)', writer)
    check(guard is not None,
          'the tilt and the snap still run for every other kind of prop')

    check('MarkerAxisToCar(pick, axisVec);' in writer,
          "with the marker's own axis left as the fallback for anything that is not a panel")

    #: and the one the needles proved: the mapping itself is untouched.
    mapping = re.search(r'static const float kMap\[3\]\[3\](.*?)\};', writer, re.S)
    check(mapping is not None and '0.0f, 0.0f, -1.0f' in mapping.group(1)
          and '0.0f, 1.0f,  0.0f' in mapping.group(1),
          "and marker Y is still the car's fore-aft axis, Z still up - what the speedo settled")

    print('\n%s' % ('all checks passed' if fails == 0 else 'FAILED %d check(s)' % fails))
    return 1 if fails else 0


if __name__ == '__main__':
    raise SystemExit(main())
