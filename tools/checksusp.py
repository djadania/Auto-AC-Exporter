"""Check an exported car's suspension geometry against the stock Assetto Corsa fleet.

    python checksusp.py                 # every car in the export folder
    python checksusp.py "AVG 180T"      # just the ones whose name contains this

Everything it tests is something that has actually been wrong at some point, so a clean
run is meaningful rather than decorative. Fleet figures come from 105 stock axles with
readable physics; our own exports are excluded from that sample, because the user imports
them into content/cars and they would otherwise set the range they are judged against.
"""
import os
import sys
import math
import glob
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import localpaths  # noqa: E402

EXPORTS = localpaths.EXPORTS

# Measured across the stock fleet. Roll centre by intersecting each car's own wishbone
# lines; arm angle positive when the inner end rides high.
FLEET = {
    'roll_centre_front': (-0.08, 0.25),
    'roll_centre_rear': (0.00, 0.44),
    'arm_angle': (-12.3, 10.1),
    'arm_length': (0.22, 0.84),
    'tie_rod_drop_strut': 0.098,
    'tie_rod_drop_dwb': 0.190,
}

# What the construction intends, in metres from the car's centreline.
INNER_LOWER = 0.20
INNER_UPPER = 0.22


def parse(path):
    section = None
    out = {}
    for line in open(path, encoding='utf-8', errors='ignore'):
        line = line.split(';')[0].split('//')[0].strip()
        if not line:
            continue
        if line.startswith('['):
            section = line.strip('[]')
            out.setdefault(section, {})
            continue
        if '=' in line and section:
            key, value = line.split('=', 1)
            out[section][key.strip().upper()] = value.strip()
    return out


def number(text):
    return float(text.split()[0].replace(',', ''))


def vector(text):
    return [float(v) for v in text.replace(',', ' ').split()][:3]


def roll_centre(axle, half_track, radius):
    """Where AC will put the roll centre, from the points as written."""
    lower_tyre = vector(axle['WBTYRE_BOTTOM'])
    lower_car = vector(axle['WBCAR_BOTTOM_FRONT'])
    low = (half_track - lower_tyre[0], radius + lower_tyre[1])
    low_inner = (half_track - lower_car[0], radius + lower_car[1])

    if axle.get('TYPE') == 'STRUT':
        strut_car = vector(axle['STRUT_CAR'])
        strut_tyre = vector(axle['STRUT_TYRE'])
        top = (half_track - strut_car[0], radius + strut_car[1])
        bottom = (half_track - strut_tyre[0], radius + strut_tyre[1])
        dx, dy = bottom[0] - top[0], bottom[1] - top[1]
        length = math.hypot(dx, dy)
        if length < 1e-9:
            return None
        # the strut's effective arm is perpendicular to its own axis
        up, up_inner = top, (top[0] - dy / length, top[1] + dx / length)
    else:
        upper_tyre = vector(axle['WBTYRE_TOP'])
        upper_car = vector(axle['WBCAR_TOP_FRONT'])
        up = (half_track - upper_tyre[0], radius + upper_tyre[1])
        up_inner = (half_track - upper_car[0], radius + upper_car[1])

    def line(p, q):
        return (q[1] - p[1], p[0] - q[0],
                (q[1] - p[1]) * p[0] + (p[0] - q[0]) * p[1])

    a1, b1, c1 = line(up, up_inner)
    a2, b2, c2 = line(low, low_inner)
    det = a1 * b2 - a2 * b1
    if abs(det) < 1e-9:
        return None
    icx = (c1 * b2 - c2 * b1) / det
    icy = (a1 * c2 - a2 * c1) / det
    if abs(icx - half_track) < 1e-9:
        return None
    return icy * (0 - half_track) / (icx - half_track)


def check_axle(links, track, name):
    """The four triangulated links, which are what TYPE=AXLE actually runs on.

    Both ends of the lower pair sit at 0.377 of the track; the upper pair is drawn in to
    0.83 of that at the chassis and converges on the centreline at the axle, which is what
    locates the axle laterally. All of it scales with the track, so this is also where a
    wrong wheel-plane correction would show up.
    """
    if not links:
        return ['FAIL  %-5s TYPE=AXLE but there is no [AXLE] section - the axle will fly off'
                % name]

    out = []
    expected = 0.377 * track

    def point(key):
        return vector(links[key]) if key in links else None

    for index, (side, taper, converge) in enumerate(
            ((1, 1.0, False), (-1, 1.0, False), (1, 0.83, True), (-1, 0.83, True))):
        car_end = point('J%d_CAR' % index)
        axle_end = point('J%d_AXLE' % index)
        if car_end is None or axle_end is None:
            out.append('FAIL  %-5s link %d is missing' % (name, index))
            continue

        want = expected * side * taper
        if abs(car_end[0] - want) > 0.005:
            out.append('FAIL  %-5s link %d chassis end at %+.4f, should be %+.4f (%.3f of track)'
                       % (name, index, car_end[0], want, 0.377 * taper))

        want_axle = 0.0 if converge else expected * side
        if abs(axle_end[0] - want_axle) > 0.005:
            out.append('FAIL  %-5s link %d axle end at %+.4f, should be %+.4f'
                       % (name, index, axle_end[0], want_axle))

    lower = point('J0_CAR')
    mirror = point('J1_CAR')
    if lower and mirror and abs(lower[0] + mirror[0]) > 1e-4:
        out.append('FAIL  %-5s lower links are not mirrored (%+.4f against %+.4f)'
                   % (name, lower[0], mirror[0]))

    if not out and lower:
        out.append('ok    %-5s solid axle, links at %.4f m = %.3f of a %.4f m track'
                   % (name, abs(lower[0]), abs(lower[0]) / track, track))
    return out


def check(car):
    path = os.path.join(EXPORTS, car, 'data', 'suspensions.ini')
    tyres = os.path.join(EXPORTS, car, 'data', 'tyres.ini')
    if not (os.path.exists(path) and os.path.exists(tyres)):
        return []

    raw = open(path, encoding='utf-8', errors='ignore').read()
    problems = []

    if '@@' in raw:
        problems.append('FAIL  unresolved token left in the file - AC cannot parse this')

    suspension = parse(path)
    rubber = parse(tyres)

    for name in ('FRONT', 'REAR'):
        axle = suspension.get(name)
        if not axle or 'WBTYRE_BOTTOM' not in axle:
            continue

        radius = None
        for key in (name + '_1', name):
            if key in rubber and 'RADIUS' in rubber[key]:
                radius = number(rubber[key]['RADIUS'])
                break
        if radius is None:
            continue

        half = number(axle['TRACK']) / 2

        # A solid axle ignores every wishbone key in its own section - AC reads [AXLE]
        # instead - so checking them there would be marking dead numbers, and the roll
        # centre they imply is one the physics never computes.
        if axle.get('TYPE') == 'AXLE':
            problems.extend(check_axle(suspension.get('AXLE'), number(axle['TRACK']), name))
            continue

        lower_tyre = vector(axle['WBTYRE_BOTTOM'])
        lower_car = vector(axle['WBCAR_BOTTOM_FRONT'])
        upper_car = vector(axle.get('WBCAR_TOP_FRONT', '0,0,0'))

        # 1. the chassis pivot must sit where the construction meant to put it
        for label, written, intended in (('lower', lower_car[0], INNER_LOWER),
                                         ('upper', upper_car[0], INNER_UPPER)):
            if written == 0.0:
                continue
            placed = half - written
            if abs(placed - intended) > 0.005:
                problems.append(
                    'FAIL  %-5s %s pivot is %.4f m from the centreline, meant to be %.4f'
                    % (name, label, placed, intended))

        # 2. arm length and angle against the fleet
        span = lower_car[0] - lower_tyre[0]
        rise = lower_car[1] - lower_tyre[1]
        length = math.hypot(span, rise)
        angle = math.degrees(math.atan2(rise, span)) if span > 1e-6 else 0.0

        low, high = FLEET['arm_length']
        if not low <= length <= high:
            problems.append('WARN  %-5s lower arm %.3f m, fleet runs %.2f to %.2f'
                            % (name, length, low, high))

        low, high = FLEET['arm_angle']
        if not low <= angle <= high:
            problems.append('FAIL  %-5s lower arm at %+.1f deg, fleet runs %+.1f to %+.1f'
                            % (name, angle, low, high))

        # 3. the tie rod, which is what folded at full lock before
        if 'WBCAR_STEER' in axle and 'WBTYRE_STEER' in axle:
            car_end = vector(axle['WBCAR_STEER'])
            tyre_end = vector(axle['WBTYRE_STEER'])
            if abs(car_end[2] - tyre_end[2]) > 1e-4:
                problems.append('FAIL  %-5s tie rod ends sit at different z (%.4f vs %.4f)'
                                % (name, car_end[2], tyre_end[2]))
            drop = abs(car_end[1] - tyre_end[1])
            rod = math.hypot(car_end[0] - tyre_end[0], car_end[1] - tyre_end[1])
            limit = (FLEET['tie_rod_drop_strut'] if axle.get('TYPE') == 'STRUT'
                     else FLEET['tie_rod_drop_dwb'])
            if rod > 1e-6 and drop / rod > limit:
                problems.append(
                    'FAIL  %-5s tie rod drops %.3f of its length, stock %s tops out at %.3f'
                    % (name, drop / rod, axle.get('TYPE'), limit))

        # 4. the roll centre AC will actually compute
        value = roll_centre(axle, half, radius)
        if value is not None:
            low, high = FLEET['roll_centre_' + name.lower()]
            verdict = 'ok  ' if low <= value <= high else 'FAIL'
            if verdict != 'ok  ':
                problems.append('FAIL  %-5s roll centre %.3f m, fleet runs %+.2f to %+.2f'
                                % (name, value, low, high))
            else:
                problems.append('ok    %-5s roll centre %.3f m, arm %.3f m at %+.1f deg'
                                % (name, value, length, angle))

    # 5. did the wheel-plane correction actually happen
    for line in raw.splitlines():
        if 'Wheel-plane correction' in line:
            problems.append('ok    ' + line.lstrip('; ').strip())

    return problems


def main():
    wanted = sys.argv[1] if len(sys.argv) > 1 else ''
    cars = sorted(d for d in os.listdir(EXPORTS)
                  if os.path.isdir(os.path.join(EXPORTS, d)) and wanted.lower() in d.lower())

    worst = 0
    for car in cars:
        found = check(car)
        if not found:
            continue
        fails = [f for f in found if f.startswith('FAIL')]
        worst = max(worst, 1 if fails else 0)
        print('%s  %s' % ('FAIL' if fails else 'ok  ', car))
        for line in found:
            print('    ' + line)
        print()
    return worst


if __name__ == '__main__':
    sys.exit(main())
