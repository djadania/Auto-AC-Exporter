"""Check the active-aero conversion without exporting a car.

    python test_activeaero.py

WHY. Automation does not hand over one aerodynamic state, it hands over four, and which one you
ask for changes the answer. `GetTotalEffectiveArea(mode)` returned these on the GR3 GT3 Special,
the one car here with an active wing fitted:

    ACCELERATION  0.7469      CORNERING  1.2704
    ECONOMY       1.0371      BRAKING    2.7783

The exporter used to write ACCELERATION - the LOWEST of the four - as the car's only drag figure,
so a car with an air brake was permanently in its low-drag state while carrying its full
downforce. Every number in here is off a real dump, and the control matters as much as the
subject: the Yugi returns 0.479776 for all four modes and for a nonsense mode name, so a car with
a fixed wing must come out of this byte-for-byte unchanged.

The two numbers that would be missed if this were not checked:

  the control car   a fixed-wing car must take the old path - no luts, no controllers, same CdA
  the resting state an active car must be written at ECONOMY, not at either extreme, because the
                    controllers move it to the extremes from there
"""
import io
import os

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources',
                   'acExporter.lua')

#: Off the real dump for "Djadania AVG GR3 GT3 Special", 2026-09-11.
GR3 = {
    'name': 'GR3 (active wing)',
    'active': True,
    'areas': {'ACCELERATION': 0.746892, 'ECONOMY': 1.037126,
              'CORNERING': 1.270436, 'BRAKING': 2.778252},
    #: y forward, z up, in centimetres - two front devices and four rear ones.
    'wings': [
        (193.019, 2.379), (185.163, 9.312), (-180.459, 35.350),
        (-195.844, 77.154), (-182.428, 65.775), (-193.766, 116.687),
    ],
    'wingAreas': {'WingsAcceleration': [0.20588] * 6,
                  'WingsEconomy': [0.43082, 0.43082, 0.47543, 0.47543, 0.47543, 0.47543],
                  'WingsBraking': [0.60500] * 6},
    #: Lips are a SINGLE table - they do not move. Five sit forward of centre, one behind.
    'lips': [(214.352, 0.14360645606997), (212.501, 0.14360645606997),
             (0.034, 0.14360645606997), (-197.238, 0.15847507037188),
             (182.424, 0.14360645606997), (182.424, 0.14360645606997)],
    #: AccelerationDetails.Acceleration, (Speed km/h, DownForce kg) - a clean parabola.
    'curve': [(26.950718038414, 7.3875169696537), (55.268452774291, 31.226915927217),
              (85.136963868694, 74.222616216011), (113.22969656894, 131.38443418987),
              (144.15889974654, 212.10955641285), (176.08968022364, 317.2690848843),
              (205.83321283526, 434.11707140193), (235.73802514108, 569.9181686362),
              (263.77897183814, 714.04233211859)],
    'front': 265.842, 'rear': 434.552,
}

#: Off the real dump for "Djadania Bweb Yugi Oh Gauge Test", the control.
YUGI = {
    'name': 'Yugi (fixed wing)',
    'active': False,
    'areas': {'ACCELERATION': 0.479776, 'ECONOMY': 0.479776,
              'CORNERING': 0.479776, 'BRAKING': 0.479776},
    'wings': [(-151.508, 53.703), (-152.748, 53.711)],
    'wingAreas': {'WingsAcceleration': [0.29110630] * 2,
                  'WingsEconomy': [0.29110630] * 2,
                  'WingsBraking': [0.29110630] * 2},
    'lips': [],
    'curve': [],
    'front': 10.162, 'rear': 78.739,
}

MAKE_CALC = """
function MakeCalc(activeName, areas, wingTables, frontDF, rearDF, lips, speed, force)
    local calc = {
        CarInfo = { TrimInfo = {
            ActiveWing = { Name = activeName },
            Results = { FrontDownForce = frontDF, RearDownForce = rearDF },
        } },
        AccelerationDetails = { Acceleration = { Speed = speed, DownForce = force } },
    }

    --Automation falls back to ECONOMY for a mode name it does not know. Reproduced here because
    --a reader that spells a mode wrong must fail the same way in the harness as in the game.
    calc.GetTotalEffectiveArea = function(self, mode)
        return areas[mode] or areas.ECONOMY
    end

    calc.GetCarParameters = function()
        return { BodyCd = 0.3, length = 2.6, Lips = lips,
                 WingsAcceleration = wingTables.WingsAcceleration,
                 WingsEconomy = wingTables.WingsEconomy,
                 WingsBraking = wingTables.WingsBraking }
    end

    calc.CalculateDynamicCG = function() return { l_f = 1.3, l_r = 1.3 } end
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


def calculator(runtime, car):
    areas = runtime.table_from(car['areas'])

    tables = {}
    for name, values in car['wingAreas'].items():
        entries = [runtime.table_from({'y': y, 'z': z, 'Area': a})
                   for (y, z), a in zip(car['wings'], values)]
        tables[name] = runtime.table(*entries)

    lips = runtime.table(*[runtime.table_from({'y': y, 'z': 0.0, 'Area': a})
                          for y, a in car['lips']])
    speed = runtime.table(*[v for v, _ in car['curve']])
    force = runtime.table(*[f for _, f in car['curve']])

    return runtime.globals().MakeCalc(
        'ActiveAero_Wing_Name' if car['active'] else 'ActiveAero_None_Name',
        areas, runtime.table_from(tables), car['front'], car['rear'],
        lips, speed, force)


def key(text, name, section=None):
    """First value of `name`, optionally only inside `[section]`."""
    inside = section is None

    for line in (text or '').replace('\r', '').split('\n'):
        line = line.strip()

        if line.startswith('['):
            inside = section is not None and line == '[%s]' % section
        elif inside and line.startswith(name + '='):
            return line.split('=', 1)[1].split(';')[0].strip()

    return None


def parse_lut(text):
    pairs = []

    for line in (text or '').replace('\r', '').split('\n'):
        if '|' in line:
            left, right = line.split('|')
            pairs.append((float(left), float(right)))

    return pairs


def controllers(text):
    found = []
    current = None

    for line in (text or '').replace('\r', '').split('\n'):
        line = line.strip()

        if line.startswith('[DYNAMIC_CONTROLLER'):
            current = {}
            found.append(current)
        elif line.startswith('['):
            current = None
        elif current is not None and '=' in line:
            k, v = line.split('=', 1)
            current[k.strip()] = v.split(';')[0].strip()

    return found


def check(car, runtime):
    print('\n%s' % car['name'])
    bad = 0

    ini, unit, extras = runtime.globals().CACExporter.BuildAeroIni(
        calculator(runtime, car))

    extras = dict(extras) if extras is not None else {}
    body_cd = float(key(ini, 'CD_GAIN', 'WING_0'))
    ctrl = controllers(ini)

    print('  WING_0 CD_GAIN=%.5f   luts=%d   controllers=%d'
          % (body_cd, len(extras), len(ctrl)))

    if not car['active']:
        #: A fixed-wing car must come out exactly as before: one flat lut, no controllers, and
        #: the same single CdA every mode reports.
        if extras:
            print('  FAIL: a fixed-wing car was given %d active-aero luts' % len(extras))
            bad += 1

        if ctrl:
            print('  FAIL: a fixed-wing car was given %d controllers' % len(ctrl))
            bad += 1

        if abs(body_cd - car['areas']['ACCELERATION']) > 1e-5:
            print('  FAIL: CdA %.5f is not the car\'s own %.5f'
                  % (body_cd, car['areas']['ACCELERATION']))
            bad += 1

        if key(ini, 'LUT_AOA_CD', 'WING_0') != 'aero_unit.lut':
            print('  FAIL: the body wing lost its flat lut')
            bad += 1

        return bad

    #: THE RESTING STATE IS ECONOMY. Writing either extreme here would mean the controllers move
    #: the car away from a state it is never actually in.
    if abs(body_cd - car['areas']['ECONOMY']) > 1e-5:
        print('  FAIL: written at %.5f, not the resting ECONOMY %.5f'
              % (body_cd, car['areas']['ECONOMY']))
        bad += 1

    #: Three angle curves, one per wing, plus the two pedal curves the controllers name.
    if len(extras) != 6:
        print('  FAIL: %d luts, expected 3 wing curves + 3 input curves' % len(extras))
        bad += 1

    #: **THE CONTROLLER LUT MUST BE A FILE.** The inline form `LUT=(0=0|1=-10)` is real AC
    #: syntax and 289 files use it - but not one of them is an aero.ini. All 51
    #: [DYNAMIC_CONTROLLER_*] blocks in the library name a .lut FILE; the inline uses are in
    #: electronics.ini and the CSP ctrl_*.ini controllers. Written inline the controller does
    #: not error, it silently does nothing - the wing never moves and the car keeps its
    #: resting drag, which is indistinguishable from the feature not being written at all.
    for c in ctrl:
        lut = c.get('LUT', '')

        if lut.startswith('('):
            print('  FAIL: controller %s uses an inline LUT, which aero.ini ignores'
                  % c.get('INPUT'))
            bad += 1
        elif lut not in extras:
            print('  FAIL: controller %s names %r, which is not written' % (c.get('INPUT'), lut))
            bad += 1

    #: Every lut named in aero.ini must exist, or AC will not load the car at all.
    for wing in ('WING_0', 'WING_1', 'WING_2'):
        for field in ('LUT_AOA_CL', 'LUT_AOA_CD', 'LUT_GH_CL', 'LUT_GH_CD'):
            named = key(ini, field, wing)

            if named != 'aero_unit.lut' and named not in extras:
                print('  FAIL: %s %s names %r, which is not written'
                      % (wing, field, named))
                bad += 1

    #: The body lut has to reproduce the measured modes: CD_GAIN x lut = that mode's CdA.
    body = parse_lut(extras.get('aero_active_body.lut'))
    at = dict(body)

    #: THE AXIS RUNS 0 (throttle) / 10 (rest) / 30 (braking) and every controller contribution is
    #: non-negative. It used to be -10/0/+20, which needed the throttle controller to output a
    #: negative angle - unattested anywhere in the library, and in game the wing moved under
    #: braking while the throttle did nothing.
    for label, mode, angle in (('throttle', 'ACCELERATION', 0),
                               ('rest', 'ECONOMY', 10),
                               ('brake', 'BRAKING', 30)):
        got = body_cd * at.get(angle, float('nan'))
        want = car['areas'][mode]
        ok = abs(got - want) / want < 0.001
        bad += not ok
        print('  %-4s angle %+3d -> CdA %.4f, Automation says %.4f'
              % ('ok' if ok else 'FAIL', angle, got, want))

    #: The ends must be held rather than extrapolated - a filter can overshoot the range.
    if len(body) < 5 or body[0][1] != body[1][1] or body[-1][1] != body[-2][1]:
        print('  FAIL: the lut does not hold its end values')
        bad += 1

    #: Downforce follows the wing areas, per axle. The GR3's rear wing rests at a bigger angle
    #: than its splitter, so the two axles must NOT come out with the same ratios.
    front = dict(parse_lut(extras.get('aero_active_front.lut')))
    rear = dict(parse_lut(extras.get('aero_active_rear.lut')))

    #: A LIP DOES NOT MOVE, so it is fixed area on top and bottom of the ratio. Leaving it out
    #: is what made the front axle look like it loses half its downforce on the throttle.
    wa = car['wingAreas']

    def axle(values, front):
        return sum(a for (y, _), a in zip(car['wings'], values) if (y > 0) == front)

    lip_f = sum(a for y, a in car['lips'] if y > 0)
    lip_r = sum(a for y, a in car['lips'] if y <= 0)

    want_front = ((lip_f + axle(wa['WingsBraking'], True))
                  / (lip_f + axle(wa['WingsEconomy'], True)))
    want_rear = ((lip_r + axle(wa['WingsBraking'], False))
                 / (lip_r + axle(wa['WingsEconomy'], False)))

    print('  braking downforce: front %.3fx (want %.3f), rear %.3fx (want %.3f)'
          % (front.get(30, 0), want_front, rear.get(30, 0), want_rear))

    if abs(front.get(30, 0) - want_front) > 0.002:
        print('  FAIL: the front axle does not follow its own wing areas')
        bad += 1

    if abs(rear.get(30, 0) - want_rear) > 0.002:
        print('  FAIL: the rear axle does not follow its own wing areas')
        bad += 1

    if abs(front.get(10, 0) - 1.0) > 1e-6 or abs(rear.get(10, 0) - 1.0) > 1e-6:
        print('  FAIL: the resting state is not 1.0 on both axles')
        bad += 1

    #: THE CROSS-CHECK THAT CAUGHT THE MISSING LIPS. Automation simulates a real downforce
    #: curve for the acceleration run, so the model has one measurement to answer to. Wings
    #: alone predicted 0.450 against a measured 0.584 - a 23% error that no amount of internal
    #: consistency would have shown.
    k = sum(f / (v * v) for v, f in car['curve'] if v > 50)
    k /= sum(1 for v, _ in car['curve'] if v > 50)
    measured = k * 200 * 200 / (car['front'] + car['rear'])

    #: CL_GAIN is a @@GEODIV:KEY|fallback@@ token the DLL fills in once it has measured the real
    #: wing. The fallback IS the ClA, because CHORD and SPAN default to 1.0 the same way.
    def cla(section):
        raw = key(ini, 'CL_GAIN', section)

        if raw.startswith('@@'):
            return float(raw.split('|')[1].rstrip('@'))

        return float(raw)

    cl_f, cl_r = cla('WING_1'), cla('WING_2')
    predicted = (cl_f * front.get(0, 0) + cl_r * rear.get(0, 0)) / (cl_f + cl_r)

    print('  throttle downforce: model %.4f, simulated run %.4f (%+.1f%%)'
          % (predicted, measured, 100 * (predicted - measured) / measured))

    if abs(predicted - measured) / measured > 0.06:
        print('  FAIL: the model is %.1f%% from the one state Automation actually simulates'
              % (100 * (predicted - measured) / measured))
        bad += 1

    #: Two pedals on three wings, and each one has to move its wing the right way. A GAS
    #: controller allowed to push upward would ADD drag under throttle.
    print('  controllers: %s' % ', '.join(
        '%s->WING_%s' % (c.get('INPUT'), c.get('WING')) for c in ctrl))

    if len(ctrl) != 9:
        print('  FAIL: %d controllers, expected 3 inputs x 3 wings' % len(ctrl))
        bad += 1

    #: **LATERAL G MUST PUT THE WING BACK UP.** Without it, a fast corner taken flat flattens the
    #: wing at the moment the car most needs downforce - reported from the car as instability at
    #: full throttle. Symmetric, because a left-hander and a right-hander must read the same.
    latg = [c for c in ctrl if c.get('INPUT') == 'LATG']

    if not latg:
        print('  FAIL: nothing holds the wing up under cornering load')
        bad += 1
    else:
        curve = dict(parse_lut(extras.get(latg[0].get('LUT', ''), '')))
        if curve.get(0.0, -1) != 0:
            print('  FAIL: the cornering curve is not zero at zero lateral g')
            bad += 1
        neg = [v for k, v in curve.items() if k < 0]
        pos = [v for k, v in curve.items() if k > 0]
        if sorted(neg) != sorted(pos):
            print('  FAIL: the cornering curve is not symmetric about zero')
            bad += 1

    for c in ctrl:
        if c.get('COMBINATOR') != 'ADD':
            print('  FAIL: a controller does not stack with the others on its wing')
            bad += 1

        low, high = float(c.get('DOWN_LIMIT', 0)), float(c.get('UP_LIMIT', 0))

        #: **NOTHING MAY GO NEGATIVE.** Not one of the library's 51 aero controllers outputs a
        #: negative angle; the nine negative DOWN_LIMITs are all floors under positive luts.
        if low != 0 or high <= 0:
            print('  FAIL: controller %s has limits [%g, %g]; both must run 0 upwards'
                  % (c.get('INPUT'), low, high))
            bad += 1

        pedal = parse_lut(extras.get(c.get('LUT', ''), ''))

        if any(v < 0 for _, v in pedal):
            print('  FAIL: controller %s outputs a negative angle' % c.get('INPUT'))
            bad += 1

        #: The throttle holds the wing UP when closed and lets go as it opens; the brake adds.
        if c.get('INPUT') == 'GAS' and not (pedal[0][1] > 0 and pedal[-1][1] == 0):
            print('  FAIL: the throttle curve should fall from the resting offset to zero')
            bad += 1

        if c.get('INPUT') == 'LATG':
            continue

        if c.get('INPUT') == 'BRAKE' and not (pedal[0][1] == 0 and pedal[-1][1] > 0):
            print('  FAIL: the brake curve should rise from zero')
            bad += 1

    return bad


def main():
    runtime = load()
    bad = check(YUGI, runtime) + check(GR3, runtime)

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
