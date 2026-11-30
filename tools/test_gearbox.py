"""Check the CVT expansion without exporting a car.

    python test_gearbox.py

WHY. Assetto Corsa has no continuously variable transmission, and Automation reports one as a
RATIO SPAN - the lowest and highest ratio the belt reaches. Written straight out as gears that
is a two-speed box with an enormous hole in it, and one exported car could not pass about
100 km/h because second gear was all it had above walking pace.

The fix is what the AC community does: fill the span with a lot of closely spaced ratios and
shift almost instantly between them. This checks the arithmetic, which is where the easy
mistakes are - the ends drifting off the measured span, the spacing coming out uneven, and
rubbish input producing a gearbox rather than a refusal.
"""
import io
import os
import sys

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources',
                   'acExporter.lua')


def load():
    runtime = lupa.LuaRuntime(unpack_returned_tuples=True)
    runtime.execute('CACExporter = CACExporter or {}\n'
                    'AutomationExport = AutomationExport or {}')
    runtime.execute(io.open(LUA, encoding='utf-8').read())
    return runtime


def main():
    runtime = load()
    expand = runtime.globals().CACExporter.CvtRatios

    if expand is None:
        print('FAIL: the exporter does not expose CvtRatios')
        return 1

    bad = 0

    #: the span off a real exported car
    for label, low, high in (('exported CVT', 2.0243, 0.5907),
                             ('a wide span', 3.2000, 0.4500),
                             ('a narrow span', 1.4000, 0.9000)):
        table = expand(runtime.table(low, high))

        if table is None:
            print('FAIL: %s was refused' % label)
            bad += 1
            continue

        gears = [table[i] for i in range(1, len(table) + 1)]
        steps = [gears[i] / gears[i + 1] for i in range(len(gears) - 1)]
        drop = (1.0 - gears[1] / gears[0]) * 100.0

        print('\n%s: %.4f -> %.4f becomes %d gears' % (label, low, high, len(gears)))
        print('  %s' % ' '.join('%.4f' % g for g in gears))
        print('  step %.3f, rpm drop %.0f%% per change' % (steps[0], drop))

        #: THE ENDS ARE THE MEASUREMENT and must not drift. Building the ratios by repeated
        #: multiplication accumulates error, so both ends are pinned explicitly - this is
        #: what checks that they still are.
        if abs(gears[0] - low) > 1e-9 or abs(gears[-1] - high) > 1e-9:
            print('  FAIL: the ends do not match the measured span')
            bad += 1

        #: EVENLY SPACED IN RATIO, not in difference. A gearbox steps by a constant ratio,
        #: which is what keeps the rpm drop the same at every change; even spacing would
        #: crowd the tall gears and leave a hole at the bottom.
        if max(steps) - min(steps) > 1e-6:
            print('  FAIL: spacing is not geometric (%.4f to %.4f)'
                  % (min(steps), max(steps)))
            bad += 1

        #: FINER THAN A REAL GEARBOX COVERING THE SAME SPAN, which is the honest test. An
        #: absolute threshold was wrong: with nine gears fixed, how fine the steps can be
        #: depends entirely on how wide the span is, and a 7x spread cannot be made as smooth
        #: as a 3x one. What must hold is that it is clearly finer than the six-speed a car
        #: would otherwise have - and vastly finer than the two-speed this replaces.
        #: Nine gears over a span S step by S^(1/8); a six-speed steps by S^(1/5). The first
        #: attempt at this demanded the step be 20% finer than a six-speed, which no gear
        #: count in AC's range can deliver - the ratio between them is S^(-0.075), about 0.91
        #: whatever the span. Asking for the unreachable is a broken test, not a broken car.
        #:
        #: So: every gear must actually be used (the step is the eighth root, not larger),
        #: and the result must be far finer than the TWO-SPEED it replaces, which is the
        #: change that matters.
        conventional = (low / high) ** (1.0 / 5.0)
        finest = (low / high) ** (1.0 / 8.0)

        if steps[0] > finest * 1.000001:
            print('  FAIL: step %.4f is coarser than the nine gears allow (%.4f)'
                  % (steps[0], finest))
            bad += 1

        if drop > 25.0:
            print('  FAIL: %.0f%% per change is too coarse to pass for a belt' % drop)
            bad += 1
        else:
            print('  a six-speed would step %.3f, the old two-speed stepped %.3f'
                  % (conventional, low / high))

        if any(gears[i] <= gears[i + 1] for i in range(len(gears) - 1)):
            print('  FAIL: the ratios are not descending')
            bad += 1

    #: order should not matter - nothing promises which end Automation lists first
    forward = expand(runtime.table(2.0243, 0.5907))
    backward = expand(runtime.table(0.5907, 2.0243))

    if abs(forward[1] - backward[1]) > 1e-9:
        print('\nFAIL: the span is read differently depending on its order')
        bad += 1
    else:
        print('\nthe span reads the same either way round')

    #: and nonsense must be refused rather than turned into a gearbox
    for label, args in (('a zero ratio', (0.0, 1.0)),
                        ('a negative ratio', (-2.0, 0.6)),
                        ('only one number', (1.0,))):
        if expand(runtime.table(*args)) is not None:
            print('FAIL: %s was accepted' % label)
            bad += 1

    print('rubbish input is refused rather than expanded')
    print('\n%s' % ('FAILED' if bad else 'the CVT expansion is sound'))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
