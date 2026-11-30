"""Check the spring rate written to suspensions.ini against Automation's own physics.

    python test_springrate.py

WHY. AC's `SPRING_RATE` is a WHEEL rate - the Camaro's own file says so next to the number.
The open question was what Automation's `SpringStiffness` is, and because Automation exposes
no motion ratio anywhere, a constant was fitted by eye: 2.31, from two cars, chosen to make
the ride height look right. Every car shipped 2.31x too stiff for months.

AUTOMATION ANSWERS IT ITSELF, EXACTLY. Its `CaseA` block publishes three figures derived from
the same stiffness, and all three treat it as the rate at the WHEEL against the WHEEL's own
sprung weight:

    SpringFrequency     = sqrt(k/m) / 2pi
    CriticalDampingRate = 2 * sqrt(k*m)
    Epsilon             = DampingRate / CriticalDampingRate

The rows below are those figures, copied out of the exported cars' own
`automation_api_dump.txt`. Each asserts all three identities hold with NO ratio applied, and
then that `WheelRate` passes the stiffness through unchanged. A motion ratio would have to
appear in all three identities; it appears in none, so any factor here is a regression.

The frequencies are also the physical check. These are road cars, and the installed AC cars
that are also road cars sit at 1.42 Hz (BMW M3 E92), 1.49 (Camaro SS) and 2.10 (C8) - which
is where Automation's own figures land and where 2.31x did not.
"""
import io
import math
import os

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources',
                   'acExporter.lua')

#: car, axle, SpringStiffness, WheelWeight, SpringFrequency, CriticalDampingRate,
#: DampingRate, Epsilon - all verbatim from the dumps.
CASES = [
    ('Beret 1400', 'front', 20000, 237.43446662787, 1.4607074631422,
     4358.2975265842, 1400, 0.3212263484676),
    ('Beret 1400', 'rear',  18000, 155.83574552906, 1.7104990711277,
     3349.6527697796, 1200, 0.35824608772179),
]

#: The spring frequency identity alone, across every car and axle in the export folder.
#: Automation's figure and the physics have to agree with no factor between them.
FREQUENCIES = [
    ('Major SS',     'front', 32000, 431.7, 1.3703),
    ('Major SS',     'rear',  32000, 300.8, 1.6415),
    ('180STR',       'front', 46000, 392.1, 1.7239),
    ('180STR',       'rear',  36000, 239.9, 1.9496),
    ('GR3 GT3 EV',   'front', 56000, 324.2, 2.0916),
    ('GR3 GT3 EV',   'rear',  60000, 248.1, 2.4749),
    ('Jemini LX',    'front', 30000, 364.4, 1.4441),
    ('Jemini LX',    'rear',  30000, 309.6, 1.5666),
    ('Beret 1400',   'front', 20000, 237.4, 1.4607),
    ('Beret 1400',   'rear',  18000, 155.8, 1.7105),
    ('LXS',          'front', 24000, 369.4, 1.2829),
    ('LXS',          'rear',  26000, 244.1, 1.6427),
]


def main():
    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    rt.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    rt.execute(io.open(LUA, encoding='utf-8').read())
    wheel_rate = rt.globals().WheelRate

    bad = 0

    print("Automation's own three identities, with no motion ratio applied")
    print('%-4s %-12s %-6s %10s %10s %10s' % ('', 'car', 'axle', 'freq', 'critical', 'epsilon'))
    for name, axle, k, m, freq, crit, damp, eps in CASES:
        got_f = math.sqrt(k / m) / (2 * math.pi)
        got_c = 2 * math.sqrt(k * m)
        got_e = damp / got_c
        ok = (abs(got_f - freq) < 1e-12 and abs(got_c - crit) < 1e-9
              and abs(got_e - eps) < 1e-12)
        bad += not ok
        print('%-4s %-12s %-6s %10.6f %10.4f %10.8f'
              % ('ok' if ok else 'FAIL', name, axle, got_f, got_c, got_e))

    print()
    print('the spring frequency AC will produce from what WheelRate returns')
    print('%-4s %-12s %-6s %9s %9s %8s' % ('', 'car', 'axle', 'automation', 'ac', 'ratio'))
    for name, axle, k, m, freq in FREQUENCIES:
        rate = wheel_rate(k)
        got = math.sqrt(rate / m) / (2 * math.pi)
        ok = abs(got - freq) < 5e-4
        bad += not ok
        print('%-4s %-12s %-6s %9.4f %9.4f %7.3fx'
              % ('ok' if ok else 'FAIL', name, axle, freq, got, got / freq))

    #: The regression this file exists for, stated directly.
    if abs(wheel_rate(20000) - 20000) > 1e-9:
        print('\nFAIL: WheelRate is scaling again (%r for 20000)' % wheel_rate(20000))
        bad += 1

    #: And the fallback for a car that reports no stiffness at all must still be a rate,
    #: not zero - a zero spring is a car with no suspension.
    if not (5000 < wheel_rate(None) < 200000):
        print('\nFAIL: no usable fallback rate (%r)' % wheel_rate(None))
        bad += 1

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
