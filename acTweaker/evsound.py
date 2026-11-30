"""Synthesise the noise an electric car makes, as a set enginesound.install can consume.

    python evsound.py <output dir> [--limiter 14286]

WHY THIS EXISTS. The engine sound job runs AngeTheGreat's Engine Simulator, and that simulates
COMBUSTION - cylinders, bore, stroke, exhaust. There is no arrangement of those parts that makes
the noise of an electric motor, so an electric car cannot go through that route at all. It was
the one part of the electric conversion left knowingly wrong.

WHAT AN ELECTRIC CAR ACTUALLY SOUNDS LIKE, and why it can be synthesised when an engine cannot.
An engine's note is the sum of discrete combustion events and the resonances of the pipework
carrying them away; that is genuinely hard, which is why a whole simulator exists for it. A motor
is the opposite: a small number of pure tones whose frequency is exactly proportional to shaft
speed, from the reduction gear's teeth meshing and the motor's own poles passing. The rest is
inverter switching and bearing noise, which is broadband and quiet. Tones and hiss are
arithmetic.

SO THE WHOLE SOUND IS ORDERS. An "order" is cycles per revolution of the shaft, and it is the
right unit because it does not change with speed - a 23-tooth pinion is order 23 whether the car
is doing walking pace or its top end, and the frequency is just `rpm / 60 * order`. That single
fact is what makes this loop perfectly: choose a buffer holding a WHOLE NUMBER OF REVOLUTIONS and
every integer order in it completes a whole number of cycles, so the join is seamless with no
crossfade, no click, and no window that would dull the tone.

The hiss is built from integer orders too - a hundred of them at scattered phases - rather than
from a random generator, for exactly the same reason. Real noise would not loop.

WHAT IT WRITES. One `.wav` per rpm point, named so `enginesound.Source` recognises the speed, in
the same shape a recording session produces - so everything downstream is reused unchanged: the
blend script, the volume handling, the ext_config registration. This module only makes the sound;
it does not know anything about installing it.
"""
import io
import math
import os
import struct
import sys

import enginesound

#: Loud enough to sit under the tyre and wind noise without drowning them. The set is normalised
#: as a whole downstream, so this is only the shape between points, not the final level.
SAMPLE_RATE = 44100

#: THE TONES, as (order, amplitude, how much the amplitude grows with load).
#:
#: Order 14 is the reduction gear - a single-stage EV drive runs a pinion in the teens or low
#: twenties - and its mesh is the sound people identify as "electric car". 28 and 42 are its
#: harmonics. Order 5 is the motor's own pole passing, low and strong, and it is what gives the
#: sound a body rather than leaving it a whistle.
#:
#: THE FUNDAMENTAL WAS 23 AND IT WAS PAINFUL. Human hearing peaks between 2 and 5 kHz, and at
#: order 23 the LOUDEST tone in the sound swept 1150 Hz to 5476 Hz - straight through that band
#: and staying there for most of the rev range, with its harmonics reaching 16 kHz. At 14 the
#: mesh sweeps 700 Hz to 3333 Hz instead, so it crosses the sensitive region rather than living
#: in it, and the harmonics land where the tilt below can take them down.
#:
#: Under load a motor whines HARDER and BRIGHTER - more torque through the same teeth - so the
#: harmonics gain more than the fundamental. That is the third number.
ORDERS = (
    (5,  0.55, 0.30),
    (14, 1.00, 0.55),
    (28, 0.30, 0.80),
    (42, 0.10, 0.95),
)

#: Inverter switching and bearings: broad, quiet, and brighter under load. Built from integer
#: orders so it loops like everything else.
#:
#: THE LEVEL IS PER PARTIAL AND THERE ARE A HUNDRED OF THEM. At 0.035 each they summed to about
#: 0.35 against a 1.00 fundamental - a third of the whole sound, all of it above 6 kHz, which is
#: most of why the first version was unbearable. Written per partial, so read it as
#: `level x sqrt(count)` and not as a level.
HISS_ORDERS = range(90, 300, 3)
HISS_LEVEL = 0.010

#: How much louder a motor is pulling than coasting. Modest: most of the difference a driver
#: hears is the sound getting brighter, not bigger.
LOAD_GAIN = 0.18


#: WHAT A STOPPED ELECTRIC CAR SOUNDS LIKE: nothing. There is no idle, because there is nothing
#: turning over waiting to be asked - that is the single most recognisable thing about sitting in
#: one, and the first version got it exactly wrong.
#:
#: It floored at 0.35, so the car whined at 45% of its mid-range level while parked. That number
#: was written for an ENGINE, which really does idle audibly, and it survived into a machine that
#: does not idle at all.
#:
#: THE PHYSICS CANNOT HELP HERE, which is why the sound has to. `data/engine.ini` carries
#: `MINIMUM=1000` because AC needs a floor or it tries to stall a car that cannot stall - so as
#: far as the game is concerned the motor IS spinning at a standstill. It is the right thing for
#: the physics and a lie to the ear, and the ear is the one that gets corrected.
#:
#: So the level is referenced to that idle rather than to zero: silence at and below it, rising
#: from there. At 1000 rpm in first this car is doing about 9 km/h, and a real electric car at
#: walking pace is faint but not silent, so the floor is a whisper rather than a true zero.
IDLE_LEVEL = 0.02

#: Only used when a car does not state its own. Every car this exporter writes does.
DEFAULT_IDLE_RPM = 1000.0


def _speed_gain(rpm, limiter, idle):
    """How loud the drive is at this speed, with a stopped car making next to nothing."""
    if limiter <= idle:
        return 1.0

    above = (rpm - idle) / float(limiter - idle)

    if above <= 0.0:
        return IDLE_LEVEL

    if above > 1.0:
        above = 1.0

    return IDLE_LEVEL + (1.0 - IDLE_LEVEL) * above ** 0.7


#: Long enough that the ear does not hear the loop, short enough to keep the set small.
TARGET_SECONDS = 0.75

#: Nothing above this is written: it is inaudible to most people, and near Nyquist an order
#: would alias down into the middle of the sound as a tone that does not belong there.
MAX_HZ = 0.45 * SAMPLE_RATE

#: HIGH NOTES HAVE TO FALL AWAY, and the first version had no such thing - a partial at 16 kHz
#: was written exactly as loud as one at 800 Hz. Nothing in the world behaves that way: a motor
#: sits inside a case, inside a car, some distance from the ear, and every one of those takes the
#: top off. Without it the sound is not a motor, it is a summed harmonic series, and it is
#: exhausting to listen to.
#:
#: A single-pole tilt, which is what a soft enclosure does. The knee is low because the point is
#: to keep energy OUT of 2-5 kHz where the ear is sharpest, not merely to trim the inaudible top.
TILT_KNEE_HZ = 1100.0
TILT_POWER = 1.25


def _tilt(hz):
    """How much of a partial at this frequency survives the car it is inside."""
    return 1.0 / (1.0 + (hz / TILT_KNEE_HZ) ** TILT_POWER)


def _phase_for(order):
    """A fixed, scattered phase per order.

    Deliberately not random: the same rpm point must produce the same file every run, or two
    recordings of the same car differ for no reason anybody can hear. This is a hash, not a
    generator - it just needs to spread the orders out so they do not all start at zero and
    sum into one loud click at the start of the loop.
    """
    return (order * 2.399963) % (2.0 * math.pi)


def is_electric(car):
    """Does this car have a motor rather than an engine?

    Read from `extension/engine_sound.ini`, which the exporter writes for exactly this job and
    which states the machine before it describes anything about it. Not inferred from the
    physics: a one-gear car with a flat torque curve is a plausible guess and a guess is not
    what should decide whether a car gets combustion audio.
    """
    path = os.path.join(car, 'extension', 'engine_sound.ini')

    if not os.path.isfile(path):
        return False

    section = None

    for line in io.open(path, encoding='utf-8', errors='replace').read().split('\n'):
        line = line.split(';')[0].strip()

        if line.startswith('['):
            section = line.strip('[]').upper()
        elif section == 'MOTOR' and line.upper().startswith('TYPE'):
            return line.split('=', 1)[-1].strip().lower() == 'electric'

    return False


def spectrum(rpm, loaded):
    """Every partial in the sound, as (hz, amplitude, phase).

    Split out from `render` so the balance can be asked about EXACTLY rather than measured off
    the rendered wave. That distinction mattered: the first attempt to check brightness probed
    the output on a geometric grid of frequencies, and since this sound is discrete TONES rather
    than a continuous spectrum, the probes mostly fell between them and reported a set that was
    painfully bright as almost clean. When you know where the energy is, do not go looking.
    """
    fundamental = rpm / 60.0
    load = 1.0 if loaded else 0.0
    out = []

    for order, base, load_gain in ORDERS:
        hz = fundamental * order

        if hz <= MAX_HZ:
            out.append((hz, base * (1.0 + load_gain * load) * _tilt(hz), _phase_for(order)))

    for order in HISS_ORDERS:
        hz = fundamental * order

        if hz <= MAX_HZ:
            out.append((hz, HISS_LEVEL * (1.0 + 0.6 * load) * _tilt(hz), _phase_for(order)))

    return out


def read_idle(car):
    """The rpm AC holds the motor at when the car is stopped.

    Taken from the car rather than assumed, because it is the exact speed the sound has to be
    silent at - and it is the exporter's choice, not a constant of nature.
    """
    value = enginesound._ini_value(os.path.join(car, 'data', 'engine.ini'), 'MINIMUM')

    try:
        rpm = float(value)
    except (TypeError, ValueError):
        return DEFAULT_IDLE_RPM

    return rpm if 0.0 < rpm < 5000.0 else DEFAULT_IDLE_RPM


def render(rpm, limiter, loaded, rate=SAMPLE_RATE, idle=DEFAULT_IDLE_RPM):
    """One seamless loop of an electric drive turning at `rpm`.

    Returns a list of floats in -1..1. The length is a whole number of REVOLUTIONS, which is
    what makes every order in it close its own cycle exactly at the join.
    """
    if rpm <= 0:
        raise ValueError('rpm must be positive')

    #: Whole revolutions, so every integer order lands back where it started.
    revolutions = max(4, int(round(TARGET_SECONDS * rpm / 60.0)))
    duration = revolutions * 60.0 / rpm
    count = int(round(duration * rate))

    fundamental = rpm / 60.0
    load = 1.0 if loaded else 0.0
    gain = _speed_gain(rpm, float(limiter), idle)

    partials = spectrum(rpm, loaded)

    if not partials:
        return [0.0] * count

    out = [0.0] * count

    for hz, amplitude, phase in partials:
        step = 2.0 * math.pi * hz / rate

        for i in range(count):
            out[i] += amplitude * math.sin(step * i + phase)

    #: Normalised to a fixed headroom rather than to each file's own peak. The difference in
    #: level between rpm points IS the car getting louder as it speeds up, and normalising each
    #: file separately would delete exactly that - the same trap the recorded route documents.
    #:
    #: LOAD HAS TO SURVIVE THE SAME STEP. Adding load makes the sound brighter, which does not
    #: move the peak much, so normalising to a fixed peak quietly cancelled it out entirely and
    #: coasting and pulling came back at exactly the same level. Applied AFTER the normalisation,
    #: where it cannot be divided away again.
    peak = max(abs(v) for v in out) or 1.0
    scale = gain * 0.89 / peak * (1.0 + LOAD_GAIN * load)

    return [v * scale for v in out]


def rpm_points(limiter, count=10):
    """Where to sample the range.

    Closer together low down, because that is where the ear notices pitch changing and where
    the car spends most of its time; the top end is one long pull and needs fewer.
    """
    #: Above enginesound.RPM_MIN, or the lowest point is written and then thrown away as
    #: implausible - a file nobody hears and a rev range that starts higher than intended.
    lowest = max(enginesound.RPM_MIN + 20.0, limiter * 0.02)
    points = []

    for i in range(count):
        fraction = (i / float(count - 1)) ** 1.35
        points.append(int(round(lowest + (limiter - lowest) * fraction)))

    #: Duplicates at the bottom on a low-revving motor would write the same file twice.
    unique = []

    for value in points:
        if not unique or value > unique[-1]:
            unique.append(value)

    return unique


def _write_wav16(path, rate, floats):
    """16-bit PCM mono - the format CSP's loose-file audio is trusted with."""
    pcm = bytearray(len(floats) * 2)

    for i, v in enumerate(floats):
        s = int(v * 32767.0)

        if s > 32767:
            s = 32767
        elif s < -32768:
            s = -32768

        struct.pack_into('<h', pcm, i * 2, s)

    head = b'RIFF' + struct.pack('<I', 36 + len(pcm)) + b'WAVE'
    head += b'fmt ' + struct.pack('<IHHIIHH', 16, 1, 1, rate, rate * 2, 2, 16)
    head += b'data' + struct.pack('<I', len(pcm))

    io.open(path, 'wb').write(head + bytes(pcm))


def write_set(out_dir, limiter, log=print, points=None, idle=DEFAULT_IDLE_RPM):
    """Write a full set for a motor revving to `limiter`.

    Named `EV_<rpm>.wav` and `EV_<rpm>_P.wav` - the coasting and loaded pair, which is the shape
    `enginesound.Source.find_samples` looks for, so the recorded route's installer takes this
    without knowing it was synthesised.
    """
    if not os.path.isdir(out_dir):
        os.makedirs(out_dir)

    speeds = points or rpm_points(limiter)
    written = []

    for rpm in speeds:
        for suffix, loaded in (('', False), ('_P', True)):
            name = 'EV_%05d%s.wav' % (rpm, suffix)
            _write_wav16(os.path.join(out_dir, name), SAMPLE_RATE,
                         render(rpm, limiter, loaded, idle=idle))
            written.append(name)

        log('  %5d rpm  gear mesh %6.0f Hz' % (rpm, rpm / 60.0 * ORDERS[1][0]))

    log('%d files for a motor revving to %d, silent at its %.0f rpm idle'
        % (len(written), limiter, idle))
    return written


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    limiter = 14286

    for i, a in enumerate(sys.argv):
        if a == '--limiter' and i + 1 < len(sys.argv):
            limiter = int(sys.argv[i + 1])

    if not args:
        print(__doc__.strip().split('\n')[2].strip())
        return 1

    write_set(args[0], limiter)
    return 0


if __name__ == '__main__':
    sys.exit(main())
