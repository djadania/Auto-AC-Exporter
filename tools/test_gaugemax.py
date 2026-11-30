"""Check that a needle stops at the top of its dial.

    python test_gaugemax.py

WHY. Reported 2026-09-17: a 320 km/h speedo whose needle carries on round past 320. AC clamps the
BOTTOM of a dial with MIN_VALUE and has nothing for the top - one car in the whole library writes
MAX_VALUE and acs.exe does not contain that string, so the key does nothing.

What AC does have is a lookup table, and its curves hold their end values, so a table that ends at
the dial's maximum pins the needle there. The fleet uses two forms and this follows each where it
is used: an inline LUT= on the rpm, water and turbo dials, and a data/analog_speed_curve.lut file
for the speedo.

Both are written as the same straight line the gauge already follows, which is the point of these
checks: BELOW the maximum the needle must read exactly as it did before, whichever of the two AC
decides to use, and the table may only change what happens past the end.
"""
import io
import os
import re

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources', 'acExporter.lua')
ACS = 'D:/SteamLibrary/steamapps/common/assettocorsa/acs.exe'

#: name, sign, degrees per unit, low, high - the markers as a car's description writes them
GAUGES = [
    ('wheelspeed', -1, 3.6, 0.0, 88.9, 'SPEED_INDICATOR', 1.0 / 3.6),
    ('rpmtacho', -1, 0.04, 0.0, 7000.0, 'RPM_INDICATOR', 1.0),
    ('turboboost', 1, 4.5, -10.0, 30.0, 'TURBO_INDICATOR', 14.5038),
    ('watertemp', 1, 2.0, 40.0, 130.0, 'WATER_TEMP', 1.0),
    ('fuel', 1, 120.0, 0.0, 1.0, 'FUEL_INDICATOR', 1.0),
]


def ini(text):
    out, section = {}, None
    for line in (text or '').replace('\r', '').split('\n'):
        bare = line.split(';')[0].strip()
        if bare.startswith('['):
            section = bare.strip('[]').upper()
        elif '=' in bare and section:
            k, v = bare.split('=', 1)
            out[(section, k.strip().upper())] = v.strip()
    return out


def main():
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    rt.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    rt.execute(io.open(LUA, encoding='utf-8').read())
    g = rt.globals()
    marker = rt.eval('''function(name, sign, swing, low, high)
      return { { name = name, mesh = 1, sign = sign, swing = swing, low = low, high = high } }
    end''')

    print('every dial stops where its marker says it ends')

    for name, sign, swing, low, high, section, unit in GAUGES:
        text = str(g.AnalogInstrumentsIni(marker(name, sign, swing, low, high)))
        keys = ini(text)
        curve = g.ANALOG_SPEED_CURVE
        curve = str(curve) if curve else None

        #: the fuel gauge's STEP is a token the DLL resolves against the tank, so it is not a
        #: number here - which is itself half the reason that dial takes no table
        raw_step = keys[(section, 'STEP')]

        if name == 'fuel':
            check((section, 'LUT') not in keys and g.ANALOG_SPEED_CURVE is None,
                  '%-11s left alone: its dial is the tank, which AC cannot exceed' % name)
            check(raw_step.startswith('@@'),
                  '%-11s and its STEP is still the tank token, %s' % (name, raw_step))
            continue

        zero = float(keys[(section, 'ZERO')])
        step = float(raw_step)

        #: the top of the dial in AC's own unit, and the angle the gauge already turns to there
        ac_high = high / unit
        want = zero + step * ac_high

        if section == 'SPEED_INDICATOR':
            check(curve is not None and (section, 'LUT') not in keys,
                  '%-11s takes the data/analog_speed_curve.lut file, as the fleet does' % name)

            if curve:
                points = [p.split('|') for p in curve.strip().split('\n')]
                last = [float(x) for x in points[-1]]
                check(abs(last[0] - ac_high) < 0.1,
                      '%-11s curve ends at %.1f, the marker\'s own maximum' % (name, last[0]))
                check(abs(last[1] - want) < 0.5,
                      '%-11s and at %.1f degrees, which is where ZERO + STEP already put it'
                      % (name, last[1]))
            continue

        lut = keys.get((section, 'LUT'))
        check(lut is not None, '%-11s gets an inline LUT' % name)

        if lut:
            pairs = re.findall(r'([-\d.]+)=([-\d.]+)', lut)
            check(len(pairs) == 2, '%-11s LUT has both ends: %s' % (name, lut))
            top = [float(x) for x in pairs[-1]]
            check(abs(top[0] - ac_high) < 0.01,
                  '%-11s ends at %.3f in AC\'s unit, the marker\'s maximum' % (name, top[0]))
            check(abs(top[1] - want) < 0.05,
                  '%-11s and at %.2f degrees, where ZERO + STEP already put it' % (name, top[1]))

            bottom = [float(x) for x in pairs[0]]
            floor = float(keys[(section, 'MIN_VALUE')])
            check(abs(bottom[0] - floor) < 0.01,
                  '%-11s starts at MIN_VALUE (%.3f), so the two agree' % (name, floor))

    print()
    print("against AC's own vocabulary")

    if os.path.exists(ACS):
        blob = io.open(ACS, 'rb').read().decode('utf-16-le', 'ignore')
        check('MAX_VALUE' not in blob,
              'acs.exe has no MAX_VALUE key, which is why the top needed a table at all')
        check('MIN_VALUE' in blob and 'LUT' in blob,
              'it does read MIN_VALUE and LUT')
        check('/data/analog_speed_curve.lut' in blob,
              'and it reads data/analog_speed_curve.lut for the speedo')
    else:
        print('  (no Assetto Corsa install here, so the key names could not be confirmed)')

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
