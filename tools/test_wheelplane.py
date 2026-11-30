"""Check a measured wheel plane is believed when Automation's own figure agrees with it.

    python test_wheelplane.py

WHY. The exporter measures where a wheel sits off its tyre matrix, then checks that against
the brake hub before believing it. That check assumes the hub face sits just inboard of the
wheel - true across 22 axles of ordinary cars, and false on a bus, whose hub casting reads
0.424 while the wheel sits at 1.040. The measurement was rejected, the car fell back to its
reported track, and it went out with a 1.49 m rear track under a body 2.50 m wide: wheels
inside the arches, and unstable enough at speed to be reported as a wobble.

Automation states the same quantity in two fields that touch no mesh - the body's base track
and the axle's wheel offset - so their sum is a second witness. This file holds the two halves
together: the script's arithmetic for that sum (run through lupa), and the DLL's rule for when
it vouches for a measurement (mirrored from the C++, with the constants read out of it).

THE FLEET TABLE below is the evidence for the band, measured from the exported cars rather
than chosen: every axle's tyre matrix sits 3.6 to 11.5 cm OUTBOARD of Automation's figure.
"""
import io
import os
import re

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources', 'acExporter.lua')
CPP = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'ExportManager.cpp')

#: Every axle of every car exported so far that carries both fields (the three other
#: 2000R trims are the same body and repeat the Max Turbo's figures exactly), read out of its own
#: geometry_report.txt and automation_api_dump.txt: (car, axle, measured plane, base track cm,
#: wheel offset units). The residual is what the band is drawn around.
FLEET = [
    ('24HE Clone BetterDeals',    'front', 0.7376, 114.3485, 51.0),
    ('AVG 180STR',                'front', 0.7563, 130.0000, 33.0),
    ('AVG 180STR',                'rear',  0.7728, 130.0000, 60.0),
    ('BetterDeals IMSA Tijdbom',  'front', 0.8059, 114.3485, 141.0),
    ('Bweb 1000r Racebweb II',    'front', 0.6867, 127.0000, -9.0),
    ('Bweb 1000r Racebweb II',    'rear',  0.6651, 127.0000, -6.0),
    ('Bweb 2000R Max Turbo',      'front', 0.7007, 127.0000, 0.0),
    ('Bweb 2000R Max Turbo',      'rear',  0.7052, 127.0000, 0.0),
    ('Bweb Yugi Oh',              'rear',  0.6500, 113.0000, 36.0),
    ('CSR162 Mars Jemini LX',     'rear',  0.7686, 136.0000, 0.0),
    ('GRPC BetterDeals Aerocel',  'rear',  0.8529, 153.0000, 0.0),
    ('Maharashtra Grand Cruiser', 'front', 0.8644, 148.6180, 49.5),
    ('Maharashtra Grand Cruiser', 'rear',  1.0395, 148.6180, 235.5),
]

#: The bus's rear, the axle this was written for: what the hub said, and what Automation said.
BUS_REAR = dict(plane=1.03954, hub=0.42401, base=148.618, offset=235.5, reported=0.74309)

#: The hub rule, unchanged, for showing which axles it can and cannot settle.
HUB_LOW, HUB_HIGH = -0.12, 0.30

STUB = '''
function MakeCar(base, offset, side, missing)
    local cc = { CarInfo = { TrimInfo = { Body = {} } } }
    if not missing then
        cc.CarInfo.TrimInfo.Body["Base" .. side .. "TrackWidth"] = base
    end
    local settings = {}
    if not missing then
        settings[side .. "_Wheel_Offset"] = offset
    end
    return cc, settings
end
'''


def cpp_constant(name):
    """The band from the C++ itself, so this test cannot drift away from the shipped rule."""
    source = io.open(CPP, encoding='utf-8-sig').read()
    found = re.search(r'const float %s = (-?[\d.]+)f;' % name, source)
    if found is None:
        raise SystemExit('FAIL: %s is not in ExportManager.cpp any more' % name)
    return float(found.group(1))


def vouched(plane, expect, low, high):
    """The DLL's rule, mirrored: does Automation's own figure speak for this measurement?"""
    return expect > 0.1 and low <= plane - expect <= high


def main():
    low, high = cpp_constant('PLANE_EXPECT_LOW'), cpp_constant('PLANE_EXPECT_HIGH')
    fails = 0

    def check(ok, text):
        nonlocal fails
        fails += not ok
        print('  %-4s %s' % ('ok' if ok else 'FAIL', text))

    #: ---- the script's arithmetic, run for real
    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    rt.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    rt.execute(io.open(LUA, encoding='utf-8').read())
    rt.execute(STUB)

    expected_of = rt.globals().CACExporter.WheelPlaneExpected
    make = rt.globals().MakeCar

    print("Automation's own figure for the wheel plane, from the script")

    if expected_of is None:
        print('  FAIL: the exporter does not expose WheelPlaneExpected')
        return 1

    car, settings = make(BUS_REAR['base'], BUS_REAR['offset'], 'Rear', False)
    got = expected_of(car, settings, 'Rear')
    want = BUS_REAR['base'] * 0.005 + BUS_REAR['offset'] * 0.001
    check(abs(got - want) < 1e-6,
          'the bus rear: %.3f m base half-track + %.4f m offset = %.4f' % (
              BUS_REAR['base'] * 0.005, BUS_REAR['offset'] * 0.001, got))

    #: THE UNIT IS THE WHOLE POINT. A metre-scaled offset would put this axle 236 m out; a
    #: centimetre-scaled one 2.36 m. Only millimetres land anywhere near the measurement.
    check(abs(BUS_REAR['plane'] - got) < 0.12,
          'and it lands %.3f m from where the tyre matrix measured, so the unit is mm'
          % abs(BUS_REAR['plane'] - got))

    car, settings = make(0, 0, 'Front', True)
    check(expected_of(car, settings, 'Front') == 0,
          'a car missing either field gets 0, which means "ask the hub", as before')

    #: ---- the DLL's rule
    print('\nthe band, against every axle exported so far (C++ says %+.2f to %+.2f m)'
          % (low, high))
    residuals = []

    for name, axle, plane, base, offset in FLEET:
        expect = base * 0.005 + offset * 0.001
        residual = plane - expect
        residuals.append(residual)
        ok = vouched(plane, expect, low, high)
        fails += not ok
        print('  %-4s %-27s %-5s measured %.4f, Automation %.4f, %+.4f m out'
              % ('ok' if ok else 'FAIL', name, axle, plane, expect, residual))

    print('  residuals: %+.4f to %+.4f m, so the band has %.0f cm of margin below and %.0f above'
          % (min(residuals), max(residuals), (min(residuals) - low) * 100,
             (high - max(residuals)) * 100))

    #: ---- the case it was written for, and the cases it must still refuse
    print('\nthe bus rear, which the hub rejected')
    hub_gap = BUS_REAR['plane'] - BUS_REAR['hub']
    check(not (HUB_LOW <= hub_gap <= HUB_HIGH),
          'the hub is %.4f m inboard of the wheel, outside the hub rule - so it was rejected'
          % hub_gap)
    expect = BUS_REAR['base'] * 0.005 + BUS_REAR['offset'] * 0.001
    check(vouched(BUS_REAR['plane'], expect, low, high),
          'Automation vouches for it, so the measurement stands: rear track %.3f m, not %.3f'
          % (BUS_REAR['plane'] * 2, BUS_REAR['reported'] * 2))

    print('\nand what it must still refuse')
    check(not vouched(expect + high + 0.05, expect, low, high),
          'a plane 5 cm beyond the band')
    check(not vouched(expect + low - 0.05, expect, low, high),
          'a plane 5 cm inboard of the band')
    check(not vouched(1.106, 0.0, low, high),
          'a car with no figure at all - the hub still settles those')
    #: The lifted truck: its REPORTED track is the number that cannot be trusted, and this
    #: rule must not start trusting it. 0.805 reported against 1.106 measured is 0.30 m out.
    check(not vouched(1.106, 0.805 * 0.5, low, high),
          "the lifted truck's reported track, which is what this whole guard distrusts")

    print('\n%s' % ('all checks passed' if fails == 0 else 'FAILED %d check(s)' % fails))
    return 1 if fails else 0


if __name__ == '__main__':
    raise SystemExit(main())
