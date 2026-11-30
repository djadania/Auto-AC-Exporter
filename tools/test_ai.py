"""Check ai.ini against the player's auto-shifter and against the library's own conventions.

    python test_ai.py

WHY. ai.ini was written by its own rules while drivetrain.ini wrote the player's, and they had
drifted three ways, all confirmed in exported files on 2026-09-16:

  * AERO_HINT was 0 or 1 on a downforce threshold, treated as "does this car have aero". Across
    the 104 library cars that write it, 83 use exactly 1.0 - winged or not - and only 2 use 0.
    It is a multiplier. 14 of our 35 cars were telling the AI to ignore their downforce.
  * GAS_CUTOFF_TIME was 0.30 s for the AI on every manual, against the player's 0.19 s, which
    is the median of the 94 mods that set it.
  * An electric car's AI shifted at the petrol engine's peak. The RaceBweb EV's motor revs to
    14286 and the auto-shifter changes up at 13857; the AI changed up at 9800.

The fix shares one definition of each between the two files. So the checks here run BOTH
builders on the SAME car and require them to agree, rather than checking either against a
number written into this file - which is how the drift went unnoticed in the first place.

ALSO PINNED, because it looked wrong and is not: DOWN=80. In VERSION=4 it is a percentage of
the upshift point. All 42 VERSION=4 cars in the library write between 60 and 90; none writes
an rpm. Had it been an rpm, the AI would never have come down a gear.
"""
import io
import os

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources',
                   'acExporter.lua')

#: Off the real dump for "Djadania AVG GR3 GT3 Special", as test_electric.py uses.
REDLINE = 10400.0
PEAK_KW = 432.14499012169
PEAK_POWER_RPM = 9900.0
RATIOS = [3.2, 2.31, 1.82, 1.48, 1.21, 1.0, 0.86]
FINAL = 3.9

MAKE_CALC = """
function MakeCalc(desc, gearboxName, redline, kw, final, ratios)
    local results = { MaxRPM = redline, PeakPower = kw, PeakTorque = 484.6,
                      IdleSpeed = 1200, PeakPowerRPM = %(peak)s, PeakTorqueRPM = 6300,
                      UE4Curves = { RPM = {1000, redline}, Torque = {300, 400} } }
    local calc = {
        CarInfo = { TrimInfo = {
            Description = desc,
            Results = { GearboxTorqueLimit = 500, FrontDownForce = 0, RearDownForce = 0 },
            EngineInfo = { ModelInfo = { Name = "test", Results = results } },
            Gearbox = { Type = { Name = gearboxName },
                        DriveType = { DrivenWheels = "REAR" },
                        DiffRatio = final,
                        Differential = { Name = "Diff_GearedLSD_Name" } },
        } },
    }
    calc.GetRealGearRatios = function() return ratios, final end
    calc.GetCarParameters = function() return { gearDelay = 0.05, DriveTrainLosses = 0.1 } end
    calc.GetFrontTyreParameters = function() return { u_xf = 1.1 } end
    return calc
end
""" % {'peak': PEAK_POWER_RPM}


def load():
    runtime = lupa.LuaRuntime(unpack_returned_tuples=True)
    runtime.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    runtime.execute(io.open(LUA, encoding='utf-8').read())
    runtime.execute(MAKE_CALC)
    return runtime


def ini(text):
    """Section-aware: ai.ini and drivetrain.ini both use UP and GAS_CUTOFF_TIME."""
    out, section = {}, None
    for line in (text or '').replace('\r', '').split('\n'):
        line = line.split(';')[0].strip()
        if line.startswith('['):
            section = line.strip('[]').upper()
        elif '=' in line and section:
            k, v = line.split('=', 1)
            out[(section, k.strip().upper())] = v.strip()
    return out


def build(runtime, description, gearbox, ratios=None):
    calc = runtime.globals().MakeCalc(description, gearbox, REDLINE, PEAK_KW, FINAL,
                                      runtime.table(*(ratios or RATIOS)))
    g = runtime.globals().CACExporter
    return ini(g.BuildAiIni(calc)), ini(g.BuildDrivetrainIni(calc))


def main():
    runtime = load()
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    #: ------------------------------------------------------------------ the cutoff
    print('the AI changes gear with the same throttle cut as the player\'s auto-shifter')
    for label, gearbox, want, ratios in (
            ('manual', 'Gearbox_Manual6_Name', 0.19, None),
            ('sequential', 'Gearbox_Sequential6_Name', 0.19, None),
            ('dual clutch', 'Gearbox_DblClutch7_Name', 0.19, None),
            ('automatic', 'Gearbox_Automatic6_Name', 0.30, None),
            ('CVT', 'Gearbox_CVT_Name', 0.03, [3.2, 0.5]),
            ('CVT by its other name', 'Gearbox_Continuous_Name', 0.03, [3.2, 0.5])):
        ai, dt = build(runtime, 'ordinary', gearbox, ratios)
        a = float(ai.get(('GEARS', 'GAS_CUTOFF_TIME'), 'nan'))
        d = float(dt.get(('AUTO_SHIFTER', 'GAS_CUTOFF_TIME'), 'nan'))
        check(a == d == want,
              '%-22s ai %.2f  drivetrain %.2f  expected %.2f' % (label, a, d, want))

    #: ------------------------------------------------------------------ aero
    print()
    print('AERO_HINT is a multiplier: 1.0 on every car, as 83 of 104 library cars write it')
    for label, desc, gearbox in (('petrol, no downforce', 'ordinary', 'Gearbox_Manual6_Name'),
                                 ('electric', 'quick !ev2!', 'Gearbox_Manual6_Name')):
        ai, _ = build(runtime, desc, gearbox)
        hint = ai.get(('PHYSICS_HINTS', 'AERO_HINT'))
        check(hint == '1.0', '%-22s AERO_HINT=%s' % (label, hint))

    #: ------------------------------------------------------------------ petrol shift points
    print()
    print('a petrol car keeps its own shift rule, and DOWN stays a percentage')
    ai, _ = build(runtime, 'ordinary', 'Gearbox_Manual6_Name')
    up = float(ai[('GEARS', 'UP')])
    expect_up = min(PEAK_POWER_RPM * 1.04, REDLINE * 0.98)
    check(abs(up - expect_up) < 1.0, 'UP %.0f (peak power x 1.04, capped at 98%% of %.0f)'
          % (up, REDLINE))
    check(ai[('GEARS', 'DOWN')] == '80', 'DOWN=%s, a percentage in VERSION=%s'
          % (ai[('GEARS', 'DOWN')], ai.get(('HEADER', 'VERSION'))))

    #: ------------------------------------------------------------------ electric
    print()
    print('an electric two-speed shifts on its MOTOR, exactly like the auto-shifter')
    ai, dt = build(runtime, 'quick !ev2!', 'Gearbox_Manual6_Name')

    ai_up = float(ai[('GEARS', 'UP')])
    ai_down_pct = float(ai[('GEARS', 'DOWN')])
    dt_up = float(dt[('AUTO_SHIFTER', 'UP')])
    dt_down = float(dt[('AUTO_SHIFTER', 'DOWN')])
    limiter = dt_up / 0.97

    check(abs(ai_up - dt_up) < 1.0, 'UP: ai %.0f, auto-shifter %.0f' % (ai_up, dt_up))

    #: THE REGRESSION ITSELF: the engine's number must not come back
    engine_up = min(PEAK_POWER_RPM * 1.04, REDLINE * 0.98)
    check(abs(ai_up - engine_up) > 500,
          'not the petrol engine\'s %.0f any more (motor ceiling about %.0f)' % (engine_up, limiter))

    #: DOWN is a percentage of UP, so compare what it means in rpm, to within rounding
    ai_down_rpm = ai_up * ai_down_pct / 100.0
    check(abs(ai_down_rpm - dt_down) <= ai_up * 0.006,
          'DOWN: ai %.0f%% of UP = %.0f rpm, auto-shifter %.0f rpm' % (ai_down_pct, ai_down_rpm, dt_down))

    #: AND IT MUST NOT HUNT, measured off the gears the drivetrain actually wrote
    g1 = float(dt[('GEARS', 'GEAR_1')])
    g2 = float(dt[('GEARS', 'GEAR_2')])
    step = g1 / g2
    lands_after_up = ai_up / step
    lands_after_down = ai_down_rpm * step
    check(lands_after_up > ai_down_rpm,
          'after an upshift the motor lands at %.0f, above the %.0f downshift (step %.2f)'
          % (lands_after_up, ai_down_rpm, step))
    check(lands_after_down < ai_up and lands_after_down < limiter,
          'after a downshift it lands at %.0f, under the upshift and the ceiling'
          % lands_after_down)

    #: the old fixed 80% on a 1.7 step is what over-revved, stated directly
    check(ai_up * 0.80 * step > limiter,
          '(the old DOWN=80 would have landed first gear at %.0f%% of the ceiling)'
          % (100.0 * ai_up * 0.80 * step / limiter))

    #: ------------------------------------------------------------------ single gear
    print()
    print('a single-gear electric car still gets a sane file')
    ai, dt = build(runtime, 'quick !ev!', 'Gearbox_Manual6_Name')
    check(('GEARS', 'UP') in ai and float(ai[('GEARS', 'UP')]) > 0,
          'UP %s written, gears in drivetrain.ini: %s' % (ai.get(('GEARS', 'UP')),
                                                          dt.get(('GEARS', 'COUNT'))))

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
