"""Check the electric motor sound.

    python test_evsound.py

WHY. The sound is arithmetic, so it can be checked as arithmetic - which is worth doing because
the two ways it can be wrong are both silent failures on paper and obvious ones through speakers:

  the loop      a buffer that is not a whole number of revolutions clicks once per repeat, and
                at a few hundred milliseconds per loop that is a rattle, not a tick
  the pitch     the whole point is that frequency tracks shaft speed exactly; a tone at the
                wrong order is a motor of the wrong size and no amount of listening tells you
                by how much

The third check is the one that matters most and needs no ear at all: that `enginesound`, which
was written to consume RECORDINGS, accepts this set without being told it was synthesised.
"""
import math
import os
import shutil
import struct
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import enginesound                                                    # noqa: E402
import evsound                                                        # noqa: E402


def read_wav(path):
    raw = open(path, 'rb').read()

    assert raw[:4] == b'RIFF' and raw[8:12] == b'WAVE', 'not a RIFF/WAVE file'

    pos, fmt, data = 12, None, None

    while pos + 8 <= len(raw):
        cid = raw[pos:pos + 4]
        size = struct.unpack('<I', raw[pos + 4:pos + 8])[0]
        body = raw[pos + 8:pos + 8 + size]

        if cid == b'fmt ':
            fmt = struct.unpack('<HHIIHH', body[:16])
        elif cid == b'data':
            data = body

        pos += 8 + size + (size & 1)

    tag, channels, rate, _bps, _align, bits = fmt
    samples = [struct.unpack_from('<h', data, i * 2)[0] / 32768.0
               for i in range(len(data) // 2)]

    return {'tag': tag, 'channels': channels, 'rate': rate, 'bits': bits,
            'samples': samples}


def goertzel(samples, rate, hz):
    """Energy at one frequency. A whole DFT is not needed to ask about one bin."""
    n = len(samples)
    k = 2.0 * math.cos(2.0 * math.pi * hz / rate)
    s1 = s2 = 0.0

    for v in samples:
        s0 = v + k * s1 - s2
        s2, s1 = s1, s0

    return (s1 * s1 + s2 * s2 - k * s1 * s2) / n


def check_format(path):
    print('format')
    wav = read_wav(path)
    bad = 0

    print('  %s: %d Hz, %d-bit, %d channel, %.3f s'
          % (os.path.basename(path), wav['rate'], wav['bits'], wav['channels'],
             len(wav['samples']) / float(wav['rate'])))

    if (wav['tag'], wav['channels'], wav['bits']) != (1, 1, 16):
        print('  FAIL: not 16-bit mono PCM')
        bad += 1

    if wav['rate'] != evsound.SAMPLE_RATE:
        print('  FAIL: sample rate %d' % wav['rate'])
        bad += 1

    return bad


def check_loop():
    """The join must be as smooth as any other point in the wave.

    Measured as the step from the last sample back to the first, against the largest step
    found anywhere inside the buffer. A seamless loop's join is unremarkable; a bad one is
    the biggest jump in the file by a wide margin.
    """
    print('\nloop join')
    bad = 0

    for rpm in (900, 4000, 14286):
        floats = evsound.render(rpm, 14286, False)
        inside = max(abs(floats[i + 1] - floats[i]) for i in range(len(floats) - 1))
        join = abs(floats[0] - floats[-1])
        ratio = join / inside if inside else 0.0

        print('  %5d rpm  join step %.5f against %.5f inside  (%.2fx)'
              % (rpm, join, inside, ratio))

        if ratio > 1.5:
            print('  FAIL: the loop join is the biggest step in the file - it will click')
            bad += 1

    return bad


def check_pitch():
    """The gear mesh must land exactly on rpm / 60 x its order, and dominate."""
    print('\npitch tracks shaft speed')
    bad = 0
    order = evsound.ORDERS[1][0]

    for rpm in (1500, 6000, 12000):
        floats = evsound.render(rpm, 14286, True)
        want = rpm / 60.0 * order
        here = goertzel(floats, evsound.SAMPLE_RATE, want)

        #: A quarter-tone either side should be clearly weaker if the tone is really there.
        off = max(goertzel(floats, evsound.SAMPLE_RATE, want * m) for m in (0.94, 1.06))

        print('  %5d rpm  %7.0f Hz energy %.4f, off-tone %.4f  (%.0fx)'
              % (rpm, want, here, off, here / off if off else 0))

        if here < off * 5:
            print('  FAIL: no clear tone at the gear mesh frequency')
            bad += 1

    return bad


def check_level():
    """Louder as it speeds up, and louder under load - both, or it is a flat drone."""
    print('\nlevel')
    bad = 0

    def peak(rpm, loaded):
        return max(abs(v) for v in evsound.render(rpm, 14286, loaded))

    slow, fast = peak(1500, False), peak(12000, False)
    coast, loaded = peak(6000, False), peak(6000, True)

    print('  1500 -> 12000 rpm: %.3f -> %.3f' % (slow, fast))
    print('  6000 rpm coast -> loaded: %.3f -> %.3f' % (coast, loaded))

    if fast <= slow:
        print('  FAIL: it does not get louder with speed')
        bad += 1

    #: Must actually be louder. This first read "not quieter", and it passed while the two were
    #: identical to three decimals - normalising to a fixed peak had cancelled load out entirely.
    #: A check that cannot fail for the reason you care about is not a check.
    if loaded < coast * 1.05:
        print('  FAIL: loading the motor barely changed the level (%.3f -> %.3f)'
              % (coast, loaded))
        bad += 1

    return bad


def check_idle_is_silent():
    """A stopped electric car makes no noise, and that is the recognisable thing about one.

    It cannot be left to the physics. `data/engine.ini` carries a `MINIMUM` because AC needs a
    floor or it tries to stall a car that cannot stall, so as far as the game is concerned the
    motor is spinning while the car is parked. Right for the physics, a lie to the ear.

    The first version floored the level at 0.35 - a number written for an ENGINE, which really
    does idle audibly - so a parked car whined at 45% of its mid-range level.
    """
    print('\nidle')
    bad = 0

    idle = 1000.0
    limiter = 14286.0

    def peak(rpm):
        return max(abs(v) for v in evsound.render(rpm, limiter, False, idle=idle))

    parked, mid = peak(idle), peak(6000)
    ratio = parked / mid if mid else 1.0

    print('  at its %.0f rpm idle: %.4f   against %.3f at 6000 rpm  (%.1f%%)'
          % (idle, parked, mid, 100 * ratio))

    #: Audible only as a hint that the car is awake, not as a note.
    if ratio > 0.10:
        print('  FAIL: a parked car is at %.0f%% of mid-range level - that is an idle sound'
              % (100 * ratio))
        bad += 1

    #: And it must still come up promptly once it is actually moving.
    if peak(4000) < mid * 0.4:
        print('  FAIL: it stays silent well past a standstill')
        bad += 1

    return bad


def check_brightness():
    """It must not be shrill, and that is measurable rather than a matter of taste.

    Human hearing peaks between 2 and 5 kHz and gets sharper still above it, so a sound whose
    energy piles up there is fatiguing however "correct" its content is. The first version was
    reported as ear-piercing and it was: at the rev ceiling **95% of its energy sat above 5 kHz**,
    because the loudest tone was order 23 and nothing rolled the harmonics or the hiss off at all.

    Measured from `spectrum()` rather than off the rendered wave. Probing the output on a grid
    of frequencies was tried first and was worse than useless - this sound is discrete TONES, the
    probes landed between them, and a set that was painful came back reading almost clean.
    """
    print('\nbrightness')
    bad = 0

    def frac_above(rpm, split):
        partials = evsound.spectrum(rpm, True)
        total = sum(a * a for _hz, a, _ph in partials) or 1.0
        return sum(a * a for hz, a, _ph in partials if hz >= split) / total

    for rpm in (3000, 6000, 14286):
        high = frac_above(rpm, 5000.0)
        mid = frac_above(rpm, 3000.0)

        print('  %5d rpm  above 3 kHz %5.1f%%   above 5 kHz %5.1f%%'
              % (rpm, 100 * mid, 100 * high))

        #: Above 5 kHz there is nothing a motor needs - that band is only sizzle.
        if high > 0.15:
            print('  FAIL: %.0f%% of the energy is above 5 kHz - this is the shrill fault'
                  % (100 * high))
            bad += 1

    return bad


def check_gear_sounds_silenced():
    """The donor bank's gear clunk must go on an electric car, and stay on every other one.

    `enginesound` deliberately LEAVES shift sounds alone, and its reasoning is right: a clunk
    from the wrong car is less noticeable than a continuous tone, and silence where a gearbox
    should be heard would be stranger than a borrowed noise.

    None of that holds for a two-speed electric drive, which really is silent when it changes.
    Worse, the donor is usually a manual, and a mechanical gearbox clack is precisely the sound
    that gives away what the car used to be before it was converted.
    """
    print('\ngear sounds')
    bad = 0

    petrol = enginesound.build_lua([1000, 5000], 7000, (0.0, 0.3, -1.2), 0.4)
    electric = enginesound.build_lua([1000, 5000], 7000, (0.0, 0.3, -1.2), 0.4, electric=True)

    for name, lua, want in (('petrol', petrol, False), ('electric', electric, True)):
        silenced = 'GearExt, 0)' in lua and 'GearInt, 0)' in lua
        print('  %-9s gear sounds silenced: %s' % (name, silenced))

        if silenced != want:
            print('  FAIL: %s should%s silence the gear sounds'
                  % (name, '' if want else ' not'))
            bad += 1

    #: Everything the recorded route already silenced must still be silenced on both.
    for name, lua in (('petrol', petrol), ('electric', electric)):
        for event in ('EngineExt', 'EngineInt', 'Transmission', 'Turbo', 'Limiter'):
            if ('%s, 0)' % event) not in lua:
                print('  FAIL: %s no longer silences %s' % (name, event))
                bad += 1

    return bad


def check_installer_accepts(folder):
    """The real test: code written for recordings must take this without special-casing.

    `enginesound.Source.find_samples` is what the engine sound job runs on a folder of
    recordings. If it reads this set and comes back with the right speeds and both load
    states, the whole delivery chain downstream - blending, volume, ext_config - is reused
    rather than reimplemented.
    """
    print('\nenginesound.Source reads the set')
    bad = 0

    source = enginesound.Source(folder)

    try:
        _hash, samples = source.find_samples()
    except Exception as exc:                                          # noqa: BLE001
        print('  FAIL: find_samples raised %s: %s' % (type(exc).__name__, exc))
        return 1
    finally:
        source.close()

    speeds = sorted(samples)
    print('  found %d rpm points: %s%s'
          % (len(speeds), ', '.join(str(s) for s in speeds[:6]),
             ' ...' if len(speeds) > 6 else ''))

    if len(speeds) < 6:
        print('  FAIL: only %d points recognised' % len(speeds))
        bad += 1

    missing = [s for s in speeds if '' not in samples[s] or '_P' not in samples[s]]

    if missing:
        print('  FAIL: %d points are missing a load state: %s' % (len(missing), missing[:5]))
        bad += 1

    return bad


def main():
    folder = tempfile.mkdtemp(prefix='evsound-')
    bad = 0

    try:
        print('writing a set for a 14286 rpm motor')
        names = evsound.write_set(folder, 14286, log=lambda m: None)
        print('  %d files\n' % len(names))

        bad += check_format(os.path.join(folder, names[0]))
        bad += check_loop()
        bad += check_pitch()
        bad += check_level()
        bad += check_brightness()
        bad += check_idle_is_silent()
        bad += check_gear_sounds_silenced()
        bad += check_installer_accepts(folder)
    finally:
        shutil.rmtree(folder, ignore_errors=True)

    print('\n%s' % ('FAILED %d check(s)' % bad if bad else 'all checks passed'))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
