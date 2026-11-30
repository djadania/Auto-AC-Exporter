"""Check that a car's toe means the same thing in both files that describe it.

    python test_toe.py

WHY. Toe is written TWICE and the two were computed independently:

    data/suspensions.ini   TOE_OUT, the car's base setting
    data/setup.ini         TOE_OUT_LF/RF/LR/RR, the slider range, in "clicks"

TOE_OUT is not an angle - it is a lateral offset, and AC reads the angle as
atan(TOE_OUT / 0.25). Both places originally treated it as radians, which made every car run
four times the toe it asked for; one exported car could not exceed 30 km/h.

Correcting the base alone changed NOTHING a driver could feel, because AC restores the last
setup on load and the slider therefore decides what the car runs. That is the failure this
file exists to prevent: not a wrong number, but two numbers that stopped agreeing.
"""
import io
import math
import os
import re
import sys

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources',
                   'acExporter.lua')
EXPORTS = os.path.join(os.environ.get('USERPROFILE', ''), 'Documents',
                       'Assetto Corsa Export')

#: AC reads TOE_OUT as an offset over this reference length. MEASURED, by putting the front
#: toe slider at each end of its range and reading the angle back: 580 clicks gave 2.49 deg and
#: 730 gave 3.14, implying 0.13338 and 0.13307. The 0.25 this replaced was solved for from a
#: reading a saved setup was actually producing, so the base was never what was measured.
REFERENCE = 0.1332

#: measured across 37 stock axles whose setup range brackets their own base toe
CLICKS_PER_UNIT = 100000.0

#: Used only to tell a stale export from a live fault.
PLUGIN = os.path.join(
    r'C:\Program Files (x86)\Steam\steamapps\common\Automation\UE427',
    'AutomationGame', 'Content', 'ExportPlugins', 'acExporter_x64.dll')


def degrees_of(toe_out):
    return math.degrees(math.atan(abs(toe_out) / REFERENCE))


def section(text, name):
    found = re.search(r'^\[' + name + r'\][^\[]*', text, re.M)
    return found.group(0) if found else ''


def number(text, key):
    found = re.search(r'^%s=(-?[\d.]+)\s*$' % key, text, re.M)
    return float(found.group(1)) if found else None


def check_conversion(runtime):
    """The angle must survive the round trip out to TOE_OUT and back."""
    to_out = runtime.globals().CACExporter.ToeOut

    if to_out is None:
        print('FAIL: the exporter does not expose ToeOut')
        return 1

    bad = 0
    print('%-14s %-12s %-9s %s' % ('Automation', 'TOE_OUT', 'AC reads', ''))

    for stated in (1.5, 0.6, 0.2, 0.05, 0.0):
        #: Automation reports toe-IN; ToeOut flips it, hence the negative argument
        value = to_out(-stated)
        back = degrees_of(value)

        note = ''
        if abs(back - stated) > 0.005:
            note = '   FAIL: should read %.2f' % stated
            bad += 1

        print('%-14s %-12.5f %-9.2f%s' % ('%.2f deg' % stated, value, back, note))

    #: and zero must stay exactly zero rather than becoming a tiny offset
    if to_out(0.0) != 0.0:
        print('FAIL: zero toe did not come out as zero')
        bad += 1

    return bad


def check_exports():
    """On every exported car, the slider's centre must mean the same as the base."""
    if not os.path.isdir(EXPORTS):
        print('\n(no export folder, so no cars to cross-check)')
        return 0

    #: ONLY CARS EXPORTED BY THE CURRENT BUILD can answer this. Everything older was written
    #: when the slider used the old scale, so it disagrees by construction - failing those
    #: measures the age of the file rather than the state of the code, and would leave this
    #: permanently red until every car happened to be re-exported.
    built = os.path.getmtime(PLUGIN) if os.path.isfile(PLUGIN) else 0

    bad = 0
    checked = 0
    stale = 0
    print('\n%-32s %-10s %-10s %s' % ('car', 'base deg', 'slider deg', ''))

    for car in sorted(os.listdir(EXPORTS)):
        susp = os.path.join(EXPORTS, car, 'data', 'suspensions.ini')
        setup = os.path.join(EXPORTS, car, 'data', 'setup.ini')

        if not (os.path.isfile(susp) and os.path.isfile(setup)):
            continue

        stext = io.open(susp, encoding='utf-8', errors='ignore').read()
        utext = io.open(setup, encoding='utf-8', errors='ignore').read()

        for axle, corner in (('FRONT', 'TOE_OUT_LF'), ('REAR', 'TOE_OUT_LR')):
            base = number(section(stext, axle), 'TOE_OUT')
            block = section(utext, corner)

            if base is None or not block:
                continue

            low, high = number(block, 'MIN'), number(block, 'MAX')

            if low is None or high is None:
                continue

            if os.path.getmtime(susp) < built:
                stale += 1
                continue

            checked += 1
            middle = (low + high) * 0.5 / CLICKS_PER_UNIT

            base_deg = degrees_of(base)
            slider_deg = degrees_of(middle)

            #: THE TWO MUST AGREE. A tenth of a degree of slack covers the range being
            #: stepped to a round number of clicks.
            if abs(base_deg - slider_deg) > 0.1:
                print('%-32s %-10.2f %-10.2f FAIL: %s disagrees'
                      % (car[:31], base_deg, slider_deg, axle))
                bad += 1

    if not bad:
        print('%d axles checked, base and slider agree on every one (%d skipped, '
              'exported before the current build)' % (checked, stale))

    return bad


def main():
    runtime = lupa.LuaRuntime(unpack_returned_tuples=True)
    runtime.execute('CACExporter = CACExporter or {}\n'
                    'AutomationExport = AutomationExport or {}')
    runtime.execute(io.open(LUA, encoding='utf-8').read())

    bad = check_conversion(runtime) + check_exports()

    print('\n%s' % ('FAILED' if bad else 'toe means the same in both files'))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
