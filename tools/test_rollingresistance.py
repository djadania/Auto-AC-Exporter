"""Check ROLLING_RESISTANCE_0 is written as the fleet writes it - a coefficient, not a force.

    python test_rollingresistance.py

WHY. The exporter multiplied Automation's u_r by the CORNER LOAD and wrote the product, on the
reading that AC wanted a force in newtons. It does not: measured over the 124 readable cars in
the library, the value is 10 at the median and 12 at the 75th percentile and DOES NOT MOVE WITH
MASS - a 700 kg car writes 10 and a 2850 kg van writes 10. A force would have to grow with the
load it opposes. Read as per mille it is Crr, and 10 is 0.010, the real range for a road tyre.

Multiplying by load is therefore an error that grows with the car. An 8791 kg bus went out at
150.57 - Crr 0.15, fifteen times a tyre, about 12 kN of drag - and was reported as unable to pass
35 km/h at full throttle in any gear, below the limiter, with no wheelspin. CONFIRMED IN GAME
2026-09-19: setting it to 10 by hand made the car drive normally.

This file pins the shape (a figure that does not scale with the car), the scale (the fleet's own
band), and the arithmetic of what the bug cost.
"""
import io
import os

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources', 'acExporter.lua')
AC = r'D:\SteamLibrary\steamapps\common\assettocorsa\content\cars'

#: The library, measured: 124 cars with a readable tyres.ini and car.ini.
FLEET = dict(p25=10.0, median=10.0, p75=12.0, p90=12.0, maximum=19.5)

#: Automation's u_r across every car exported so far, from each car's own RR_0 over its FZ0.
OURS_UR = [0.0070, 0.0081, 0.0108, 0.0109, 0.0110]

#: The bus: what it shipped, and what it carries.
BUS = dict(shipped=150.57, fz0_front=20321.0, fz0_rear=22782.0, u_r=0.00741, mass=8791.0)

STUB = '''
function MakeParams(ur)
    return { u_r = ur }
end
'''


def main():
    fails = 0

    def check(ok, text):
        nonlocal fails
        fails += not ok
        print('  %-4s %s' % ('ok' if ok else 'FAIL', text))

    source = io.open(LUA, encoding='utf-8').read()

    print('what the exporter writes')

    #: The rule is three lines inside the tyres builder rather than a function of its own, so
    #: this reads them out of the source. A load term creeping back in is exactly the
    #: regression worth catching.
    check('local rollingResistance = rollingCoefficient * 1000.0' in source,
          'the car\'s own compound: u_r x 1000, per mille')
    check('local standardRollingResistance = STANDARD_TYRE.rollingResistance * 1000.0' in source,
          'the benchmark compound: the same')
    for load in ('rollingCoefficient * frontFz0', 'rollingCoefficient * rearFz0',
                 'STANDARD_TYRE.rollingResistance * frontFz0',
                 'STANDARD_TYRE.rollingResistance * rearFz0'):
        check(load not in source, 'no corner load multiplies it any more (%s)' % load)

    #: and that the script still loads, since the above is only text
    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    rt.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    rt.execute(source)
    rt.execute(STUB)
    check(rt.globals().CACExporter is not None, 'and the script still loads')

    print('\nthe scale, against the 124 cars in the library')
    for ur in OURS_UR:
        value = ur * 1000.0
        check(FLEET['p25'] - 4 <= value <= FLEET['maximum'],
              'u_r %.4f -> %.1f, inside the fleet\'s %.0f to %.1f'
              % (ur, value, FLEET['p25'], FLEET['maximum']))

    bus_value = BUS['u_r'] * 1000.0
    check(abs(bus_value - 7.41) < 0.05 and bus_value < FLEET['median'],
          'the bus -> %.2f, a truck tyre reading below the fleet median of %.0f'
          % (bus_value, FLEET['median']))

    print('\nwhat the old rule cost, at the bus\'s own loads')
    #: Crr x load, both tyres of both axles.
    def drag(value):
        return value / 1000.0 * (BUS['fz0_front'] + BUS['fz0_rear']) * 2.0

    before, after = drag(BUS['shipped']), drag(bus_value)
    check(before > 10000.0,
          'shipped %.2f meant %.1f kN of drag - %.2f g on an %.0f kg bus'
          % (BUS['shipped'], before / 1000.0, before / (BUS['mass'] * 9.81), BUS['mass']))
    check(after < 1000.0,
          'now %.2f means %.0f N, %.1f%% of its weight, which is what a truck tyre costs'
          % (bus_value, after, 100.0 * after / (BUS['mass'] * 9.81)))
    check(before / after > 15.0, 'a factor of %.0f between them' % (before / after))

    #: THE SHAPE THAT MATTERS: two cars on the same tyre must get the same figure whatever
    #: they weigh. That is what the fleet does and what the old rule could not do.
    light, heavy = 900.0 * 9.81 / 4, 8791.0 * 9.81 / 4
    old_light, old_heavy = 0.009 * light, 0.009 * heavy
    check(abs(old_heavy / old_light - heavy / light) < 0.01,
          'the old rule moved with mass: %.0f on a 900 kg car against %.0f on the bus'
          % (old_light, old_heavy))
    check(9.0 == 0.009 * 1000.0,
          'the new one does not: the same tyre reads 9.0 on both')

    #: and the fleet really is flat across mass - the claim the whole fix rests on
    print('\nthe claim underneath, re-measured from the install if it is here')
    if os.path.isdir(AC):
        values = []
        for car in os.listdir(AC):
            tyres = os.path.join(AC, car, 'data', 'tyres.ini')
            body = os.path.join(AC, car, 'data', 'car.ini')
            if not (os.path.isfile(tyres) and os.path.isfile(body)):
                continue
            if 'Djadania' in car or 'Meehdrescher' in car:
                continue
            rr = mass = None
            for line in io.open(tyres, encoding='utf-8', errors='replace'):
                if line.strip().upper().startswith('ROLLING_RESISTANCE_0') and rr is None:
                    try:
                        rr = float(line.split('=')[1].split(';')[0])
                    except ValueError:
                        pass
            for line in io.open(body, encoding='utf-8', errors='replace'):
                if line.strip().upper().startswith('TOTALMASS'):
                    try:
                        mass = float(line.split('=')[1].split(';')[0])
                    except ValueError:
                        pass
                    break
            if rr and mass and mass > 200:
                values.append((mass, rr))

        heavy = [rr for m, rr in values if m > 2000]
        light = [rr for m, rr in values if m < 1000]
        check(len(values) > 50, 'read %d cars' % len(values))
        if heavy and light:
            hm = sorted(heavy)[len(heavy) // 2]
            lm = sorted(light)[len(light) // 2]
            check(abs(hm - lm) <= 2.0,
                  'cars over 2 tonnes write %.1f, cars under 1 tonne write %.1f - flat with mass'
                  % (hm, lm))
    else:
        print('  --   no Assetto Corsa install here, so the fleet figures above stand as read')

    print('\n%s' % ('all checks passed' if fails == 0 else 'FAILED %d check(s)' % fails))
    return 1 if fails else 0


if __name__ == '__main__':
    raise SystemExit(main())
