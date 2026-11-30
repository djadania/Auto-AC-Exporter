"""Check a tyre's vertical rate holds the car up, however heavy the car is.

    python test_tyrerate.py

WHY. RATE was fitted to the stock fleet's SIZE alone, which is sound for the fleet it was
measured on - 215 to 2850 kg, three to five kN on a tyre, where size tracks load well enough
that load never showed up (the regression of RATE against corner load over 124 readable cars
has a log-log slope of 0.11). An 8.8 tonne bus puts 22 kN on a rear tyre and got a family
car's 301 kN/m, so it squashed 76 mm - 42% of the sidewall - and was reported as tyres that
look flat and soft.

The size formula still decides the rate. Under it sits the fleet's own ceiling on how far a
tyre may squash statically, and the rate is raised if the corner would pass it.

WHAT IS ASSERTED. That the ceiling is the fleet's rather than invented - the table below is
every readable car's own RATE against its own corner load; that the rule only ever raises a
rate; that an ordinary car is untouched; and that the bus lands where a real truck tyre does.
"""
import io
import os
import re

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources', 'acExporter.lua')

#: The stock fleet, measured from every car in the install with a readable tyres.ini and
#: car.ini: how far its front tyres squash under a quarter of its own mass. Percentiles, so
#: this file does not have to carry 124 rows. See the module note.
FLEET_SQUASH_MM = dict(p50=10.2, p75=12.4, p90=14.6, p95=18.4, p98=19.8)

#: The two cars in that fleet that pass 20 mm, which is what makes 20 the ceiling: one is a
#: 2.2 tonne mod on a 70000 N/m tyre, which is simply broken, and one is a delivery van.
FLEET_OVER_20MM = [('mlgz_brbus_rocket', 76.9), ('lm_delivery_vw', 23.3)]

#: Corners this changes - the 4 of our own 70 exported axles that pass the ceiling. Every
#: figure is read out of that car's own tyres.ini: (car, axle, FZ0, width, sidewall/width %,
#: the RATE it shipped with).
OURS = [
    ('Maharashtra Grand Cruiser', 'rear',  22782.0, 0.315, 57.5, 301366.0),
    ('Maharashtra Grand Cruiser', 'front', 20321.0, 0.315, 57.5, 301366.0),
    ('BASEDWORKS MALEVOLANT',     'front',  6518.0, 0.285, 78.8, 294411.0),
    ('SOV1A BetterDeals Longtail', 'rear',  5746.0, 0.205, 86.3, 276234.0),
]

#: And corners it must leave exactly as they are - ordinary cars from the same exports.
UNTOUCHED = [
    ('Bweb 1000r Racebweb II', 'front', 1743.0, 0.225, 40.7),
    ('AVG GR3 GT3',            'front', 3591.0, 0.325, 34.3),
    ('Mars Beret 1400',        'rear',  1844.0, 0.155, 78.8),
    ('SOV1A Longtail',         'front', 3111.0, 0.175, 101.1),
]

#: A real 22.5 inch truck tyre at 7 bar, for the sanity of extrapolating this far.
TRUCK_TYRE_RATE = (1.0e6, 1.6e6)


def lua_constant(name):
    """Read the ceiling out of the script, so this test cannot drift from what ships."""
    source = io.open(LUA, encoding='utf-8').read()
    found = re.search(r'local %s = ([\d.]+)' % name, source)
    if found is None:
        raise SystemExit('FAIL: %s is not in the exporter any more' % name)
    return float(found.group(1))


def main():
    ceiling = lua_constant('MAX_STATIC_SQUASH')
    fails = 0

    def check(ok, text):
        nonlocal fails
        fails += not ok
        print('  %-4s %s' % ('ok' if ok else 'FAIL', text))

    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    rt.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    rt.execute(io.open(LUA, encoding='utf-8').read())

    rate_of = rt.globals().CACExporter.VerticalRate

    if rate_of is None:
        print('FAIL: the exporter does not expose VerticalRate')
        return 1

    print('the ceiling, against the fleet it is taken from')
    check(ceiling * 1000 > FLEET_SQUASH_MM['p98'],
          'no stock car up to the 98th percentile reaches it (p98 %.1f mm, ceiling %.0f)'
          % (FLEET_SQUASH_MM['p98'], ceiling * 1000))
    check(all(mm > ceiling * 1000 for _, mm in FLEET_OVER_20MM),
          'the only two cars above it are %s' % ', '.join(
              '%s at %.1f mm' % (n, mm) for n, mm in FLEET_OVER_20MM))
    check(ceiling * 1000 > FLEET_SQUASH_MM['p50'] * 1.5,
          'and it sits well clear of the median car at %.1f mm, so it is a ceiling and not a'
          ' target' % FLEET_SQUASH_MM['p50'])

    print('\nordinary cars are untouched')
    for name, axle, load, width, profile in UNTOUCHED:
        rate, size = rate_of(width, profile, load)
        check(abs(rate - size) < 1e-6,
              '%-24s %-5s %6.0f N on %7.0f N/m - %.1f mm, left alone'
              % (name, axle, load, rate, load / rate * 1000))

    print('\nand the corners that change, of the 70 axles exported so far')
    for name, axle, load, width, profile, shipped in OURS:
        rate, size = rate_of(width, profile, load)
        squash_before = load / size * 1000
        squash_after = load / rate * 1000
        ok = rate > size and abs(squash_after - ceiling * 1000) < 0.05
        fails += not ok
        print('  %-4s %-26s %-5s %6.0f N: %7.0f -> %7.0f N/m, %5.1f mm -> %.1f'
              % ('ok' if ok else 'FAIL', name, axle, load, size, rate,
                 squash_before, squash_after))
        #: the shipped figure is what the size formula gave, so it must not have moved
        if abs(size - shipped) > shipped * 0.02:
            print('       FAIL: the size formula changed - was %.0f, now %.0f' % (shipped, size))
            fails += 1

    print('\nthe rule itself')
    rate, size = rate_of(0.315, 57.5, 22782.0)
    check(TRUCK_TYRE_RATE[0] <= rate <= TRUCK_TYRE_RATE[1],
          "the bus's rear lands at %.2f MN/m, inside the %.1f to %.1f a real 22.5 inch truck"
          ' tyre measures' % (rate / 1e6, TRUCK_TYRE_RATE[0] / 1e6, TRUCK_TYRE_RATE[1] / 1e6))
    plain, plain_size = rate_of(0.205, 45.0, None)
    check(abs(plain - plain_size) < 1e-6,
          'a corner with no load figure gets exactly the size formula, as before')
    check(rate_of(0.205, 45.0, 1.0)[0] == plain,
          'and the rule can only ever raise a rate, never lower one')

    #: HEAVIER MUST NOT MEAN SOFTER, anywhere across the range this now has to cover.
    last = 0.0
    climbing = True
    for load in range(1000, 40001, 500):
        rate = rate_of(0.315, 57.5, float(load))[0]
        climbing = climbing and rate >= last - 1e-6
        last = rate
    check(climbing, 'from 1 to 40 kN a corner, the rate never falls as the load rises')

    print('\n%s' % ('all checks passed' if fails == 0 else 'FAILED %d check(s)' % fails))
    return 1 if fails else 0


if __name__ == '__main__':
    raise SystemExit(main())
