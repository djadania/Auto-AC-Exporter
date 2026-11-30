"""Check the electric-car conversion without exporting a car.

    python test_electric.py

WHY. Automation has no electric car. It models a combustion engine and says nothing about
motors, batteries or drive units - five full API dumps contain not one such field. What it has
instead is a marker in the free-text description, `!ev!`, which is the convention Automation's
OWN BeamNG exporter reads. So an electric car arrives here as an ordinary petrol car wearing a
label, and the exporter has to do the conversion itself.

That makes two things worth checking, and neither needs the game:

  the detection   a marker inside a longer description, in either case, and no false positive
  the arithmetic  peak power preserved, and TOP SPEED preserved across the drop to one gear

Peak power is the number the user chose and can see on the Automation screen, so a car that
exports weaker or stronger than that is wrong in the most visible way possible. Top speed is
the one that would be missed: a motor revs about half again as high as the engine it replaces,
so keeping any of Automation's ratios silently changes how fast the car goes.
"""
import io
import os
import sys

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources',
                   'acExporter.lua')

#: kW = Nm x rpm / 9549. Automation reports PeakPower in KILOWATTS - 432.1 on a car whose own
#: ui_car.json says 580 bhp. The BeamNG exporter does this in horsepower with the constant 7127;
#: borrowing that would make every electric car 34% too powerful.
NM_RPM_PER_KW = 9549.0

#: Off the real dump for "Djadania AVG GR3 GT3 Special".
REDLINE = 10400.0
PEAK_KW = 432.14499012169
RATIOS = [3.2, 2.31, 1.82, 1.48, 1.21, 1.0, 0.86]
FINAL = 3.9

#: The stub reports no drivetrain figures, so DrivetrainEfficiency falls back to this.
FALLBACK_EFFICIENCY = 0.88

MAKE_CALC = """
function MakeCalc(desc, redline, kw, final, ratios)
    local results = { MaxRPM = redline, PeakPower = kw, PeakTorque = 484.6,
                      IdleSpeed = 1200, PeakPowerRPM = 9900, PeakTorqueRPM = 6300,
                      UE4Curves = { RPM = {1000, redline}, Torque = {300, 400} } }
    local calc = {
        CarInfo = { TrimInfo = {
            Description = desc,
            Results = { GearboxTorqueLimit = 500 },
            EngineInfo = { ModelInfo = { Name = "test", Results = results } },
            Gearbox = { Type = { Name = "Gearbox_Manual6_Name" },
                        DriveType = { DrivenWheels = "REAR" },
                        DiffRatio = final,
                        Differential = { Name = "Diff_GearedLSD_Name" } },
        } },
    }
    calc.GetRealGearRatios = function() return ratios, final end
    calc.GetCarParameters = function() return { gearDelay = 0.05, DriveTrainLosses = 0.1 } end
    return calc
end
"""


def load():
    runtime = lupa.LuaRuntime(unpack_returned_tuples=True)
    runtime.execute('CACExporter = CACExporter or {}\n'
                    'AutomationExport = AutomationExport or {}')
    runtime.execute(io.open(LUA, encoding='utf-8').read())
    runtime.execute(MAKE_CALC)
    return runtime


def calculator(runtime, description):
    """Shaped like the real one: everything hangs off CarCalculator, which is a PARAMETER.

    Never a global. The DRS detector was written reading a bare `TrimInfo` and returned false
    on every car in the game, and the test that passed it had defined `TrimInfo` as a global.
    A stub that supplies what the real caller does not is not a test of the caller.
    """
    return runtime.globals().MakeCalc(description, REDLINE, PEAK_KW, FINAL,
                                      runtime.table(*RATIOS))


def parse_lut(text):
    pairs = []

    for line in (text or '').replace('\r', '').split('\n'):
        if '|' in line:
            left, right = line.split('|')
            pairs.append((float(left), float(right)))

    return pairs


def key(text, name):
    for line in (text or '').replace('\r', '').split('\n'):
        if line.strip().startswith(name + '='):
            return line.strip().split('=', 1)[1].split(';')[0].strip()

    return None


def check_detection(runtime):
    print('detection')
    globals_ = runtime.globals()
    bad = 0

    #: Both markers make the same electric car; only the gearing differs. `!ev2!` must NOT
    #: register as `!ev!` and vice versa - they are disjoint strings and the code relies on it.
    cases = [
        ('!ev!', True, 'beamng'),
        ('A fast one. !ev! Rear drive.', True, 'beamng'),
        ('!EV!', True, 'beamng'),
        ('~prop:82,steering,-0.0,1.0~ !ev!', True, 'beamng'),
        ('!ev2!', True, 'twospeed'),
        ('!EV2!', True, 'twospeed'),
        ('~prop:82,steering~ !ev2! !police!', True, 'twospeed'),
        ('~prop:82,steering,-0.0,1.0~', False, None),
        ('powers only the rear wheel', False, None),
        ('!ev22!', False, None),
        ('ev!', False, None),
        ('', False, None),
        (None, False, None),
    ]

    for description, want, want_mode in cases:
        calc = calculator(runtime, description)
        got = bool(globals_.CarIsElectric(calc))
        mode = globals_.ElectricGearingMode(calc)
        mode = str(mode) if mode is not None else None
        ok = got == want and mode == want_mode
        bad += not ok
        print('  %-4s %-42s -> %-5s %s'
              % ('ok' if ok else 'FAIL', repr(description)[:40], got, mode))

    got = bool(globals_.CarIsElectric(None))
    bad += got is not False
    print('  %-4s %-42s -> %s' % ('ok' if got is False else 'FAIL', 'nil CarCalculator', got))

    return bad


def check_motor(runtime):
    print('\nmotor, against a %.0f kW / %.0f rpm engine' % (PEAK_KW, REDLINE))
    bad = 0

    engine, lut, _efficiency, turbo, coast = runtime.globals().CACExporter.BuildEngineIni(
        calculator(runtime, 'a racer !ev!'))

    pairs = parse_lut(lut)
    peak_kw = max(torque * rpm / NM_RPM_PER_KW for rpm, torque in pairs)
    peak_rpm = max(pairs, key=lambda pair: pair[0] * pair[1])[0]
    max_torque = max(torque for _rpm, torque in pairs)
    limiter = float(key(engine, 'LIMITER'))

    print('  curve: %d points, ceiling %.0f rpm, peak torque %.0f Nm'
          % (len(pairs), pairs[-1][0], max_torque))
    print('  peak power %.1f kW at %.0f rpm  (engine made %.1f kW)'
          % (peak_kw, peak_rpm, PEAK_KW))
    print('  LIMITER=%.0f   %s   coast: %s' % (limiter, turbo, coast))

    #: power.lut carries torque AT THE WHEELS, so it is the crank figure less the drivetrain.
    #: Skipping this gave the car ~10% of free power and put its top speed 8 km/h over the
    #: figure on its own car page - Automation's number already assumes the losses.
    expected = PEAK_KW * FALLBACK_EFFICIENCY

    if abs(peak_kw - expected) / expected > 0.01:
        print('  FAIL: wheel power %.1f kW, expected %.1f (crank %.1f x %.2f)'
              % (peak_kw, expected, PEAK_KW, FALLBACK_EFFICIENCY))
        bad += 1

    if peak_kw > PEAK_KW * 0.99:
        print('  FAIL: the motor curve was not reduced by the drivetrain at all')
        bad += 1

    if abs(limiter - pairs[-1][0]) > 1:
        print('  FAIL: the limiter is not at the end of the curve')
        bad += 1

    #: [DAMAGE] legitimately mentions turbo keys; a [TURBO_0] SECTION would be the fault.
    if '[TURBO' in (engine or '').upper():
        print('  FAIL: a motor was given a turbo section')
        bad += 1

    #: Torque must never rise again as it falls away - a bump would be a curve error.
    tail = [torque for rpm, torque in pairs if rpm > 0.5 * limiter]

    if any(tail[i + 1] > tail[i] + 0.01 for i in range(len(tail) - 1)):
        print('  FAIL: torque rises again above half revs')
        bad += 1

    return bad, limiter, max_torque, engine


def check_gearbox(runtime, limiter, max_torque):
    print('\ngearbox')
    bad = 0

    petrol = runtime.globals().CACExporter.BuildDrivetrainIni(calculator(runtime, 'ordinary'))
    #: `!ev2!` is the two-speed; `!ev!` is the same tall gear on its own.
    electric = runtime.globals().CACExporter.BuildDrivetrainIni(calculator(runtime, 'quick !ev2!'))
    single = runtime.globals().CACExporter.BuildDrivetrainIni(calculator(runtime, 'quick !ev!'))

    petrol_count = int(key(petrol, 'COUNT'))
    electric_count = int(key(electric, 'COUNT'))
    #: The TALL gear is the one that sets top speed - first is the launch gear.
    electric_gear = float(key(electric, 'GEAR_%d' % electric_count))
    electric_short = float(key(electric, 'GEAR_1'))
    electric_final = float(key(electric, 'FINAL'))
    petrol_final = float(key(petrol, 'FINAL'))
    clutch = float(key(electric, 'MAX_TORQUE'))

    #: Road speed per rev is 1 / (gear x final). The same number means the same top speed.
    petrol_top = REDLINE / (RATIOS[-1] * petrol_final)
    electric_top = limiter / (electric_gear * electric_final)

    print('  petrol   %d gears, top %.4f x %.3f final, redline %.0f'
          % (petrol_count, RATIOS[-1], petrol_final, REDLINE))
    print('  electric %d gears, tall %.4f x %.3f final, ceiling %.0f'
          % (electric_count, electric_gear, electric_final, limiter))
    print('  top speed index: petrol %.1f, electric %.1f' % (petrol_top, electric_top))
    print('  clutch MAX_TORQUE=%.0f against %.0f Nm peak' % (clutch, max_torque))

    #: `!ev2!` is two: one gear cannot both launch and reach the top end once peak power and
    #: top speed are fixed. See the drivetrain writer for why raising the ceiling does not help.
    if electric_count != 2:
        print('  FAIL: !ev2! got %d gears, expected 2' % electric_count)
        bad += 1

    #: `!ev!` is ONE, which is what an electric car has - and it must be the SAME tall gear, so
    #: the two markers only ever differ by the presence of the launch gear.
    single_count = int(key(single, 'COUNT'))
    single_gear = float(key(single, 'GEAR_1'))
    single_final = float(key(single, 'FINAL'))
    single_top = limiter / (single_gear * single_final)

    print('  single   %d gear,  %.4f x %.3f final, top speed index %.1f'
          % (single_count, single_gear, single_final, single_top))

    if single_count != 1:
        print('  FAIL: !ev! got %d gears, expected 1' % single_count)
        bad += 1

    if abs(single_gear - electric_gear) > 0.0001:
        print('  FAIL: !ev! gear %.4f is not !ev2!\'s tall gear %.4f'
              % (single_gear, electric_gear))
        bad += 1

    if abs(single_top - petrol_top) / petrol_top > 0.005:
        print('  FAIL: !ev! moved top speed by %.2f%%'
              % (abs(single_top - petrol_top) / petrol_top * 100))
        bad += 1

    #: Reverse on a single-gear EV is the motor turning the other way, so it is the same ratio.
    if abs(abs(float(key(single, 'GEAR_R'))) - single_gear) > 0.0001:
        print('  FAIL: !ev! reverse %.4f is not the drive gear' % float(key(single, 'GEAR_R')))
        bad += 1

    #: The 7.45 BeamNG forces onto an EV does not survive the collapse to one gear - it was
    #: measured to swing top speed between 0.89x and 1.29x across the fleet. The car's own
    #: final drive is what holds.
    if abs(single_final - petrol_final) > 0.0001:
        print('  FAIL: !ev! changed the final drive to %.4f' % single_final)
        bad += 1

    step = electric_short / electric_gear
    print('  launch gear %.4f is %.2fx first-to-second' % (electric_short, step))

    if abs(step - 1.7) > 0.01:
        print('  FAIL: the gear step is %.3f, expected 1.7' % step)
        bad += 1

    #: A shift that halves the motor's speed needs longer than a gearbox change.
    if float(key(electric, 'CHANGE_DN_TIME')) <= float(key(electric, 'CHANGE_UP_TIME')):
        print('  FAIL: the downshift is not the slower of the two')
        bad += 1

    #: The shift points have to follow the MOTOR, not the engine Automation modelled.
    up = float(key(electric, 'UP'))

    if abs(up - limiter * 0.97) > 1:
        print('  FAIL: upshift at %.0f, not just under the motor ceiling %.0f' % (up, limiter))
        bad += 1

    if abs(electric_top - petrol_top) / petrol_top > 0.005:
        print('  FAIL: top speed moved by %.2f%%'
              % (abs(electric_top - petrol_top) / petrol_top * 100))
        bad += 1

    if clutch < max_torque:
        print('  FAIL: the clutch cannot hold the motor')
        bad += 1

    if petrol_count != len(RATIOS):
        print('  FAIL: the ordinary car was disturbed (%d gears)' % petrol_count)
        bad += 1

    #: NO CLUTCH. AC gives every car one, so the closest true statement is a clutch the driver
    #: never touches. Getting this wrong is what made the two-speed undriveable: with the clutch
    #: left to the driver, a 2:1 shift slammed the driven axle - spin up, lock down.
    print('  clutch: FORCED_ON=%s  MIN_RPM=%s  MAX_RPM=%s  SUPPORTS_SHIFTER=%s'
          % (key(electric, 'FORCED_ON'), key(electric, 'MIN_RPM'),
             key(electric, 'MAX_RPM'), key(electric, 'SUPPORTS_SHIFTER')))

    if key(electric, 'SUPPORTS_SHIFTER') != '0':
        print('  FAIL: an electric car was given an H-pattern shifter')
        bad += 1

    if key(electric, 'FORCED_ON') != '1':
        print('  FAIL: the driver was left a clutch to operate')
        bad += 1

    if float(key(electric, 'MIN_RPM')) > 50 or float(key(electric, 'MAX_RPM')) > 200:
        print('  FAIL: the clutch engages over an engine-sized rpm band')
        bad += 1

    if clutch < max_torque * 3 - 1:
        print('  FAIL: a clutch the driver cannot operate could still slip')
        bad += 1

    #: EVERY POINT_ IS A TIME IN MILLISECONDS. We wrote 0.2 / 0.5 / 0.3 for years, so the
    #: clutch slammed and the autoblip never fired - on every car, not just electric ones. It
    #: only became visible behind a 1.7 gear step, as two locked-wheel stripes in a photograph.
    #: Not one of 112 measured cars is below 1.
    for source, label in ((electric, 'electric'), (petrol, 'petrol')):
        for line in (source or '').split(chr(10)):
            line = line.replace(chr(13), '').strip()

            if line.startswith('POINT_'):
                value = float(line.split('=', 1)[1].split(';')[0])

                if 0 < value < 1:
                    print('  FAIL: %s has %s - a fraction where AC wants milliseconds'
                          % (label, line))
                    bad += 1

    #: The ordinary car must keep its clutch.
    if key(petrol, 'FORCED_ON') != '0':
        print('  FAIL: the petrol car lost its clutch')
        bad += 1

    return bad


def check_shift_jolt(runtime, limiter, engine):
    """The shift must not ask the tyre for more than it has.

    Every gear change alters the motor's speed by the gear step in one movement, and something
    supplies that change: on an upshift the motor is slowed and dumps its energy into the
    drivetrain, on a downshift the WHEELS drag it up. Both land at the contact patch as
    I x alpha x gear x final / radius.

    This is not a theoretical concern. At the inertia copied from AC's own electric car the
    figure was 1.79 g going up and 1.97 g coming down, against a tyre that holds about 1.0-1.3 -
    so the shift did not slip a little, it locked or spun outright. It was diagnosed from a
    PHOTOGRAPH of the marks on the road, and this exists so the next one is caught here instead.
    """
    print('\nshift jolt at the contact patch')
    bad = 0

    electric = runtime.globals().CACExporter.BuildDrivetrainIni(
        calculator(runtime, 'quick !ev2!'))

    count = int(key(electric, 'COUNT'))
    tall = float(key(electric, 'GEAR_%d' % count))
    short = float(key(electric, 'GEAR_1'))
    final = float(key(electric, 'FINAL'))
    inertia = float(key(engine, 'INERTIA'))
    up_ms = float(key(electric, 'CHANGE_UP_TIME'))
    dn_ms = float(key(electric, 'CHANGE_DN_TIME'))

    #: A representative car for the sum - the point is the order of magnitude, and a lighter or
    #: smaller-wheeled car only makes it worse, so this is the forgiving end.
    radius, mass = 0.3075, 1300.0
    step = short / tall

    rpm_before = limiter * 0.97
    d_omega = (rpm_before - rpm_before / step) * 2 * 3.14159265 / 60

    for label, ms, gear in (('upshift', up_ms, tall), ('downshift', dn_ms, short)):
        torque = inertia * (d_omega / (ms / 1000.0))
        force = torque * gear * final / radius
        g_force = force / mass / 9.81

        print('  %-10s %6.0f ms  %6.1f Nm at the motor  ->  %.2f g at the tyre'
              % (label, ms, torque, g_force))

        #: Well under a tyre's ~1.0-1.3 g, since the shift is not the only thing asking.
        if g_force > 0.6:
            print('  FAIL: the %s asks the tyre for %.2f g and will mark the road'
                  % (label, g_force))
            bad += 1

    return bad


def main():
    runtime = load()

    bad = check_detection(runtime)
    motor_bad, limiter, max_torque, engine = check_motor(runtime)
    bad += motor_bad
    bad += check_gearbox(runtime, limiter, max_torque)
    bad += check_shift_jolt(runtime, limiter, engine)

    print('\n%s' % ('FAILED %d check(s)' % bad if bad else 'all checks passed'))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
