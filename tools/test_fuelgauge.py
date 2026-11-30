"""Check the fuel needle's step is per LITRE, not per tank.

    python test_fuelgauge.py

WHY. The `~prop:` fuel marker is BeamNG's `fuel`, a fraction of the tank from 0 to 1, while AC's
[FUEL_INDICATOR] is fed litres - across the 30 installed cars that set one, STEP x MAX_FUEL gives a
full-tank sweep of 17 to 180 degrees, median 74. The exporter passed the marker's degrees per
TANK straight through as degrees per LITRE, so a 120 degree gauge on a 75 litre tank swung 9000
degrees and the needle went crazy.

The tank size only reaches the DLL, so the step travels as @@GEODIV:FUEL_MAX|...@@; this checks
the token is written, and that dividing it by the tank lands the sweep back on the marker's own.
"""
import io
import os
import re

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources',
                   'acExporter.lua')


def main():
    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    rt.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    rt.execute(io.open(LUA, encoding='utf-8').read())

    def marker(name, swing, sign, low, high):
        return rt.table_from({'name': name, 'swing': swing, 'sign': sign, 'low': low,
                              'high': high, 'mesh': 1})

    #: a 120 degree fuel gauge (-120 per tank, as acTweaker writes a clockwise one) and a
    #: speedometer beside it, which must be left exactly as it was
    ini = rt.globals().AnalogInstrumentsIni(rt.table_from([
        marker('fuel', 120.0, -1, 0.0, 1.0),
        marker('wheelspeed', 3.6, -1, 0.0, 75.0),
    ]))

    bad = 0
    fuel = re.search(r'\[FUEL_INDICATOR\](.*?)(?=^\[|\Z)', ini, re.S | re.M).group(1)
    speed = re.search(r'\[SPEED_INDICATOR\](.*?)(?=^\[|\Z)', ini, re.S | re.M).group(1)

    token = re.search(r'^STEP=@@GEODIV:FUEL_MAX\|(-?[\d.]+)@@', fuel, re.M)
    ok = token is not None
    bad += not ok
    print('  %-4s fuel STEP is divided by the tank on the DLL side' % ('ok' if ok else 'FAIL'))

    if token:
        for tank in (35.0, 75.0):
            step = float(token.group(1)) / tank
            sweep = step * tank
            ok = abs(sweep + 120.0) < 1e-3 and abs(step * 1.0 - (-120.0 / tank)) < 1e-6
            bad += not ok
            print('  %-4s %2.0f litre tank: %.3f deg per litre, %.0f degrees from empty to full'
                  % ('ok' if ok else 'FAIL', tank, step, sweep))

    #: JoinLines ends lines with CRLF, so `$` alone would sit after the \r and never match
    ok = re.search(r'^STEP=-1\.000000\r?$', speed, re.M) is not None and '@@' not in speed
    bad += not ok
    print('  %-4s the speedometer is untouched (degrees per km/h, no token)'
          % ('ok' if ok else 'FAIL'))

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
