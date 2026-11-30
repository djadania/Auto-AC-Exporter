"""Check the gear sliders setup.ini offers, and the .rto files they name.

    python test_gearsetup.py

WHY. Gear ratios were never adjustable: setup.ini wrote `USE_GEARSET=0` and no gear section at
all, so a car whose gearing was wrong had to be re-exported. AC's gear sliders are not
MIN/MAX/STEP like the rest - each names an .rto file of `name|ratio` lines - so the ways to be
wrong are different too, and each is checked:

  - a slider naming a file that is not written (the setup screen does not open)
  - the car's own ratio missing from its list (the slider cannot sit on the car's gearing)
  - a CVT getting a slider for each of its fourteen invented steps
  - a car whose gearbox could not be read inheriting the PREVIOUS car's gearing
"""
import io
import os
import re

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources',
                   'acExporter.lua')


def runtime():
    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    rt.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    rt.execute(io.open(LUA, encoding='utf-8').read())
    return rt


def setup(rt, ratios, final, cvt):
    g = rt.globals()
    g.GEARING = rt.table_from({'ratios': rt.table_from(ratios) if ratios is not None else None,
                               'final': final, 'cvt': cvt})
    calc = rt.table_from({'CarInfo': rt.table_from({'TrimInfo': rt.table_from({})})})
    ini, files = g.CACExporter.BuildSetupIni(calc)
    return ini, dict(files.items()) if files is not None else {}


def ratios_in(text):
    return [float(line.split('|')[1]) for line in text.splitlines() if '|' in line]


def main():
    rt = runtime()
    bad = 0

    def check(ok, what):
        nonlocal bad
        bad += not ok
        print('  %-4s %s' % ('ok' if ok else 'FAIL', what))

    box = [3.827, 2.36, 1.685, 1.312, 1.0, 0.793]
    ini, files = setup(rt, box, 4.1, False)

    named = re.findall(r'^RATIOS=(\S+)', ini, re.M)
    check(len(named) == len(box) + 1, 'a slider per gear plus the final drive (%d)' % len(named))
    check(all(n in files for n in named), 'every .rto a slider names is written')
    check(ini.count('[FINAL_GEAR_RATIO]') == 1, 'one final drive slider')

    for i, ratio in enumerate(box, 1):
        listed = ratios_in(files['gear%d.rto' % i])
        exact = any(abs(r - ratio) < 5e-5 for r in listed)
        ordered = listed == sorted(listed, reverse=True)
        reach = listed[0] / ratio, listed[-1] / ratio
        check(exact and ordered and reach[0] > 1.25 and reach[1] < 0.8,
              'gear %d lists %.3f exactly, %d steps, %.3f to %.3f' % (
                  i, ratio, len(listed), listed[-1], listed[0]))

    listed = ratios_in(files['final.rto'])
    check(any(abs(r - 4.1) < 5e-5 for r in listed), 'final.rto lists 4.100 exactly')

    ini, files = setup(rt, [3.0 * 0.9 ** i for i in range(14)], 3.9, True)
    check('[GEAR_1]' not in ini and '[FINAL_GEAR_RATIO]' in ini and list(files) == ['final.rto'],
          'a CVT gets the final drive only, not fourteen step sliders')

    #: the stale-gearing guard lives in BuildDrivetrainIni: it must empty GEARING first thing,
    #: even when it then gives up because the gearbox could not be read
    rt.globals().GEARING = rt.table_from({'ratios': rt.table_from([9.9]), 'final': 9.9,
                                          'cvt': False})
    calc = rt.table_from({'CarInfo': rt.table_from({'TrimInfo': rt.table_from({})})})
    rt.globals().CACExporter.BuildDrivetrainIni(calc)
    ini, files = setup(rt, None, None, False)
    stale = rt.globals().GEARING.ratios
    check(stale is None and '[GEAR_1]' not in ini and not files,
          'an unreadable gearbox leaves no gear sliders from the car before')

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
