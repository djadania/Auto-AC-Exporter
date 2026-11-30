"""Caster, kingpin inclination and scrub radius, worked out from suspensions.ini.

    python steergeom.py                 # every exported car
    python steergeom.py --stock         # installed cars with readable data

None of these three is written down in suspensions.ini - AC derives them from where the
steering axis runs, so they can only be recovered the same way. They are also most of what
the wheel feels: caster is what makes the steering centre itself and what puts weight in the
wheel as it loads up, so a car with almost none feels vague and oddly dead however good the
rest of the model is.

The steering axis runs from the lower ball joint to the top mount - STRUT_CAR on a strut, the
upper ball joint on a wishbone. x is inboard from the wheel centre, y is up, +z is forward.
"""
import glob
import math
import os
import re
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import localpaths  # noqa: E402

EXPORTS = localpaths.EXPORTS
STOCK = 'D:/SteamLibrary/steamapps/common/assettocorsa/content/cars'


def read(path):
    out = {}
    sec = None
    for line in open(path, encoding='utf-8', errors='ignore'):
        line = line.split(';')[0].strip()
        m = re.match(r'\[(\w+)\]', line)
        if m:
            sec = m.group(1)
            out.setdefault(sec, {})
            continue
        if '=' in line and sec:
            k, v = line.split('=', 1)
            out[sec][k.strip().upper()] = v.strip()
    return out


def vec(section, key):
    raw = section.get(key)
    if not raw:
        return None
    try:
        p = [float(x) for x in raw.split(',')]
    except ValueError:
        return None
    return p if len(p) == 3 else None


def geometry(section, tyre_radius=0.32):
    """Caster and KPI in degrees, scrub radius in metres, or None if not derivable."""
    kind = (section.get('TYPE') or '').upper()
    bottom = vec(section, 'WBTYRE_BOTTOM')

    if kind == 'STRUT':
        top = vec(section, 'STRUT_CAR')
    else:
        top = vec(section, 'WBTYRE_TOP')

    if bottom is None or top is None:
        return None

    dx = top[0] - bottom[0]
    dy = top[1] - bottom[1]
    dz = top[2] - bottom[2]

    if abs(dy) < 1e-6:
        return None

    #: leaning back at the top is positive caster
    caster = math.degrees(math.atan2(-dz, dy))
    kpi = math.degrees(math.atan2(dx, dy))

    #: where the axis meets the ground, against the wheel centre plane. Positive is the
    #: axis landing inboard of the contact patch, which is the usual road-car arrangement.
    scrub = bottom[0] + dx * (-tyre_radius - bottom[1]) / dy

    return caster, kpi, scrub, kind


def main():
    root = STOCK if '--stock' in sys.argv else EXPORTS
    args = [a for a in sys.argv[1:] if not a.startswith('--')]

    rows = []
    for car in sorted(glob.glob(os.path.join(root, '*'))):
        path = os.path.join(car, 'data', 'suspensions.ini')
        if not os.path.isfile(path):
            continue
        name = os.path.basename(car)
        if args and args[0].lower() not in name.lower():
            continue
        if root == STOCK and 'Djadania' in name:
            continue
        try:
            data = read(path)
        except Exception:
            continue
        got = geometry(data.get('FRONT', {}))
        if got:
            rows.append((name,) + got)

    if not rows:
        print('nothing to measure')
        return 1

    print('%-38s %-7s %8s %8s %9s' % ('car', 'type', 'caster', 'kpi', 'scrub mm'))
    for name, caster, kpi, scrub, kind in rows:
        flag = ''
        if caster < 2.0:
            flag = '  <-- little or no caster'
        print('%-38s %-7s %7.2f%s %7.2f%s %8.0f%s'
              % (name[:38], kind, caster, chr(176), kpi, chr(176), scrub * 1000, flag))

    print()
    for label, i in (('caster', 1), ('kpi', 2)):
        v = sorted(r[i] for r in rows)
        print('%-8s median %6.2f   p25 %6.2f   p75 %6.2f   min %6.2f   max %6.2f'
              % (label, v[len(v) // 2], v[len(v) // 4], v[3 * len(v) // 4], v[0], v[-1]))
    return 0


if __name__ == '__main__':
    sys.exit(main())
