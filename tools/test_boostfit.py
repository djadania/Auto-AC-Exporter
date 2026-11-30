"""Check the exporter's turbo fit against both shapes of boost curve.

    python test_boostfit.py

WHY. AC has no supercharger, so a blower is written as a turbo - and the fit that reads
REFERENCE_RPM as "the first rpm within 1% of peak" returns the LAST rpm when the curve is
flat, which is precisely what a positive-displacement supercharger's curve is. The first one
exported came out ramping linearly to 5800 rpm instead of making its boost off idle.

The two curves below are the two cases that matter, and they are checked for the thing that
actually goes wrong - WHERE THE BOOST IS at low rpm - rather than for particular values of
REFERENCE_RPM and GAMMA, which are only a means to that.
"""
import io
import os
import sys

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources',
                   'acExporter.lua')

RPM = [500 * n for n in range(2, 17)]          # 1000 .. 8000


def blower(rpm):
    """A Roots blower: geared to the crank, so boost is there from just off idle and stays
    nearly flat. Creeps up a few percent to a peak at the top, which is what fooled the old
    fit into calling the top of the range its reference point."""
    if rpm < 1200:
        return 0.28 * (rpm / 1200.0)
    return 0.28 + 0.006 * (rpm - 1200) / 4600.0


def turbo(rpm):
    """A turbo: nothing low down, a hard ramp, then the wastegate holds it."""
    if rpm < 2200:
        return 0.0
    if rpm > 4200:
        return 0.80
    return 0.80 * ((rpm - 2200) / 2000.0) ** 2


def load():
    runtime = lupa.LuaRuntime(unpack_returned_tuples=True)
    runtime.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    runtime.execute(io.open(LUA, encoding='utf-8').read())
    return runtime


def main():
    runtime = load()
    exporter = runtime.globals().CACExporter
    bad = 0

    for name, shape in (('supercharger (flat)', blower), ('turbo (ramping)', turbo)):
        measured = [shape(r) for r in RPM]
        fit = exporter.FitTurbo(runtime.table(*measured), runtime.table(*RPM))

        print('\n%s' % name)
        print('  fitted  peak %.3f  REFERENCE_RPM %.0f  GAMMA %.2f'
              % (fit.peak, fit.refRpm, fit.gamma))

        #: WHAT THE CLAMP COSTS. GAMMA is held to 5 by a convention read off other people's
        #: cars, and it pins at exactly 5.000 on most real turbos - so the fit is stopping at
        #: the boundary rather than finding a best. Printed rather than asserted: the question
        #: is how much fidelity that costs, and only real curves can answer it.
        if fit.clamped:
            print('  the curve wants GAMMA %.2f at %.0f rpm; the clamp costs %.4f bar'
                  % (fit.freeGamma, fit.freeRefRpm, fit.miss - fit.freeMiss))
        else:
            print('  the fit sits inside the 1-5 range, so nothing is being held back')

        #: THE REAL TEST: how far the model is from the measurement, where it matters.
        worst, worst_rpm = 0.0, 0
        for rpm, want in zip(RPM, measured):
            got = exporter.TurboBoostAt(fit, rpm)
            if abs(got - want) > worst:
                worst, worst_rpm = abs(got - want), rpm

        share = worst / max(measured) if max(measured) else 0
        print('  worst miss %.3f bar at %d rpm (%.0f%% of peak)' % (worst, worst_rpm,
                                                                   share * 100))

        if share > 0.15:
            print('  FAIL: the modelled curve is not the measured one')
            bad += 1

        #: and specifically at 2000 rpm, which is where the two shapes disagree most and
        #: where the supercharged car felt wrong
        low = exporter.TurboBoostAt(fit, 2000)
        print('  at 2000 rpm: %.3f bar modelled, %.3f measured' % (low, shape(2000)))

        if abs(low - shape(2000)) > 0.10:
            print('  FAIL: wrong by %.3f bar at 2000 rpm' % abs(low - shape(2000)))
            bad += 1

    print('\n%s' % ('FAILED' if bad else 'both curve shapes fit'))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
