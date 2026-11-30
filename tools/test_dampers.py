"""Check every damper written to suspensions.ini sits properly inside the setup.ini slider for it.

    python test_dampers.py

WHY. The two files used to read the dampers' inputs separately, and agreed only while
CachedSuspension.CaseA was present. Without it they parted two ways - suspensions.ini fell back to
an invented rate of 2500 where setup.ini used Automation's DamperStiffness, and setup.ini used a
corner weight of 0, which switches the damping-ratio scale off - so the car was scaled and its
slider was not. On the Beret's own figures that wrote a front bump near 2546 against a slider
that stopped at 1568: pinned, with the car's own setting unreachable from the setup screen.

Both now read DamperInputs. This runs BOTH builders on the same car, with CaseA, without it, and
without DamperStiffness either, and requires every written damper to sit inside its slider and
away from both ends. It checks the agreement, not a number copied into this file.

ALSO PINNED: the corner weight is SPRUNG weight. CaseA's four WheelWeights sum to its TotalWeight,
786.5 kg on a 940 kg car, and CaseA's own unsprung-to-sprung ratios account for the difference to
within half a per cent. The fallback, used without CaseA, has to mean the same thing.
"""
import io
import os

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources',
                   'acExporter.lua')

#: The Beret 1400, verbatim from its automation_api_dump.txt
BERET = dict(front_wheel=237.43446662787, rear_wheel=155.83574552906,
             front_ratio=0.16407953397023, rear_ratio=0.22751941795226,
             total_weight=786.54042431386, car_mass=940.0)

MAKE_CALC = """
function MakeCalc(withCaseA, withDamperStiffness)
    local caseA = nil
    if withCaseA then
        caseA = { FrontWheelWeight = 237.43446662787, RearWheelWeight = 155.83574552906,
                  FrontDampingRate = 1400, RearDampingRate = 1200,
                  FrontUnsprungToSprungRatio = 0.16407953397023,
                  RearUnsprungToSprungRatio = 0.22751941795226,
                  TravelRemainingFront = 77.6, TravelRemainingRear = 90.6,
                  FrontBumpTravel = 89.4, RearBumpTravel = 98 }
    end
    local function Axle(spring, damper, arb)
        return { SpringStiffness = spring, ARBStiffness = arb, Camber = -0.5, Toe = 0,
                 DamperStiffness = withDamperStiffness and damper or nil, Range = 0.1 }
    end
    local calc = {
        CarInfo = {
            PlatformInfo = { FrontSuspension = { Name = "Suspend_MacPher_Name" },
                             RearSuspension = { Name = "Suspend_Torsion_Name" } },
            TrimInfo = {
                SuspensionDetails = { Front = Axle(20000, 1400, 1600), Rear = Axle(18000, 1200, 1200),
                                      RideHeight = 27.3 },
                CachedSuspension = { CaseA = caseA },
                CachedCG = { TotalMass = 940,
                             AllVectors = { FrontUnsprung = { Mass = 78 },
                                            RearUnsprung = { Mass = 71 } } },
                Results = { Weight = 940 },
            },
        },
    }
    calc.GetCarParameters = function()
        return { length = 2.35, FrontTrackWidth = 1.355, RearTrackWidth = 1.326,
                 DrivenTyreRadius = 0.28, h_rf = -0.3, h_rr = -0.25 }
    end
    calc.CalculateDynamicCG = function() return { l_f = 0.94, l_r = 1.41 } end
    return calc
end
"""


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


def number(value):
    """Tokens are resolved by the DLL; the script's own fallback travels after the bar."""
    value = str(value)
    if value.startswith('@@GEO:'):
        value = value[6:].rstrip('@').split('|')[1]
    return float(value.split(',')[0])


def main():
    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    rt.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    rt.execute(io.open(LUA, encoding='utf-8').read())
    rt.execute(MAKE_CALC)
    g = rt.globals()
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    #: ---------------------------------------------------------- the measurement it rests on
    print('CaseA WheelWeight is SPRUNG weight (the Beret 1400\'s own figures)')
    sprung = 2 * BERET['front_wheel'] + 2 * BERET['rear_wheel']
    unsprung = (2 * BERET['front_wheel'] * BERET['front_ratio']
                + 2 * BERET['rear_wheel'] * BERET['rear_ratio'])
    check(abs(sprung - BERET['total_weight']) < 0.01,
          'four WheelWeights sum to CaseA TotalWeight: %.1f kg' % sprung)
    check(abs((sprung + unsprung) - BERET['car_mass']) / BERET['car_mass'] < 0.01,
          'plus the unsprung mass from CaseA\'s ratios (%.1f kg) = %.1f kg, the car is %.0f'
          % (unsprung, sprung + unsprung, BERET['car_mass']))

    #: ---------------------------------------------------------- the two files agree
    for label, with_case_a, with_stiffness in (
            ('with CaseA', True, True),
            ('without CaseA', False, True),
            ('without CaseA or DamperStiffness', False, False)):
        print()
        print(label)
        calc = g.MakeCalc(with_case_a, with_stiffness)
        susp = ini(g.CACExporter.BuildSuspensionsIni(calc))
        setup_text, _files = g.CACExporter.BuildSetupIni(calc)
        setup = ini(setup_text)

        for axle, corner in (('FRONT', 'LF'), ('REAR', 'LR')):
            for key in ('DAMP_BUMP', 'DAMP_REBOUND'):
                written = number(susp[(axle, key)])
                lo = float(setup[('%s_%s' % (key, corner), 'MIN')])
                hi = float(setup[('%s_%s' % (key, corner), 'MAX')])
                span = hi - lo
                #: inside, and not jammed against either end - "pinned at maximum" was the bug
                inside = lo <= written <= hi
                clear = span > 0 and lo + 0.1 * span < written < hi - 0.1 * span
                check(inside and clear,
                      '%-5s %-12s written %6.0f   slider %5.0f to %5.0f   (%.0f%% along)'
                      % (axle, key, written, lo, hi,
                         100.0 * (written - lo) / span if span > 0 else float('nan')))

    #: ---------------------------------------------------------- what the rate does, stated honestly
    print()
    print('the damping rate sets the SHAPE; the level comes from the spring and the mass')
    a = ini(g.CACExporter.BuildSuspensionsIni(g.MakeCalc(False, True)))
    b = ini(g.CACExporter.BuildSuspensionsIni(g.MakeCalc(False, False)))
    bump_real = number(a[('FRONT', 'DAMP_BUMP')])
    bump_invented = number(b[('FRONT', 'DAMP_BUMP')])
    #: DamperScale rescales to a target damping ratio, and the input rate cancels out of that:
    #: bump = 0.8 x rate x (0.67 x critical / rate). So Automation's DamperStiffness and the 2500
    #: fallback write the SAME damper. Pinned so nobody mistakes the rate chain for the fix - it
    #: only matters when the scale gives up outside 0.4 to 4.0. The CORNER WEIGHT was the fix:
    #: run against the code before it, the front bump sat 179% along a slider it could not reach.
    check(abs(bump_real - bump_invented) < 1.0,
          'DamperStiffness and the 2500 fallback write the same bump (%.0f and %.0f)'
          % (bump_real, bump_invented))

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
