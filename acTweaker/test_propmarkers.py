"""Check the prop marker generator against markers already known to work, and against the exporter.

    python test_propmarkers.py

THREE THINGS, each a different way to be wrong:

1. KNOWN-GOOD MARKERS. Every car exported so far carries markers typed by hand or by BeamNG's
   community tool, and these ones are confirmed moving correctly in game. Built here from the
   part as AutoBeam asks for it - gizmo arrow colour, direction, sweep, printed scale - each must
   come out matching the real marker field for field. That pins the axis mapping, the sign
   convention and the unit conversions to evidence rather than to reasoning.

2. THE AC EXPORTER'S OWN PARSER. The generated text is run through `PropMarkers` from
   acExporter.lua, the function the export actually uses, and what it reads back - swing, sense,
   axis, range, fixture - must be what was asked for. A marker that reads right to a person and
   wrong to the exporter is the failure this tool exists to prevent.

3. ROUND TRIP. Anything written can be read back into the same marker, so pasting a car's
   description into the tool shows what is really there.

`lupa` is needed for part 2 and it is skipped, loudly, without it.
"""
import io
import os
import sys

import propmarkers as pm

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources', 'acExporter.lua')

#: (what the part is, how it was built here, the real marker off an exported car's description)
#:
#: THE DIRECTIONS ARE THE ONES A PERSON PICKS. These were once listed as counter-clockwise for every
#: gauge, spinner and wing - fitted to make the markers match - and the tool then built every one of
#: those parts backwards for the user in game while the steering wheel was right.
KNOWN = [
    ('Yugi Oh Gauge Test speedometer, green clockwise, 270 deg, 0-270 km/h',
     dict(preset_key='speed', fixture=60, sweep=270, clockwise=True, axis='green',
          start=0, end=270, unit='km/h'),
     '~prop:60,wheelspeed,0,-3.60,0,0,0,0,0,75.0,0,1~'),
    ('Yugi Oh Gauge Test boost gauge, green clockwise, 180 deg, -10 to 30 psi',
     dict(preset_key='boost', fixture=58, sweep=180, clockwise=True, axis='green',
          start=-10, end=30, unit='psi'),
     '~prop:58,turboBoost,0,-4.50,0,0,0,0,-10.0,30.0,10.0,1~'),
    ('Yugi Oh Gauge Test steering wheel, green clockwise, 900 lock',
     dict(preset_key='steering', fixture=56, sweep=900, clockwise=True, axis='green'),
     '~prop:56,steering,0,1.00,0,0,0,0,-900,900,0,1~'),
    ('Rolypoly steering wheel lying flat, blue counter-clockwise',
     dict(preset_key='steering', fixture=282, sweep=900, clockwise=False, axis='blue'),
     '~prop:282,steering,-0.0,0.0,-1.0,0,0,0,-900.0,900.0,0.0,1~'),
    ('Rolypoly pulley, red clockwise (red is flipped)',
     dict(preset_key='rpmspin', fixture=0, clockwise=True, axis='red'),
     '~prop:0,rpmspin,1.0,0.0,0.0,0,0,0,-360.0,360.0,0.0,1~'),
    ('GR3 GT3 EV active wing, red clockwise, 20 degrees',
     dict(preset_key='wing', fixture=79, sweep=20, clockwise=True, axis='red'),
     '~prop:79,WING,20.0,0,0,0,0,0,0,1.00,0,1~'),
]


def check_known():
    bad = 0
    print('1. known-good markers, rebuilt from the part description')
    for label, args, real in KNOWN:
        built = pm.build(**args)
        want = pm.parse(real)[0]
        ok = built == want
        bad += not ok
        print('   %-4s %s' % ('ok' if ok else 'FAIL', label))
        if not ok:
            print('        built %s' % built.text())
            print('        real  %s' % real)
    return bad


def check_units():
    bad = 0
    print('\n   unit conversions agree with each other')
    cases = [
        (('speed', 1, 270, True, 'green', 0, 270, 'km/h'),
         ('speed', 1, 270, True, 'green', 0, 167.77022, 'mph')),
        (('boost', 1, 180, True, 'green', -1, 2, 'bar'),
         ('boost', 1, 180, True, 'green', -14.5038, 29.0076, 'psi')),
        (('water', 1, 90, True, 'green', 140, 248, '°F'),
         ('water', 1, 90, True, 'green', 60, 120, '°C')),
    ]
    for a, b in cases:
        ok = pm.build(*a) == pm.build(*b)
        bad += not ok
        print('   %-4s %s %s = %s %s' % ('ok' if ok else 'FAIL', a[0], a[7], b[0], b[7]))
    return bad


def check_arrow_rule():
    """AutoBeam's rule of thumb, as a tick box: arrow toward you means the other direction."""
    bad = 0
    print('\n   the arrow-toward-me box is exactly the other direction, on every axis and kind')
    for key in ('speed', 'steering', 'rpmspin', 'wing'):
        for axis in ('red', 'green', 'blue'):
            a = pm.build(key, 7, clockwise=True, axis=axis, toward=True)
            b = pm.build(key, 7, clockwise=False, axis=axis, toward=False)
            ok = a == b and a != pm.build(key, 7, clockwise=True, axis=axis)
            bad += not ok
            if not ok:
                print('   FAIL %s %s: %s vs %s' % (key, axis, a.text(), b.text()))
    print('   %-4s 12 combinations' % ('ok' if bad == 0 else 'FAIL'))
    return bad


def check_preview():
    """The preview turns each part the way it was described, from the marker alone."""
    bad = 0
    print('\n   the preview turns every part the way it was built to, seen from the chosen side')
    for key in ('speed', 'boost', 'steering', 'rpmspin', 'wing'):
        preset = pm.PRESET_BY_KEY[key]
        for axis in ('red', 'green', 'blue'):
            for clockwise in (True, False):
                for toward in (True, False):
                    m = pm.build(key, 7, clockwise=clockwise, axis=axis, toward=toward)
                    #: a steering wheel's direction is for steering RIGHT, a falling value
                    a, b = ((preset['end'], preset['start']) if key == 'steering'
                            else (preset['start'], preset['end']))
                    turn = pm.seen_angle(m, b, toward) - pm.seen_angle(m, a, toward)
                    ok = (turn > 0) == clockwise
                    if preset['kind'] in ('gauge', 'wing'):
                        ok = ok and abs(pm.seen_angle(m, preset['start'], toward)) < 1e-6
                    bad += not ok
                    if not ok:
                        print('   FAIL %s %s cw=%s toward=%s: turned %.1f' % (
                            key, axis, clockwise, toward, turn))
    print('   %-4s 60 combinations, and every gauge and wing rests on its first mark'
          % ('ok' if bad == 0 else 'FAIL'))
    return bad


def check_errors():
    bad = 0
    print('\n   refuses inputs no marker can express')
    for args in (dict(preset_key='speed', fixture=1, start=100, end=100),
                 dict(preset_key='speed', fixture=1, sweep=0),
                 dict(preset_key='speed', fixture='twelve'),
                 dict(preset_key='speed', fixture=-3),
                 dict(preset_key='speed', fixture=1, unit='furlongs'),
                 dict(preset_key='steering', fixture=1, sweep=0)):
        try:
            pm.build(**args)
            print('   FAIL accepted %r' % args)
            bad += 1
        except pm.MarkerError:
            print('   ok   refused %r' % args)
    return bad


def check_exporter():
    print('\n2. read back by the AC exporter\'s own PropMarkers')
    try:
        import lupa
    except ImportError:
        print('   SKIPPED - lupa is not installed (pip install lupa)')
        return 0

    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    rt.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    rt.execute(io.open(LUA, encoding='utf-8').read())
    #: The mesh and pivot lookups need a whole car; the parse is what is under test.
    rt.execute('function PropMeshIndex(calc, position) return position end\n'
               'function PropFixturePivot(calc, position) return nil end')

    bad = 0
    for label, args, _real in KNOWN:
        marker = pm.build(**args)
        calc = rt.eval('function(text) return { CarInfo = { TrimInfo = { Description = text } } } end')(
            'Built by acTweaker. ' + marker.text() + ' end.')
        read = rt.globals().PropMarkers(calc)
        got = read[1]

        index = max(range(3), key=lambda i: abs(marker.rot[i]))
        ok = (got is not None
              and got.name == marker.function.lower()
              #: Automation's panel number labels the box BELOW it; the exporter adds one
              and got.position == marker.fixture + 1
              and abs(got.swing - abs(marker.rot[index])) < 1e-4
              and got.sign == (1 if marker.rot[index] > 0 else -1)
              and got.axis == index + 1
              and abs(got.low - marker.low) < 1e-4
              and abs(got.high - marker.high) < 1e-4)
        bad += not ok
        print('   %-4s %s' % ('ok' if ok else 'FAIL', marker.text()))
    return bad


def check_round_trip():
    print('\n3. round trip: written, then read back')
    bad = 0
    built = [pm.build(**args) for _l, args, _r in KNOWN]
    text = 'A car. ' + ' '.join(m.text() for m in built) + ' !ev! ~prop:bad~'
    back = pm.parse(text)
    ok = back == built
    bad += not ok
    print('   %-4s %d markers in a description with other text and a broken marker'
          % ('ok' if ok else 'FAIL', len(built)))
    for m in back:
        line = pm.describe(m)
        print('        %s' % line)
    return bad


def main():
    bad = (check_known() + check_units() + check_arrow_rule() + check_preview() + check_errors()
           + check_exporter() + check_round_trip())
    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8')
    raise SystemExit(main())
