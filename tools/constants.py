"""Which of the exporter's hardcoded numbers would not be constant on a real car.

    python constants.py                 # every audited key, ranked by fleet disagreement
    python constants.py STEER           # only keys matching a substring

The exporter writes a lot of values as literals. Some are genuinely universal - gravity,
air density - and some are standing in for something a real car varies: a damper ratio, a
steering rack, a fuel tank. A literal is only a problem in the second case, and arguing
about which is which from memory does not work.

So this measures it. For every audited key it reads what the OTHER installed cars use and
reports the spread alongside our own value. Two numbers decide whether a constant matters:

  SPREAD   p90 over p10 across the installed fleet: how much real authors disagree. A key
           everybody sets the same way is fine as a literal however important it sounds.
  PLACE    where our constant falls in that distribution, as a percentile. A defensible
           literal sits near the middle; one out at an edge is wrong for most cars even
           when the fleet agrees closely.

Neither is a physics argument and neither is meant to be. They rank where to look.

The comparison fleet is third-party, not Kunos: Kunos ship their data packed inside
data.acd and only four ks_ cars are unpacked. This is what other authors chose, which is
the right bar for a value nobody hand-checks, but it is not a factory standard.
"""
import os
import sys

CARS = 'D:/SteamLibrary/steamapps/common/assettocorsa/content/cars'

#: file, section, key, the value we hardcode (None = derived per car), and what it is.
AUDIT = [
    ('suspensions.ini', 'FRONT', 'DAMP_BUMP', None, 'damper valving, bump'),
    ('suspensions.ini', 'FRONT', 'DAMP_REBOUND', None, 'damper valving, rebound'),
    ('suspensions.ini', 'FRONT', 'PACKER_RANGE', 0.1, 'bump-stop gap'),
    ('suspensions.ini', 'FRONT', 'ROD_LENGTH', None, 'ride-height adjuster'),
    ('suspensions.ini', 'FRONT', 'DAMP_FAST_BUMPTHRESHOLD', 0.2, 'high-speed damper knee'),
    ('suspensions.ini', 'FRONT', 'PROGRESSIVE_SPRING_RATE', 0.0, 'rising-rate spring'),
    ('suspensions.ini', 'FRONT', 'SPRING_RATE', None, 'wheel rate'),
    ('car.ini', 'CONTROLS', 'STEER_LOCK', None, 'steering lock, to lock'),
    ('car.ini', 'CONTROLS', 'STEER_RATIO', None, 'steering ratio'),
    ('car.ini', 'CONTROLS', 'LINEAR_STEER_ROD_RATIO', 0.0032, 'rack travel per turn'),
    ('car.ini', 'CONTROLS', 'FFMULT', 2.0, 'force feedback gain'),
    ('car.ini', 'FUEL', 'FUEL', 30, 'starting fuel, litres'),
    ('car.ini', 'FUEL', 'MAX_FUEL', 50, 'tank size, litres'),
    ('car.ini', 'FUEL', 'CONSUMPTION', None, 'fuel burn coefficient'),
    ('engine.ini', 'ENGINE_DATA', 'LIMITER_HZ', 30, 'limiter cut frequency'),
    ('engine.ini', 'ENGINE_DATA', 'ALTITUDE_SENSITIVITY', 0.1, 'power loss with altitude'),
    ('engine.ini', 'DAMAGE', 'RPM_THRESHOLD', None, 'rpm where damage starts'),
    ('engine.ini', 'DAMAGE', 'RPM_DAMAGE_K', 1, 'damage rate over limit'),
    ('engine.ini', 'DAMAGE', 'TURBO_DAMAGE_K', 5, 'damage rate over boost'),
    ('engine.ini', 'TURBO_0', 'LAG_UP', 0.9955, 'turbo spool up'),
    ('engine.ini', 'TURBO_0', 'LAG_DN', 0.994, 'turbo spool down'),
    ('drivetrain.ini', 'GEARBOX', 'CHANGE_UP_TIME', None, 'upshift time, ms'),
    ('drivetrain.ini', 'GEARBOX', 'CHANGE_DN_TIME', None, 'downshift time, ms'),
    ('drivetrain.ini', 'GEARBOX', 'AUTO_CUTOFF_TIME', 100, 'ignition cut on shift, ms'),
    ('drivetrain.ini', 'GEARBOX', 'VALID_SHIFT_RPM_WINDOW', 1000, 'money-shift window'),
    ('drivetrain.ini', 'GEARBOX', 'CONTROLS_WINDOW_GAIN', 0.4, 'shift window gain'),
    ('drivetrain.ini', 'GEARBOX', 'INERTIA', 0.02, 'gearbox rotating inertia'),
    ('drivetrain.ini', 'CLUTCH', 'MAX_TORQUE', None, 'clutch clamp torque'),
    ('brakes.ini', 'DATA', 'MAX_TORQUE', None, 'total brake torque'),
    ('brakes.ini', 'DATA', 'FRONT_SHARE', None, 'brake bias'),
    ('brakes.ini', 'DATA', 'HANDBRAKE_TORQUE', None, 'handbrake torque'),
    ('damage.ini', 'DAMAGE', 'MIN_VELOCITY', 40, 'impact speed that damages'),
    ('damage.ini', 'DAMAGE', 'GAIN', 0.0004, 'damage per impact'),
    ('damage.ini', 'DAMAGE', 'MAX_DAMAGE', 0.14, 'damage ceiling'),
]


def read_ini(path):
    out, sec = {}, None
    try:
        fh = open(path, encoding='utf-8', errors='ignore')
    except OSError:
        return out
    for line in fh:
        line = line.split(';')[0].split('//')[0].strip()
        if not line:
            continue
        if line.startswith('['):
            sec = line.strip('[]').strip()
            continue
        if '=' in line and sec:
            k, v = line.split('=', 1)
            out.setdefault(sec, {})[k.strip().upper()] = v.strip()
    return out


def load():
    """Every car with unpacked data, split into ours and everyone else's."""
    ours, theirs = {}, {}
    wanted = set(a[0] for a in AUDIT)

    for car in sorted(os.listdir(CARS)):
        d = os.path.join(CARS, car, 'data')
        if not os.path.isdir(d):
            continue

        files = {}
        for fn in wanted:
            p = os.path.join(d, fn)
            if os.path.isfile(p):
                files[fn] = read_ini(p)
        if not files:
            continue

        try:
            head = open(os.path.join(d, 'engine.ini'), encoding='utf-8',
                        errors='ignore').read(400)
        except OSError:
            head = ''

        (ours if 'Automation' in head else theirs)[car] = files

    return ours, theirs


def values(fleet, fn, sec, key):
    out = []
    for files in fleet.values():
        v = files.get(fn, {}).get(sec, {}).get(key)
        if v is None:
            continue
        try:
            out.append(float(v.split(',')[0]))
        except ValueError:
            continue
    return out


def place_of(sample, x):
    """Where x falls in a sorted sample, as a percentile."""
    if not sample:
        return None
    return 100.0 * sum(1 for v in sample if v < x) / len(sample)


def main():
    needle = sys.argv[1].upper() if len(sys.argv) > 1 else ''
    ours, theirs = load()
    print('installed cars with readable data: %d others, %d ours' % (len(theirs), len(ours)))
    print()

    rows = []
    for fn, sec, key, mine, note in AUDIT:
        if needle and needle not in key and needle not in fn.upper():
            continue

        v = sorted(values(theirs, fn, sec, key))
        if len(v) < 8:
            rows.append((None, key, mine, note, v, None, None))
            continue

        q = (v[len(v) // 10], v[len(v) // 2], v[9 * len(v) // 10])
        spread = (q[2] / q[0]) if q[0] > 0 else (float('inf') if q[2] > 0 else 1.0)
        rows.append((spread, key, mine, note, v,
                     q, place_of(v, mine) if mine is not None else None))

    lits = sorted([r for r in rows if r[2] is not None and r[0] is not None],
                  key=lambda r: -r[0])
    rest = [r for r in rows if r not in lits]

    def show(rs, title):
        if not rs:
            return
        print(title)
        print('  %-26s %-24s %9s %9s %9s %9s %6s'
              % ('key', 'what it is', 'p10', 'median', 'p90', 'ours', 'place'))
        for spread, key, mine, note, v, q, place in rs:
            if q is None:
                print('  %-26s %-24s   only %d cars set it' % (key, note[:24], len(v)))
                continue
            print('  %-26s %-24s %9.4g %9.4g %9.4g %9s %6s'
                  % (key, note[:24], q[0], q[1], q[2],
                     ('%.4g' % mine) if mine is not None else 'derived',
                     ('p%02.0f' % place) if place is not None else '-'))
        print()

    show(lits, 'HARDCODED, ranked by how much the fleet disagrees (p90 over p10):')
    show(rest, 'DERIVED per car, or set by too few cars to compare:')


if __name__ == '__main__':
    main()
