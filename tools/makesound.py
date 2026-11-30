"""Generate the continuous car sounds that are noise rather than recordings.

    python makesound.py <output dir>

WHY GENERATE THESE. With a silent bank, every sound a car makes has to come from a loose file
the CSP script plays. Most of those are one-shots that want real recordings - a door, a horn,
a gear shift. Two are not: WIND and SKID are continuous, and AC modulates both every frame
from values it already knows. That makes them a poor fit for a recording and a good fit for
generation.

Wind especially. Wind noise IS filtered noise - that is not an approximation - and a recording
of it has to be looped and pitch-shifted as speed changes, which adds a loop seam and a rising
hiss that real wind does not have. Generating it avoids both.

Skid is the harder one and worth being honest about. Tyre squeal is NOT noise: the sound is
stick-slip oscillation of the carcass, which is strongly tonal and moves with slip and load.
Filtered noise alone gives hiss, and hiss reads as fake immediately. What is here is noise
under sharp resonances, which is the right shape - whether it is convincing is a question for
an ear, not for this file.

SEAMLESS BY CONSTRUCTION. Both are built in the frequency domain: a spectrum is shaped, given
random phase, and inverse-transformed. The result is exactly periodic over its length, so it
loops with no discontinuity at all - no crossfade, no seam to hide. A time-domain filter cannot
promise that, and a loop click is the one artefact that survives everything downstream.
"""
import argparse
import os
import wave

import numpy as np

RATE = 44100

#: Long enough that the ear does not hear the loop repeat, short enough to ship.
SECONDS = 4.0


def shaped_noise(seconds, shape, seed):
    """Noise with a given spectral shape, exactly periodic over its length.

    `shape` is called with an array of frequencies in Hz and returns a gain per frequency.
    """
    n = int(RATE * seconds)
    rng = np.random.default_rng(seed)

    freq = np.fft.rfftfreq(n, 1.0 / RATE)
    mag = shape(freq)

    #: Random phase is what makes it noise rather than an impulse; the magnitude alone
    #: decides the colour.
    phase = rng.uniform(0.0, 2.0 * np.pi, len(freq))
    spectrum = mag * np.exp(1j * phase)
    spectrum[0] = 0.0

    out = np.fft.irfft(spectrum, n)
    peak = np.max(np.abs(out))
    return out / peak if peak > 0 else out


def wind(seconds=SECONDS, seed=11):
    """Air rush past a moving car.

    Pink-ish rather than white - real airflow noise falls with frequency - with the very low
    end rolled off, because that region belongs to the engine and to road rumble and only
    muddies things here. The CSP script scales this with speed; the shape does not need to
    change with it.
    """
    def shape(f):
        g = np.zeros_like(f)
        live = f > 0
        #: -3 dB per octave is pink; airflow measures a little steeper than that.
        g[live] = f[live] ** -0.62
        #: high-pass at 90 Hz, gently, and a broad lift where wind is most audible
        g *= 1.0 / (1.0 + (90.0 / np.maximum(f, 1.0)) ** 4)
        g *= 1.0 + 0.55 * np.exp(-((np.log(np.maximum(f, 1.0)) - np.log(700.0)) ** 2) / 0.9)
        #: nothing useful above 12 kHz, and leaving it in just adds hiss
        g *= 1.0 / (1.0 + (np.maximum(f, 1.0) / 12000.0) ** 3)
        return g

    return shaped_noise(seconds, shape, seed)


def skid(seconds=SECONDS, seed=23):
    """Tyre squeal: stick-slip resonance over a bed of road noise.

    THE RESONANCES ARE THE SOUND. A squealing tyre rings, and the ringing is what
    distinguishes it from a hiss - four sharp peaks in the region real squeal occupies, with a
    broadband bed underneath for the scrub. The CSP script pitches the whole thing with slip,
    which moves the resonances together as they do in reality.
    """
    peaks = ((880.0, 60.0, 1.00),
             (1290.0, 55.0, 0.72),
             (1760.0, 45.0, 0.44),
             (2640.0, 34.0, 0.22))

    def shape(f):
        safe = np.maximum(f, 1.0)

        #: the scrub bed - broadband, tilted down, nothing below 200 Hz
        g = safe ** -0.45
        g *= 1.0 / (1.0 + (200.0 / safe) ** 5)
        g *= 1.0 / (1.0 + (safe / 9000.0) ** 3)
        g *= 0.30

        #: and the ring on top
        for centre, q, level in peaks:
            width = centre / q
            g += level * np.exp(-((f - centre) ** 2) / (2.0 * width ** 2))

        return g

    return shaped_noise(seconds, shape, seed)


def turbo(seconds=SECONDS, seed=41):
    """The spool whistle of a turbocharger.

    A COMPRESSOR SINGS. The blades pass the housing at a rate set by shaft speed, and what
    comes out is a strong tone with a couple of harmonics over a bed of rushing air. It is
    much more tonal than a tyre and much less than a siren, which is why this synthesises
    convincingly where the skid did not - there is a real tone to aim at rather than the
    absence of one.

    Written at a nominal pitch and PITCHED BY BOOST in the script, so the loop only has to
    carry the character. Real spool changes timbre as well as pitch, but pitch is most of it.

    IT IS MOSTLY AIR, and that took three failed attempts to accept. The first version was a
    2400 Hz tone at Q 40 with harmonics at 4800 and 7200 over almost no noise - 69% of its
    energy inside 1% of the spectrum, which is a siren rather than a compressor. It read as
    too loud at every level it was tried at, including one THIRD of where it started and
    half the level of the supercharger whine that had already been approved. Turning it down
    further was never going to fix it: the fault was that a narrow tone in the 2-5 kHz band,
    where hearing is at its sharpest, cuts through whatever it is set to.
    """
    #: HALFWAY BACK, on the ear's say-so. Broadening it to Q 9 fixed the piercing quality and
    #: went too far the other way - it had lost the note that makes a turbo recognisable. So
    #: these sit between the two, and the two measures below are what "between" was set by:
    #:
    #:                    centroid   energy in the top 1% of bins
    #:      first version   3318 Hz            69%   piercing
    #:      the correction  1990 Hz            51%   too airy
    #:      here            2600 Hz            59%
    #:
    #: Peak WIDTH is what moves the second number; the centre frequencies barely touch it.
    peaks = ((2150.0, 15.0, 1.00),
             (4300.0, 11.0, 0.24),
             (6450.0, 8.0, 0.08))

    def shape(f):
        safe = np.maximum(f, 1.0)

        #: the air being moved, still most of the sound
        g = safe ** -0.5
        g *= 1.0 / (1.0 + (470.0 / safe) ** 3.5)
        g *= 1.0 / (1.0 + (safe / 10000.0) ** 3)
        g *= 0.40

        for centre, q, level in peaks:
            width = centre / q
            g += level * np.exp(-((f - centre) ** 2) / (2.0 * width ** 2))

        return g

    return shaped_noise(seconds, shape, seed)


def whine(seconds=SECONDS, seed=53):
    """A supercharger, which is a different animal to a turbo.

    Belt driven, so it turns with the engine and is there from idle - no lag, no blow-off, and
    the pitch tracks RPM rather than boost. A Roots blower's note is dominated by the lobes
    passing, giving a hard, buzzy tone with strong harmonics rather than the turbo's airy
    whistle - so this has more harmonics, all sharper, and much less noise underneath.

    THE FUNDAMENTAL IS THE LOBE-PASSING FREQUENCY, which is a real quantity rather than a
    matter of taste:

        lobes x blower rpm / 60,  blower rpm = pulley ratio x engine rpm

    A three-lobe Roots on a 2:1 pulley is 3 x 2 x 6000 / 60 = 600 Hz at 6000 engine rpm. This
    was first written at 1200 Hz and then pitched up another 40% by the script, which put it
    near 1700 Hz - close to three times too high, and it sounded it. NOMINAL is the engine
    speed this sample represents, so the script can pitch it by rpm against a fixed reference
    instead of against a limiter that differs per car.
    """
    peaks = ((600.0, 55.0, 1.00),
             (1200.0, 50.0, 0.62),
             (1800.0, 42.0, 0.34),
             (2400.0, 36.0, 0.18),
             (3000.0, 30.0, 0.09))

    def shape(f):
        safe = np.maximum(f, 1.0)
        g = safe ** -0.6
        g *= 1.0 / (1.0 + (400.0 / safe) ** 4)
        g *= 1.0 / (1.0 + (safe / 10000.0) ** 3)
        g *= 0.10

        for centre, q, level in peaks:
            width = centre / q
            g += level * np.exp(-((f - centre) ** 2) / (2.0 * width ** 2))

        return g

    return shaped_noise(seconds, shape, seed)


def whine_screw(seconds=SECONDS, seed=59):
    """A twin-screw blower, which is the one people mean by "supercharger whine".

    Helical rotors that COMPRESS internally rather than just shifting slugs of air, so the
    note is far purer than a Roots' - a clear tone rather than a buzz - and higher, because
    the male rotor turns faster and meshes continuously instead of in lobes.

    Same arithmetic as the Roots, different machine: a 3-lobe male rotor on a 3.2:1 drive is
    3 x 3.2 x 6000 / 60 = 960 Hz at 6000 engine rpm. Rounded to 1000. The harmonics fall away
    faster than a Roots' and there is very little noise underneath, which is what "pure"
    means here.
    """
    peaks = ((1000.0, 90.0, 1.00),
             (2000.0, 80.0, 0.45),
             (3000.0, 70.0, 0.17),
             (4000.0, 60.0, 0.06))

    def shape(f):
        safe = np.maximum(f, 1.0)
        #: a third of the Roots' noise bed - this is a tone, not a buzz
        g = safe ** -0.6
        g *= 1.0 / (1.0 + (500.0 / safe) ** 4)
        g *= 1.0 / (1.0 + (safe / 10000.0) ** 3)
        g *= 0.035

        for centre, q, level in peaks:
            width = centre / q
            g += level * np.exp(-((f - centre) ** 2) / (2.0 * width ** 2))

        return g

    return shaped_noise(seconds, shape, seed)


def whine_centrifugal(seconds=SECONDS, seed=61):
    """A centrifugal blower, which is a turbo's compressor turned by a belt.

    So it does not whine at all in the Roots sense - it WHISTLES, high and thin, and the
    pitch climbs steeply because a centrifugal's boost goes with the square of shaft speed
    rather than staying flat.

    The blades pass much faster than any lobe: an impeller on a 2.5:1 pulley through a 3.4:1
    internal step-up turns about 8.5 times crank speed, so at 6000 rpm it is past 50,000 rpm.
    Full blade-passing frequency lands above 10 kHz, which is thinner than these actually
    sound - the audible tone in a recording sits lower, so this is built around 3 kHz with
    the higher orders left in but falling away.
    """
    #: BROADENED, on the turbo's evidence rather than on this car being listened to twice.
    #: The first version was 3803 Hz at 76% of its energy inside 1% of the spectrum - worse
    #: on both counts than the turbo profile that was rejected three times at levels down to
    #: half the approved one. A narrow tone up here cuts through whatever it is set to.
    #:
    #: Still the most tonal and the highest of the three blowers, which is right: this one IS
    #: a whistle where a Roots is a buzz. 3420 Hz and 64%, against the turbo's 2598 and 59%.
    peaks = ((2900.0, 22.0, 1.00),
             (5800.0, 15.4, 0.22),
             (8700.0, 11.0, 0.07))

    def shape(f):
        safe = np.maximum(f, 1.0)
        #: more air noise than either positive-displacement blower - it moves air fast, and
        #: that rush is part of the sound rather than something under it
        g = safe ** -0.45
        g *= 1.0 / (1.0 + (850.0 / safe) ** 3.5)
        g *= 1.0 / (1.0 + (safe / 12000.0) ** 3)
        g *= 0.30

        for centre, q, level in peaks:
            width = centre / q
            g += level * np.exp(-((f - centre) ** 2) / (2.0 * width ** 2))

        return g

    return shaped_noise(seconds, shape, seed)


def blowoff(seconds=0.45, seed=67):
    """The dump valve when the throttle shuts. A one-shot, not a loop.

    Pressurised air let go through a small opening: broadband, bright, and decaying fast. The
    decay is the whole character - a blow-off that sustains sounds like a leak.
    """
    n = int(RATE * seconds)

    def shape(f):
        safe = np.maximum(f, 1.0)
        g = safe ** -0.35
        g *= 1.0 / (1.0 + (700.0 / safe) ** 5)
        g *= 1.0 / (1.0 + (safe / 9000.0) ** 2)
        #: a loose resonance around 1.8 kHz gives it a note rather than pure hiss
        g += 0.55 * np.exp(-((f - 1800.0) ** 2) / (2.0 * (1800.0 / 8.0) ** 2))
        return g

    out = shaped_noise(seconds, shape, seed)

    #: fast attack, exponential fall - and a short flutter at the start, which is what a
    #: compressor surging against a closed throttle actually does
    t = np.arange(n) / float(RATE)
    envelope = np.exp(-t / 0.10) * (1.0 - np.exp(-t / 0.004))
    flutter = 1.0 + 0.35 * np.sin(2.0 * np.pi * 22.0 * t) * np.exp(-t / 0.06)
    out = out[:n] * envelope * flutter
    return out


def flutter(seconds=0.55, seed=71):
    """Compressor surge - the stuttering a turbo makes against a shut throttle.

    NOT A BLOW-OFF. A blow-off valve VENTS the pressure, giving one clean whoosh. Surge is
    what happens when it cannot get out: the flow through the compressor breaks down and
    reverses, recovers, and breaks down again, several times a second. That repeated
    stalling is the sound, so the modulation IS the character rather than a texture on top -
    which is why this is built as a carrier being chopped rather than as noise with a filter.

    Around 20 Hz. Surge frequency depends on the volume of pipework downstream and runs from
    roughly 10 to 30 Hz on a car-sized system; the middle of that is close enough given
    nothing tells us the plenum volume.
    """
    n = int(RATE * seconds)

    def shape(f):
        safe = np.maximum(f, 1.0)
        #: broader and lower than a blow-off - this is air stalling in the housing rather
        #: than escaping through a small opening
        g = safe ** -0.4
        g *= 1.0 / (1.0 + (400.0 / safe) ** 4)
        g *= 1.0 / (1.0 + (safe / 7000.0) ** 2)
        g += 0.45 * np.exp(-((f - 1100.0) ** 2) / (2.0 * (1100.0 / 6.0) ** 2))
        return g

    out = shaped_noise(seconds, shape, seed)
    t = np.arange(n) / float(RATE)

    #: the stall itself: a hard 20 Hz gate, sharpened so each pulse has an attack rather
    #: than being a smooth wobble
    pulse = (0.5 + 0.5 * np.sin(2.0 * np.pi * 20.0 * t - np.pi / 2.0)) ** 2.2
    envelope = np.exp(-t / 0.22) * (1.0 - np.exp(-t / 0.006))
    return out[:n] * envelope * (0.12 + 0.88 * pulse)


def write_wav(path, samples, peak=0.89):
    data = samples / max(np.max(np.abs(samples)), 1e-9) * peak

    with wave.open(path, 'wb') as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes((np.clip(data, -1, 1) * 32767).astype('<i2').tobytes())


def describe(samples):
    spec = np.abs(np.fft.rfft(samples))
    freq = np.fft.rfftfreq(len(samples), 1.0 / RATE)
    p = spec ** 2
    centroid = (freq * p).sum() / p.sum()
    #: how cleanly it loops: the step across the seam against the typical step
    seam = abs(samples[0] - samples[-1])
    step = np.mean(np.abs(np.diff(samples)))
    return centroid, seam / max(step, 1e-9)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out')
    ap.add_argument('--seconds', type=float, default=SECONDS)
    args = ap.parse_args()

    out = os.path.abspath(args.out)

    if not os.path.isdir(out):
        os.makedirs(out)

    #: The blow-off keeps its own length - it is a one-shot, and stretching it to the loop
    #: length turns a valve into a leak.
    for name, fn, loops in (('wind', wind, True), ('skid', skid, True),
                            ('turbo', turbo, True), ('whine', whine, True),
                            ('whine_screw', whine_screw, True),
                            ('whine_centrifugal', whine_centrifugal, True),
                            ('blowoff', blowoff, False),
                            ('flutter', flutter, False)):
        samples = fn(args.seconds) if loops else fn()
        path = os.path.join(out, name + '.wav')
        write_wav(path, samples)
        centroid, seam = describe(samples)
        print('%-8s %.2f s  centroid %5.0f Hz  %s'
              % (name, len(samples) / float(RATE), centroid,
                 ('loop seam %.2f x the typical step' % seam) if loops
                 else 'one-shot, not looped'))

    print('-> %s' % out)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
