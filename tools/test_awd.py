"""Check what a four-wheel-drive car gets: the torque split, the centre differential, the sliders.

    python test_awd.py

WHY. Three faults were found together on 2026-09-17, on the only 4x4 exported so far:

  * FRONT_SHARE was invented. The file said the split "is NOT in Automation's data anywhere" and
    wrote a flat 40, while `Gearbox.PowerDistribution` had been in every dump all along - 0 on all
    24 rear-drive cars, 1 on all 4 front-drive ones, 0.45 on the 4x4 that shipped as 40.
  * The centre differential vocabulary was guessed. The table held 4X4, CLUTCH and ADVANCED;
    Automation's Drive Type list is 4x4, Viscous, Helical, On-Demand and Advanced AWD, and the one
    value ever seen in a dump - VISCOUS - fell straight through to the fallback.
  * Nothing could be tuned. The setup sliders moved the REAR differential, which on this car is
    one of three, so the split and the centre lock had no control at all.

What is checked here is the part that can be checked without the game: that the split comes from
Automation's number, that each centre name lands on its own mechanism, that an unknown name still
falls back to the car's own differential rather than to an invented lock, and that drivetrain.ini
and setup.ini describe the same car.
"""
import io
import os

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources',
                   'acExporter.lua')

#: The axle differentials the centre ones borrow from, restated so a change to the table has to
#: be a deliberate act here too. Same numbers as test_diff.py checks on the axle side.
VISCOUS = (0.25, 0.15, 20)
HELICAL = (0.45, 0.25, 30)
CLUTCHED = (0.55, 0.35, 40)
ELECTRIC = (0.50, 0.20, 30)
LOCKER = (1.00, 1.00, 100)

#: Automation's Drive Type list, in the spellings it might plausibly use for each. Only VISCOUS
#: has been read off a real car; the rest are matched on a fragment, which is what these check.
CENTRES = [
    ('4X4', LOCKER), ('4x4', LOCKER), ('LOCKED', LOCKER),
    ('VISCOUS', VISCOUS), ('Viscous AWD', VISCOUS),
    ('HELICAL', HELICAL), ('Helical AWD', HELICAL), ('GEARED', HELICAL),
    ('ONDEMAND', CLUTCHED), ('ON_DEMAND', CLUTCHED), ('On-Demand AWD', CLUTCHED),
    ('CLUTCH', CLUTCHED),
    ('ADVANCED', ELECTRIC), ('Advanced AWD', ELECTRIC), ('ELECTRONIC', ELECTRIC),
]

#: Drive types read out of the users' own .car saves, with what each must come out as. The 4x4
#: is the one that was reported: Automation's DrivenWheels says nothing for it, and the car was
#: exported rear-wheel drive.
DRIVE_TYPES = [
    ('DriveType_FLong4x4_Name', None, 'AWD', LOCKER),
    ('DriveType_FTransAWD_Viscous_Name', None, 'AWD', VISCOUS),
    ('DriveType_FLongAWD_Advanced_Name', None, 'AWD', ELECTRIC),
    ('DriveType_FLongRWD_Name', None, 'RWD', None),
    ('DriveType_FTransFWD_Name', None, 'FWD', None),
    ('DriveType_MLongRWD_Name', None, 'RWD', None),
    ('DriveType_RLongRWD_Name', None, 'RWD', None),
    #: and where Automation DOES name the wheels, that still wins
    ('DriveType_FLongRWD_Name', 'ALL', 'AWD', None),
    ('DriveType_FLong4x4_Name', 'REAR', 'RWD', None),
]

MAKE_CALC = """
function MakeCalc(driven, centreName, powerDistribution, driveName, paramDriven, paramCentre)
    local results = { MaxRPM = 7000, PeakPower = 200, PeakTorque = 300,
                      IdleSpeed = 900, PeakPowerRPM = 6500, PeakTorqueRPM = 4500,
                      UE4Curves = { RPM = {1000, 7000}, Torque = {200, 300} } }
    local calc = {
        CarInfo = { TrimInfo = {
            Description = "ordinary",
            Results = { GearboxTorqueLimit = 500 },
            EngineInfo = { ModelInfo = { Name = "test", Results = results } },
            Gearbox = { Type = { Name = "Gearbox_Manual6_Name" },
                        DriveType = { DrivenWheels = driven, CenterDiff = centreName,
                                      Name = driveName },
                        PowerDistribution = powerDistribution,
                        DiffRatio = 3.9,
                        Differential = { Name = "Diff_ClutchedLSD_Name" } },
        } },
    }
    local ratios = {3.2, 2.3, 1.8, 1.4, 1.1, 0.9}
    calc.GetRealGearRatios = function() return ratios, 3.9 end
    calc.GetCarParameters = function() return { gearDelay = 0.05, DriveTrainLosses = 0.1,
        DrivenWheels = paramDriven, CenterDiff = paramCentre } end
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

    def build(driven='ALL', centre='VISCOUS', distribution=0.45, drive_name=None):
        calc = g.MakeCalc(driven, centre, distribution, drive_name)
        raw = g.CACExporter.BuildDrivetrainIni(calc)
        setup, _files = g.CACExporter.BuildSetupIni(calc)
        return raw, ini(raw), ini(setup)

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    #: THE SHAPES THE GAME ACTUALLY HANDS OVER. The September fix read DriveType.Name, which only
    #: ever existed in this file's stand-in - the Lyft, a locked 4x4, re-exported rear drive on
    #: 2026-10-24 with it in place, and no drive type name appears anywhere in its dump. What the
    #: game does carry is a centre differential: on DriveType (the efficiency code tests
    #: CenterDiff == "4X4") and on GetCarParameters (CenterDiff=VISCOUS, DrivenWheels=ALL printed
    #: off the 180STR). Each of these is built with NO name at all.
    print('a car the game describes without a drive type name')
    for label, args, want, centre in (
            ('locked 4x4: DriveType.CenterDiff 4X4, nothing else',
             (None, '4X4', 0.0, None, None, None), 'AWD', LOCKER),
            ('viscous AWD known only from the car parameters',
             (None, None, 0.45, None, 'ALL', 'VISCOUS'), 'AWD', VISCOUS),
            ('a centre diff only in the car parameters',
             (None, None, 0.45, None, None, 'VISCOUS'), 'AWD', VISCOUS),
            ('rear drive, centre diff NONE',
             (None, 'NONE', 0.0, None, None, 'NONE'), 'RWD', None),
            ('rear drive, the car parameters say REAR',
             (None, None, 0.0, None, 'REAR', None), 'RWD', None),
            #THE LYFT, VERBATIM from its dump of 2026-10-24: DrivenWheels REAR, CenterDiff 4X4,
            #PowerDistribution 0. Automation names the primary axle on a locked 4x4; this case
            #used to expect RWD, which is how the car kept shipping rear drive.
            ('the Lyft as the game hands it over: REAR and a 4X4 centre',
             ('REAR', '4X4', 0.0, None, None, None), 'AWD', LOCKER),
            ('the same on a front-primary layout: FRONT and a 4X4 centre',
             ('FRONT', '4X4', 0.0, None, None, None), 'AWD', LOCKER),
            ('a named axle beside a viscous centre - not seen, so the field still decides',
             ('REAR', 'VISCOUS', 0.45, None, None, None), 'RWD', None)):
        calc = g.MakeCalc(*args)
        raw = g.CACExporter.BuildDrivetrainIni(calc)
        dt = ini(raw)
        got = dt.get(('TRACTION', 'TYPE'))
        ok = got == want
        if ok and centre is not None:
            ok = (float(dt[('AWD', 'CENTRE_DIFF_POWER')]), float(dt[('AWD', 'CENTRE_DIFF_COAST')]),
                  float(dt[('AWD', 'CENTRE_DIFF_PRELOAD')])) == centre
        check(ok, '%-66s -> %s' % (label, got))

    print()
    print('the torque split comes from Automation, not from a guess')
    for distribution, want in ((0.45, 45), (0.2, 20), (0.6, 60)):
        _raw, dt, _st = build(distribution=distribution)
        got = float(dt[('AWD', 'FRONT_SHARE')])
        check(abs(got - want) < 0.5,
              'PowerDistribution %.2f  ->  FRONT_SHARE %.0f (wanted %d)' % (distribution, got, want))

    print()
    print('and where it cannot be, the fallback says which')
    for distribution, centre, want in ((None, 'VISCOUS', 40), (0.0, 'VISCOUS', 40),
                                       (1.0, 'VISCOUS', 40), (None, '4X4', 50)):
        raw, dt, _st = build(centre=centre, distribution=distribution)
        got = float(dt[('AWD', 'FRONT_SHARE')])
        check(abs(got - want) < 0.5 and 'not given by this car' in raw,
              '%-8s %-7s  ->  FRONT_SHARE %.0f (wanted %d), and the file says it defaulted'
              % (repr(distribution), centre, got, want))

    print()
    print('every centre differential Automation offers, however it is spelled')
    for name, (power, coast, preload) in CENTRES:
        raw, dt, _st = build(centre=name)
        got = (float(dt[('AWD', 'CENTRE_DIFF_POWER')]), float(dt[('AWD', 'CENTRE_DIFF_COAST')]),
               float(dt[('AWD', 'CENTRE_DIFF_PRELOAD')]))
        ok = (abs(got[0] - power) < 1e-9 and abs(got[1] - coast) < 1e-9
              and abs(got[2] - preload) < 1e-9 and 'not a name this exporter knows' not in raw)
        check(ok, '%-16s -> %.2f / %.2f / %3.0f' % (name, got[0], got[1], got[2]))

    print()
    print('a centre differential this exporter has never heard of')
    for name in ('SOMETHING_NEW', None, 'NONE'):
        raw, dt, _st = build(centre=name)
        centre = (float(dt[('AWD', 'CENTRE_DIFF_POWER')]), float(dt[('AWD', 'CENTRE_DIFF_COAST')]),
                  float(dt[('AWD', 'CENTRE_DIFF_PRELOAD')]))
        own = (float(dt[('AWD', 'REAR_DIFF_POWER')]), float(dt[('AWD', 'REAR_DIFF_COAST')]),
               float(dt[('AWD', 'REAR_DIFF_PRELOAD')]))
        check(centre == own and 'not a name this exporter knows' in raw,
              "%-14s -> the car's own differential %.2f / %.2f / %3.0f, and the file says so"
              % (repr(name), centre[0], centre[1], centre[2]))

    print()
    print('the front and rear differentials are the car\'s own, on every 4x4')
    _raw, dt, _st = build()
    check(float(dt[('AWD', 'FRONT_DIFF_POWER')]) == CLUTCHED[0]
          and float(dt[('AWD', 'REAR_DIFF_POWER')]) == CLUTCHED[0],
          'both axles carry the clutched LSD this car was built with (%.2f)' % CLUTCHED[0])

    print()
    print('setup.ini can move the two things that only a 4x4 has')
    _raw, dt, st = build()
    share = float(dt[('AWD', 'FRONT_SHARE')])
    preload = float(dt[('AWD', 'CENTRE_DIFF_PRELOAD')])

    for key, value, label in (('AWD_FRONT_TORQUE_DISTRIBUTION', share, 'the torque split'),
                              ('CENTER_DIFF_PRELOAD', preload, 'the centre preload')):
        low = st.get((key, 'MIN'))
        high = st.get((key, 'MAX'))
        ok = low is not None and float(low) <= value <= float(high)
        check(ok, '%-30s %s..%s brackets the car\'s own %.0f  (%s)'
              % (key, low, high, value, label))

    check(float(st[('AWD_FRONT_TORQUE_DISTRIBUTION', 'MIN')]) >= 0
          and float(st[('AWD_FRONT_TORQUE_DISTRIBUTION', 'MAX')]) <= 100,
          'the split slider stays inside 0..100, which is all AC will accept')
    check(float(st[('CENTER_DIFF_PRELOAD', 'MIN')]) >= 0,
          'the preload slider never offers a negative preload')

    print()
    print("the drive type's own name answers where Automation's DrivenWheels does not")
    for name, driven, want_traction, want_centre in DRIVE_TYPES:
        raw, dt, _st = build(driven=driven, centre=None, distribution=None, drive_name=name)
        got = dt[('TRACTION', 'TYPE')]
        ok = got == want_traction
        detail = ''
        if want_centre is not None:
            centre = (float(dt[('AWD', 'CENTRE_DIFF_POWER')]),
                      float(dt[('AWD', 'CENTRE_DIFF_COAST')]),
                      float(dt[('AWD', 'CENTRE_DIFF_PRELOAD')]))
            ok = ok and centre == want_centre
            detail = '  centre %.2f / %.2f / %3.0f' % centre
        check(ok, '%-34s %-6s -> %-3s%s'
              % (name, 'says ' + driven if driven else 'silent', got, detail))

    print()
    print('and a two-wheel-drive car gets neither')
    for driven in ('REAR', 'FRONT'):
        _raw, dt, st = build(driven=driven, centre='NONE', distribution=0.0)
        check(('AWD', 'FRONT_SHARE') not in dt
              and ('AWD_FRONT_TORQUE_DISTRIBUTION', 'MIN') not in st
              and ('CENTER_DIFF_PRELOAD', 'MIN') not in st,
              '%-5s drive: no [AWD] block and no 4x4 sliders' % driven)

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
