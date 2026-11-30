"""Check the differential written to drivetrain.ini agrees with the slider setup.ini offers.

    python test_diff.py

WHY. Automation names a differential; AC wants three lock numbers, and the table that maps one
to the other is a modelling choice. The mapping has already failed silently once: the open
differential is `Diff_Standard_Name`, the table asked for an invented `Diff_Open_Name`, and every
unmatched name fell through to a GEARED LSD - so five of fourteen open-diff cars shipped with a
45 per cent power lock, and nothing looked wrong because the fallback was plausible.

All seven names Automation uses are now mapped, so that fallback cannot fire today. What was
left was the fallback itself and a second copy of the lookup:

  * drivetrain.ini still fell back to the geared LSD for an unknown name, and
  * setup.ini did its OWN lookup with no fallback, so for that same name it wrote no slider.

An eighth name from an Automation update would have produced a car with a 45 per cent lock and
no way to take it off. Both files now go through DiffSettingsFor, which falls back to OPEN -
inventing no lock - and drivetrain.ini says when it did.

The checks run BOTH builders on the same car and require them to agree, for every real name and
for one that does not exist.
"""
import io
import os

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources',
                   'acExporter.lua')

#: The seven names seen across real exports, plus the alias kept in case a build uses it.
#: Values are the table's own, restated so a change to the table is a visible, deliberate act.
KNOWN = {
    'Diff_Standard_Name':        (0.00, 0.00, 0),
    'Diff_Open_Name':            (0.00, 0.00, 0),
    'Diff_ViscLSD_Name':         (0.25, 0.15, 20),
    'Diff_GearedLSD_Name':       (0.45, 0.25, 30),
    'Diff_ClutchedLSD_Name':     (0.55, 0.35, 40),
    'Diff_ClutchedRaceLSD_Name': (0.70, 0.50, 60),
    'Diff_ElecLSD_Name':         (0.50, 0.20, 30),
    'Diff_Locker_Name':          (1.00, 1.00, 100),
}

MAKE_CALC = """
function MakeCalc(diffName)
    local results = { MaxRPM = 7000, PeakPower = 200, PeakTorque = 300,
                      IdleSpeed = 900, PeakPowerRPM = 6500, PeakTorqueRPM = 4500,
                      UE4Curves = { RPM = {1000, 7000}, Torque = {200, 300} } }
    local calc = {
        CarInfo = { TrimInfo = {
            Description = "ordinary",
            Results = { GearboxTorqueLimit = 500 },
            EngineInfo = { ModelInfo = { Name = "test", Results = results } },
            Gearbox = { Type = { Name = "Gearbox_Manual6_Name" },
                        DriveType = { DrivenWheels = "REAR" },
                        DiffRatio = 3.9,
                        Differential = { Name = diffName } },
        } },
    }
    local ratios = {3.2, 2.3, 1.8, 1.4, 1.1, 0.9}
    calc.GetRealGearRatios = function() return ratios, 3.9 end
    calc.GetCarParameters = function() return { gearDelay = 0.05, DriveTrainLosses = 0.1 } end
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


def main():
    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    rt.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    rt.execute(io.open(LUA, encoding='utf-8').read())
    rt.execute(MAKE_CALC)
    g = rt.globals()
    bad = 0

    def build(name):
        calc = g.MakeCalc(name)
        drivetrain = g.CACExporter.BuildDrivetrainIni(calc)
        setup, _files = g.CACExporter.BuildSetupIni(calc)
        return drivetrain, ini(drivetrain), ini(setup)

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    print('every name Automation uses: drivetrain.ini and the setup slider agree')
    for name, (power, coast, preload) in KNOWN.items():
        raw, dt, st = build(name)
        got = (float(dt[('DIFFERENTIAL', 'POWER')]), float(dt[('DIFFERENTIAL', 'COAST')]),
               float(dt[('DIFFERENTIAL', 'PRELOAD')]))
        slider = ('REAR_DIFF_POWER', 'MIN') in st
        ok = (abs(got[0] - power) < 1e-9 and abs(got[1] - coast) < 1e-9
              and abs(got[2] - preload) < 1e-9
              and slider == (power > 0)
              and 'NOT RECOGNISED' not in raw)
        check(ok, '%-27s power %.2f coast %.2f preload %3.0f   slider %s'
              % (name, got[0], got[1], got[2], 'yes' if slider else 'no (open)'))

    print()
    print('a name Automation does not use yet')
    for name in ('Diff_SomethingNew_Name', None):
        raw, dt, st = build(name)
        power = float(dt[('DIFFERENTIAL', 'POWER')])
        coast = float(dt[('DIFFERENTIAL', 'COAST')])
        preload = float(dt[('DIFFERENTIAL', 'PRELOAD')])
        label = repr(name)

        #: THE REGRESSION: not the geared LSD's 0.45 again
        check(power != 0.45, '%-27s not the invented 45%% lock (power %.2f)' % (label, power))
        check(power == 0 and coast == 0 and preload == 0,
              '%-27s written as OPEN: %.2f / %.2f / %.0f' % (label, power, coast, preload))
        check('NOT RECOGNISED' in raw, '%-27s drivetrain.ini says it guessed' % label)
        check(('REAR_DIFF_POWER', 'MIN') not in st,
              '%-27s and setup.ini offers no lock slider, which now matches the car' % label)

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
