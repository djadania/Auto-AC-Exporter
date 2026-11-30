"""Build the wind and tyre loops that ship with acTweaker, from the CC0 downloads.

    python buildsounds.py <folder of downloaded wavs>

WHY A SCRIPT AND NOT JUST THE FILES. These need tuning by ear, and every round of that is a
different high-pass, a different blend, a different source take. Doing it by hand means the
next change starts from a wav nobody can re-derive; doing it here means the settings ARE the
record, and a verdict like "the skids sound too high pitched" turns into one number moving.

THE SOURCES are CC0 from BigSoundBank - free to use, modify and redistribute, no attribution
required. See acTweaker/sounds/NOTICE.txt, which this writes.

WHAT EACH ONE NEEDS.

  SKID. Take 2 rather than take 4, because it is the lowest of the four - 907 Hz against
  1132 - and the first attempt was judged too high pitched. High-passed at 150 Hz rather than
  220: the original has 63 per cent of its energy below 200 Hz and most of that is rumble, but
  cutting all of it took the body out of the tyre along with it.

  WIND. A blend, because neither half works alone. The recording carries the slow buffeting
  that makes airflow sound real and stops dead above 2 kHz; our generated noise has the air
  rush and is perfectly stationary, which is what "you can tell it is synthesised" means. The
  synthesised share was 0.55 and was judged too loud over the recording, so it is 0.28 - there
  to supply what the recording lacks, not to be heard as itself.
"""
import argparse
import os
import sys

import numpy as np
from scipy.signal import butter, sosfiltfilt

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import loopify                                                     # noqa: E402
import makesound                                                   # noqa: E402

RATE = 44100
OUT = os.path.join(HERE, '..', 'acTweaker', 'sounds')

#: Which download, and how to treat it. Tuning lives here.
SKID_SOURCE = 'Screeching tires 2'
SKID_HIGHPASS = 150.0
#: 1.5 s because it loops best, not because it is a round number. Candidate lengths were
#: measured after the pitch shift and the seam varied from 0.01 to 2.3 times the typical
#: sample step across a range of half a second - resampling moves where the clean cuts are,
#: so this has to be re-checked whenever the pitch does.
SKID_SECONDS = 1.5

#: PITCHED DOWN, because filtering cannot fix this. The squeal was judged too high, and the
#: obvious lever - a gentler high-pass to keep more low end - does not work: the low content
#: in these recordings IS the rumble, so passing more of it adds boom rather than body and
#: the squeal stays where it was. Playing the sample slower moves the squeal itself.
SKID_PITCH = 0.80

WIND_SOURCE = 'WINDDsgn_Wind'
WIND_HIGHPASS = 55.0
WIND_SECONDS = 3.5

#: How much generated air rush to add over the recording, and from where up.
WIND_AIR_SHARE = 0.28
WIND_AIR_FROM = 1400.0

NOTICE = """Sounds a car makes that are not its engine.

Built by tools/buildsounds.py - change it there rather than editing these files, so the
settings stay the record of how they were made.

skid.wav
    BigSoundBank "%(skid)s", CC0 - public domain, no attribution required,
    redistribution allowed. https://bigsoundbank.com/

    Resampled to 44.1 kHz, high-passed at %(skid_hp).0f Hz, cut to a seamless loop of
    %(skid_len).1f s.

    The high-pass matters and so does not overdoing it: 63 per cent of the original's energy
    sits below 200 Hz, which is largely engine and road rumble - but cutting all of it takes
    the body out of the tyre and leaves a whistle. This take was chosen over the others
    because it is the lowest pitched of the four.

wind.wav
    A blend of BigSoundBank "%(wind)s" (CC0, same terms) and generated noise.

    The recording is the body: it carries the slow variation that makes real airflow sound
    real. It is designed weather wind though, and has almost nothing above 2 kHz - where air
    rush over a car actually lives. Above %(air_from).0f Hz, %(air_share).0f per cent
    generated noise supplies that.

Nothing here is Kunos content, and nothing here needs attributing.
"""


def find(folder, fragment):
    for name in sorted(os.listdir(folder)):
        if fragment.lower() in name.lower() and name.lower().endswith('.wav'):
            return os.path.join(folder, name)

    raise SystemExit('no download matching %r in %s' % (fragment, folder))


def report(name, data):
    spec = np.abs(np.fft.rfft(data))
    freq = np.fft.rfftfreq(len(data), 1.0 / RATE)
    p = spec ** 2
    seam = abs(data[0] - data[-1]) / max(np.mean(np.abs(np.diff(data))), 1e-12)
    print('  %-9s %.2f s  centroid %5.0f Hz  above 2 kHz %4.1f%%  loop seam %.2f'
          % (name, len(data) / float(RATE), (freq * p).sum() / p.sum(),
             p[freq >= 2000].sum() / p.sum() * 100, seam))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('downloads')
    args = ap.parse_args()

    out = os.path.abspath(OUT)

    if not os.path.isdir(out):
        os.makedirs(out)

    # ---------------------------------------------------------------- skid
    data, rate = loopify.read_any(find(args.downloads, SKID_SOURCE))
    data = loopify.highpass(loopify.to_rate(data, rate), SKID_HIGHPASS)

    if SKID_PITCH != 1.0:
        from fractions import Fraction
        f = Fraction(SKID_PITCH).limit_denominator(200)
        from scipy.signal import resample_poly
        #: stretched, so playing it at the normal rate sounds lower
        data = resample_poly(data, f.denominator, f.numerator)

    skid = loopify.loop(data, SKID_SECONDS)
    loopify.write_wav(os.path.join(out, 'skid.wav'), skid)
    report('skid', skid)

    # ---------------------------------------------------------------- wind
    data, rate = loopify.read_any(find(args.downloads, WIND_SOURCE))
    data = loopify.highpass(loopify.to_rate(data, rate), WIND_HIGHPASS)
    body = loopify.loop(data, WIND_SECONDS)
    body = body / max(np.max(np.abs(body)), 1e-9)

    air = makesound.wind(seconds=len(body) / float(RATE), seed=31)
    sos = butter(2, WIND_AIR_FROM / (RATE * 0.5), btype='highpass', output='sos')
    air = sosfiltfilt(sos, air)
    air = air / max(np.max(np.abs(air)), 1e-9)

    wind = body + WIND_AIR_SHARE * air
    loopify.write_wav(os.path.join(out, 'wind.wav'), wind)
    report('wind', wind)

    with open(os.path.join(out, 'NOTICE.txt'), 'w', encoding='utf-8') as f:
        f.write(NOTICE % {
            'skid': SKID_SOURCE, 'skid_hp': SKID_HIGHPASS, 'skid_len': SKID_SECONDS,
            'skid_pitch': SKID_PITCH * 100.0,
            'wind': WIND_SOURCE, 'air_from': WIND_AIR_FROM,
            'air_share': WIND_AIR_SHARE * 100.0,
        })

    print('-> %s' % out)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
