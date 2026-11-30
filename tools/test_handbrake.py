"""Check the handbrake can lock a rear wheel - at the tyre radius AC actually uses.

    python test_handbrake.py

WHY. HANDBRAKE_TORQUE was twice the rear service torque and nothing else, on the reasoning that
rear brakes are sized to the rear load. The Rolypoly broke that: 1219 Nm of handbrake against
1743 Nm needed to lock a wheel. The handbrake is now the larger of that old rule and the lock
torque with a margin.

AND THE LOCK TORQUE SCALES WITH THE TYRE RADIUS, which the script only knows as Automation
QUOTES it. The Rolypoly quotes about 0.305 m and draws 0.555 m, and AC uses the drawn one. So
HANDBRAKE_TORQUE goes out as @@GEO:TYRE_FIT_REAR|fallback|c0|c1|c2|floor@@ and the DLL finishes
it with the measured radius. This file evaluates the token exactly as ResolvePlainTokens does -
max(floor, c0 + c1*r + c2*r*r) - once at the quoted radius (must equal the fallback) and once at
the drawn radius (must lock the wheel AC will actually have).

Also asserted: MAX_TORQUE is front + rear and FRONT_SHARE their ratio. AC applies MAX_TORQUE x
share PER WHEEL, and Automation's BrakingTorque is per wheel too, so both pass through untouched.
"""
import io
import os
import re

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources',
                   'acExporter.lua')

MAKE = '''
function(front, rear, mass, length, lf, rr, uxr)
    local calc = { CarInfo = { TrimInfo = {
        CachedCG = { TotalMass = mass },
        Gearbox = { Type = { Name = "GearboxType_Manual_Name" } } } } }
    calc.GetBrakingForces = function(self)
        return { BrakingTorque = front }, { BrakingTorque = rear } end
    calc.GetRearTyreParameters = function(self) return { r_r = rr, u_xr = uxr } end
    calc.GetCarParameters = function(self) return { length = length } end
    calc.CalculateDynamicCG = function(self, x) return { l_f = lf } end
    return calc
end
'''

#: name, front Nm, rear Nm, mass, wheelbase, l_f, QUOTED rear radius, rear grip, DRAWN radius
CASES = [
    #: the car that broke the old rule, with the tyre it quotes and the tyre it draws
    ('Rolypoly', 1691.6, 609.7, 1250.0, 2.76, 2.76 * (1 - 0.5788), 0.305, 1.0557, 0.555),
    #: an ordinary car, quoted and drawn the same, which the old rule already served
    ('Beret 1400', 884.1, 377.2, 930.37, 2.38, 0.95158618964271, 0.300, 0.8973, 0.300),
]


def line_value(text, key):
    for line in text.splitlines():
        if line.startswith(key + '='):
            return line.split('=', 1)[1]
    return None


def resolve_fit(value, radius):
    """ResolvePlainTokens' TYRE_FIT: max(floor, c0 + c1*r + c2*r*r), fallback without a radius."""
    m = re.fullmatch(r'@@GEO:TYRE_FIT_(?:FRONT|REAR)\|([^@]*)@@', value)
    if not m:
        return float(value)
    fields = [float(x) for x in m.group(1).split('|')]
    if radius is None:
        return fields[0]
    fallback, c0, c1, c2, floor = fields
    return max(floor, c0 + c1 * radius + c2 * radius * radius)


def main():
    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    rt.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    rt.execute(io.open(LUA, encoding='utf-8').read())
    make = rt.eval(MAKE)
    build = rt.globals().CACExporter.BuildBrakesIni

    bad = 0
    print('%-4s %-11s %7s %6s %9s %9s %9s %9s'
          % ('', 'car', 'max', 'share', 'fallback', 'drawn', 'lock@drawn', 'at quoted'))
    for name, front, rear, mass, length, lf, quoted, uxr, drawn in CASES:
        text = build(make(front, rear, mass, length, lf, quoted, uxr))
        mt = float(line_value(text, 'MAX_TORQUE'))
        share = float(line_value(text, 'FRONT_SHARE'))
        token = line_value(text, 'HANDBRAKE_TORQUE')

        fallback = resolve_fit(token, None)
        at_quoted = resolve_fit(token, quoted)
        at_drawn = resolve_fit(token, drawn)
        lock_drawn = mass * (lf / length) * 0.5 * 9.81 * uxr * drawn

        ok = abs(mt - round(front + rear)) <= 1
        ok = ok and abs(share - front / (front + rear)) < 0.001
        #: without a measured tyre the DLL writes the fallback, and the formula agrees with it
        ok = ok and abs(at_quoted - fallback) <= 1
        #: the wheel AC will actually have can be locked
        ok = ok and at_drawn >= lock_drawn
        #: and it is never weaker than the old rule
        ok = ok and at_drawn >= 2 * rear - 1
        bad += not ok
        print('%-4s %-11s %7.0f %6.3f %9.0f %9.0f %9.0f %9.0f'
              % ('ok' if ok else 'FAIL', name, mt, share, fallback, at_drawn, lock_drawn, at_quoted))

    #: The Beret was served by the old rule, so its handbrake must be exactly what it was.
    beret = build(make(884.1, 377.2, 930.37, 2.38, 0.95158618964271, 0.300, 0.8973))
    if abs(resolve_fit(line_value(beret, 'HANDBRAKE_TORQUE'), 0.300) - 754) > 1:
        print('\nFAIL: a car the old rule already served changed handbrake')
        bad += 1

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
