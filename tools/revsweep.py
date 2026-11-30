"""Turn a folder of per-rpm samples into a continuous rev, so a car can be judged offline.

    python revsweep.py <folder of samples> out.wav [--limiter 4000]

WHY. Samples recorded at fixed rpm tell you almost nothing by ear. An engine is judged on how
it moves - the way it hardens coming on cam, whether the note thins out at the top, whether a
V8 burbles - and none of that is audible in six separate steady tones with gaps between them.
Playing them one after another was how the first impulse response comparison was presented and
it was, fairly, called hard to tell anything from.

This does offline exactly what the generated CSP script does in the car: keeps one looping
event per recorded rpm, pitches each toward the rpm actually wanted, and crossfades between
the two nearest. So the result is not an approximation of what the car will sound like - it is
the same construction, and a fault heard here is a fault that will be in the car.

The one thing it cannot show is what Assetto Corsa does afterwards: distance rolloff, the
cabin multiplier, and whatever else CSP applies on the way to the speakers.
"""
import argparse
import os
import re
import sys
import wave

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                '..', 'acTweaker'))
from enginesound import _whole_cycles                              # noqa: E402

RATE = 44100

#: The same shape as the installer's, so a set auditioned here is at the loudness it installs
#: at rather than at whatever the recorder happened to produce.
TARGET_PEAK = 0.89


def load_samples(folder):
    """Every wav in the folder that carries an rpm, at full throttle where marked."""
    found = {}

    for name in sorted(os.listdir(folder)):
        if not name.lower().endswith('.wav'):
            continue

        numbers = re.findall(r'(?<!\d)(\d{3,5})(?!\d)', name)

        if not numbers:
            continue

        rpm = int(numbers[0])

        #: A trailing 0 is the coasting take; this wants the engine pulling.
        if len(numbers) > 1 and numbers[1] == '0':
            continue

        if not 200 <= rpm <= 20000:
            continue

        with wave.open(os.path.join(folder, name)) as w:
            data = np.frombuffer(w.readframes(w.getnframes()), dtype='<i2').astype(np.float64)

            if w.getnchannels() == 2:
                data = data[0::2]

        #: TRIMMED THE WAY THE INSTALLER TRIMS. Every source here is looped, and a recorder
        #: hands back a round duration rather than a musical one - two seconds at 4000 rpm is
        #: 66.67 engine cycles, so the loop restarts two thirds of the way through a cycle
        #: and the waveform jumps. Measured on a fresh recording, that jump is up to 114
        #: times the typical step between samples, which is heard as clicking.
        #:
        #: Reusing enginesound's own function rather than writing a second one, so this
        #: auditions what the car will actually play. Skipping it made an impulse response
        #: comparison sound like it was clicking when the fault was entirely in this tool.
        found[rpm] = _whole_cycles(data / 32768.0, RATE, rpm, 1)

    return dict(sorted(found.items()))


def rev_curve(low, high, rise=4.0, hold=0.6, fall=3.0):
    """Idle to the limiter and back, in rpm per output sample.

    GEOMETRIC, not linear, because rpm is heard as a ratio - a linear ramp spends most of its
    time near the top and rushes the bottom, which is where an engine's character is.
    """
    n_rise, n_hold, n_fall = (int(RATE * rise), int(RATE * hold), int(RATE * fall))
    up = low * (high / low) ** np.linspace(0.0, 1.0, n_rise)
    flat = np.full(n_hold, high)
    down = high * (low / high) ** np.linspace(0.0, 1.0, n_fall)
    return np.concatenate([up, flat, down])


def synthesise(samples, rpm_at):
    """Play the set at a moving rpm, crossfading the two nearest recordings.

    Each source keeps its own phase, advanced by how far it is being pitched, and loops. That
    is what the script in the car does; doing anything cleverer here would be auditioning
    something the car will not play.
    """
    rpms = np.array(sorted(samples))
    out = np.zeros(len(rpm_at))

    for i, rpm in enumerate(rpms):
        src = samples[rpm]

        #: Weight falls to zero at the neighbouring recordings, in log rpm - so a sample is
        #: only ever heard near the rpm it was recorded at.
        lo = rpms[i - 1] if i > 0 else rpm / 1.6
        hi = rpms[i + 1] if i + 1 < len(rpms) else rpm * 1.6
        w = np.where(rpm_at < rpm,
                     (np.log(rpm_at) - np.log(lo)) / (np.log(rpm) - np.log(lo)),
                     (np.log(hi) - np.log(rpm_at)) / (np.log(hi) - np.log(rpm)))
        w = np.clip(w, 0.0, 1.0)

        if not np.any(w > 0.001):
            continue

        #: Pitch: playing a recording made at `rpm` back at `rpm_at` means reading it that
        #: many times faster, and the phase has to accumulate because the rate is moving.
        phase = np.cumsum(rpm_at / float(rpm))
        idx = np.mod(phase, len(src))
        left = np.floor(idx).astype(np.int64)
        frac = idx - left
        right = np.mod(left + 1, len(src))
        out += w * (src[left] * (1.0 - frac) + src[right] * frac)

    #: Overlapping crossfades sum to roughly one, but not exactly; normalise the whole sweep
    #: rather than per moment, which would flatten the engine getting louder with revs.
    peak = np.max(np.abs(out))
    return out / peak * TARGET_PEAK if peak > 0 else out


def write_wav(path, samples):
    with wave.open(path, 'wb') as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes((np.clip(samples, -1, 1) * 32767).astype('<i2').tobytes())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('folder')
    ap.add_argument('out')
    ap.add_argument('--limiter', type=float, default=0.0)
    ap.add_argument('--idle', type=float, default=0.0)
    args = ap.parse_args()

    samples = load_samples(args.folder)

    if len(samples) < 4:
        raise SystemExit('only %d usable samples in %s' % (len(samples), args.folder))

    rpms = sorted(samples)
    low = args.idle or rpms[0]
    high = args.limiter or rpms[-1]

    curve = rev_curve(low, high)
    out = synthesise(samples, curve)
    write_wav(args.out, out)
    print('%s  %d samples, %.0f-%.0f rpm, %.1f s'
          % (args.out, len(samples), low, high, len(out) / float(RATE)))


if __name__ == '__main__':
    main()
