"""Generate an exhaust impulse response from a car's own exhaust, instead of picking a preset.

    python makeir.py out.wav --volume 40 --muffling 3 --diameter 2.75

WHAT AN EXHAUST IR IS. engine-sim computes the pressure pulse at the exhaust valve and knows
nothing about what happens after it. The impulse response is the acoustic path from there to
the listener - the pipe, the chambers, the tailpipe - and convolving the two is what turns a
pressure pulse into something that sounds like a car. Measured off the five that ship with
ESRecorder:

    mild_exhaust          centroid  263 Hz   85% below  192 Hz   ~133 Hz resonance
    minimal_muffling_01   centroid 3142 Hz   85% below 5602 Hz   402 Hz + 2.3 kHz
    minimal_muffling_03   centroid 3333 Hz   85% below 4242 Hz   ~3.5 kHz

which is exactly what the physics says: a muffler is a low-pass with a strong resonance, an
open pipe is bright with higher modes. Short, mono, and decaying inside a quarter second.

WHY GENERATE ONE. The exporter currently picks one of five files off a ladder, so a car with
six silencer stages and one with three get the SAME response and differ only by two numeric
multipliers. A generated response is continuous in the car's own exhaust - resonance from the
silencer volume, decay and darkness from how much silencing there is - which is a better model
than five rungs. That it also removes a redistributed asset is a side effect, not the point.

WHAT THIS IS NOT. It is not a recording of a real exhaust and does not claim to be. It is a
resonator bank under an exponential decay, which is the same shape the measured files have.
"""
import argparse
import math
import wave

import numpy as np
from scipy.signal import lfilter

RATE = 44100
SPEED_OF_SOUND = 343.0


def resonator(x, freq, q, rate=RATE):
    """One damped resonance, as a two-pole bandpass."""
    w = 2.0 * math.pi * freq / rate
    alpha = math.sin(w) / (2.0 * q)
    return lfilter([alpha, 0.0, -alpha],
                   [1.0 + alpha, -2.0 * math.cos(w), 1.0 - alpha], x)


def lowpass(x, cutoff, poles=3, rate=RATE):
    """A gentle one-pole low-pass, applied repeatedly for a steeper skirt."""
    a = math.exp(-2.0 * math.pi * cutoff / rate)

    for _ in range(poles):
        x = lfilter([1.0 - a], [1.0, -a], x)

    return x


def exhaust_ir(silencer_litres, muffling, diameter_inches, seed=7):
    """An impulse response for this exhaust.

    THE SHAPE CAME FROM FITTING, not from taste, and it took two rounds because the first
    fit optimised the wrong thing.

    Round one matched the ENERGY SHARE per band, and produced something judged muffled
    against the stock file. That is a fair verdict and the fit was at fault: high frequencies
    carry very little of an exhaust's energy and a great deal of its clarity, so matching
    percentages weights them at almost nothing. The filter came out at 777 Hz with three
    cascaded poles, which buries everything above a kilohertz.

    Round two matched in DECIBELS across octave bands, which weights a quiet band the way an
    ear does. It moved the low-pass to 2.7 kHz with a SINGLE pole - the slope mattered more
    than the corner - and the result tracks the stock file across the whole range:

        band        60-120  120-240  240-480  480-960  1-2k   2-4k   4-8k
        stock (dB)    -8.5     -1.8    -13.0    -14.3  -15.9  -19.7  -24.2
        fitted (dB)   -5.6     -3.4     -8.9    -11.6  -17.3  -16.9  -23.0

    One SHARP resonance still carries the sound; what changed is that the top is no longer
    thrown away. The mappings below pass through this fitted point at the car it was fitted
    on - a 40 litre silencer with three stages - and move from there with the car's own
    exhaust.
    """
    volume = max(5.0, float(silencer_litres))
    muffling = max(0.0, float(muffling))
    bore = max(1.0, float(diameter_inches))

    #: Helmholtz behaviour: a bigger box rings lower. 40 litres gives 129 Hz.
    f0 = 816.0 / math.sqrt(volume)

    #: More silencing means a sharper, more selective resonator, a lower corner, a longer
    #: tail and less edge - all four move together on a real exhaust.
    q0 = 5.0 + 1.5 * muffling
    cutoff = 10500.0 * math.exp(-0.45 * muffling)
    edge = 3200.0 * math.exp(-0.20 * muffling)
    decay = 0.028 + 0.006 * muffling

    #: A wider pipe stays a little brighter at the same silencing.
    edge *= 0.85 + 0.06 * bore

    n = int(RATE * decay * 4.5)
    rng = np.random.default_rng(seed)

    #: An impulse plus a very short noise burst - the impulse gives the resonator something
    #: to ring on, the burst gives the tail density so it does not sound plucked.
    x = np.zeros(n)
    x[0] = 1.0
    burst = int(RATE * 0.004)
    x[:burst] += rng.normal(0.0, 0.35, burst) * np.linspace(1.0, 0.0, burst)

    y = resonator(x, f0, q0)
    y += resonator(x, f0 * 2.66, 1.9) * 0.02
    y += resonator(x, min(edge, RATE * 0.4), 2.6) * 0.04

    #: ONE POLE, not three. Three buried the top and made this sound muffled next to the
    #: stock response - the slope was the fault rather than the corner frequency.
    y = lowpass(y, cutoff, poles=1)

    t = np.arange(n) / float(RATE)
    y *= np.exp(-6.9078 * t / decay)

    peak = np.max(np.abs(y))
    return y / peak * 0.94 if peak > 0 else y


def write_wav(path, samples, rate=RATE):
    data = np.clip(samples, -1.0, 1.0)
    ints = (data * 32767.0).astype('<i2')

    with wave.open(path, 'wb') as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(ints.tobytes())


def describe(samples, rate=RATE):
    spec = np.abs(np.fft.rfft(samples))
    freq = np.fft.rfftfreq(len(samples), 1.0 / rate)
    p = spec ** 2
    centroid = (freq * p).sum() / p.sum()
    cum = np.cumsum(p) / p.sum()
    return centroid, freq[np.searchsorted(cum, 0.85)], len(samples) / float(rate)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out')
    ap.add_argument('--volume', type=float, default=40.0, help='silencer volume, litres')
    ap.add_argument('--muffling', type=float, default=3.0, help='silencing stages')
    ap.add_argument('--diameter', type=float, default=2.75, help='exhaust bore, inches')
    args = ap.parse_args()

    ir = exhaust_ir(args.volume, args.muffling, args.diameter)
    write_wav(args.out, ir)
    centroid, roll, length = describe(ir)
    print('%s  %.3f s  centroid %.0f Hz  85%% below %.0f Hz'
          % (args.out, length, centroid, roll))


if __name__ == '__main__':
    main()
