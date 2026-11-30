"""Does a generated engine actually run? Answered from ESRecorder's dyno CSV.

    python enginedyno.py                          # every engine recorded so far
    python enginedyno.py "Major SS"               # one of them
    python enginedyno.py "Major SS" --against "Djadania 24HE - Djadania Da Kar - Major SS"

WHY THIS EXISTS. A generated engine can compile, load, report the right displacement and
redline, record for twenty minutes, and still be an engine that never fires - because the
crank and the ignition disagree about when each cylinder is at the top. That failure is
invisible everywhere except one place: the torque it makes.

It happened twice. The first time the dyno graph showed negative torque at full throttle and
was dismissed as noise. The second time it was caught by eye, after another long recording.
Both were a V8 whose four shared crankpins had been generated as eight separate ones.

ESRecorder writes `<engine>.csv` beside the samples with `rpm,throttle,power_hp,torque_nm`,
so the question does not need an ear or a graph. A recording of three rpm points takes
seconds and answers it outright - so the rule is: generate, record a TINY set, check here,
and only then record properly.

    negative torque at full throttle    the engine is being motored, not running
    torque near zero                    it fires but produces nothing useful
    positive and shaped                 worth recording in full

With --against it also compares the torque curve to the one Automation gave the car, which
catches an engine that runs but is nothing like the one it claims to be.
"""
import csv
import io
import os
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import localpaths  # noqa: E402

RECORDINGS = os.path.join(localpaths.ESRECORDER, 'engines')
EXPORTS = localpaths.EXPORTS


def read_csv(path):
    """rpm -> {throttle: torque}, from whatever ESRecorder wrote."""
    out = {}

    with io.open(path, encoding='utf-8', errors='ignore') as fh:
        for row in csv.DictReader(fh):
            try:
                rpm = int(float(row['rpm']))
                throttle = float(row['throttle'])
                torque = float(row['torque_nm'])
                power = float(row['power_hp'])
            except (KeyError, TypeError, ValueError):
                continue

            out.setdefault(rpm, {})[throttle] = (torque, power)

    return out


def automation_curve(car):
    """The torque the car is supposed to make, from the exported power.lut."""
    path = os.path.join(EXPORTS, car, 'data', 'power.lut')
    pts = []

    if not os.path.isfile(path):
        return pts

    for line in io.open(path, encoding='utf-8', errors='ignore'):
        line = line.split(';')[0].strip()

        if '|' in line:
            a, b = line.split('|')[:2]
            try:
                pts.append((float(a), float(b)))
            except ValueError:
                pass

    return pts


def verdict(data):
    """What the numbers say, in the order the failures actually happen."""
    wot = [(rpm, v) for rpm, byt in sorted(data.items())
           for t, v in byt.items() if t > 50]

    if not wot:
        return 'NO DATA', 'nothing recorded at full throttle', []

    torques = [v[0] for _, v in wot]
    lo, hi = min(torques), max(torques)

    if hi <= 0:
        return ('DOES NOT RUN',
                'torque is negative everywhere at full throttle (%.1f to %.1f Nm) - the '
                'engine is being motored, not running. Check the crank against the '
                'ignition timing.' % (lo, hi), wot)

    if lo < 0:
        return ('PARTLY RUNS',
                'torque goes negative somewhere (%.1f to %.1f Nm), so it fires over part '
                'of the range only.' % (lo, hi), wot)

    if hi < 20:
        return ('RUNS BUT BARELY',
                'peak torque is only %.1f Nm - it fires, but produces almost nothing.'
                % hi, wot)

    return 'RUNS', 'torque %.1f to %.1f Nm at full throttle' % (lo, hi), wot


def main():
    args = [a for a in sys.argv[1:]]
    against = None

    if '--against' in args:
        i = args.index('--against')
        against = args[i + 1] if i + 1 < len(args) else None
        del args[i:i + 2]

    want = args[0] if args else ''

    if not os.path.isdir(RECORDINGS):
        print('no recordings at %s' % RECORDINGS)
        return 1

    found = [f for f in sorted(os.listdir(RECORDINGS))
             if f.lower().endswith('.csv') and want.lower() in f.lower()]

    if not found:
        print('no dyno csv matching %r in %s' % (want, RECORDINGS))
        return 1

    bad = 0

    for name in found:
        data = read_csv(os.path.join(RECORDINGS, name))
        state, why, wot = verdict(data)
        print('%-24s %-16s %s' % (name[:-4], state, why))

        if state != 'RUNS':
            bad += 1

        if wot:
            #: A handful of points across the range, so the shape is visible rather than
            #: just the extremes - a curve that peaks at idle is running backwards.
            step = max(1, len(wot) // 6)
            row = '   '.join('%d:%.0f' % (rpm, v[0]) for rpm, v in wot[::step][:6])
            print('     rpm:torque   %s' % row)

        if against:
            curve = automation_curve(against)

            if not curve:
                print('     (no power.lut for %r to compare against)' % against)
            else:
                theirs = max(t for _, t in curve)
                ours = max(v[0] for _, v in wot) if wot else 0.0
                print('     peak torque: engine-sim %.0f Nm, Automation %.0f Nm  (%.0f%%)'
                      % (ours, theirs, 100.0 * ours / theirs if theirs else 0))

    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
