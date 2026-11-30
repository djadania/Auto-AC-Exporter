"""Turn a downloaded recording into a seamless loop the CSP script can play.

    python loopify.py <source.wav> <out.wav> [--highpass 220] [--seconds 2.0]

WHY EACH STEP. A sound effect as downloaded is not a loop: it starts, it stops, and playing it
round and round clicks at the join. Everything a car makes continuously - wind, skid - is
played as a loop scaled and pitched by a live value, so the file has to be prepared:

  RESAMPLED to 44.1 kHz, because that is what the rest of the pipeline uses and mixing rates
  means something downstream silently resamples with worse arithmetic than scipy's.

  HIGH-PASSED, optionally, and this matters more than it sounds. The CC0 tyre squeals measured
  63 per cent of their energy below 200 Hz - engine and road rumble riding under the squeal.
  Left in, a skid layer booms every time the car steps out, and the low end is the engine's
  job anyway.

  CROSSFADED end into start, which is what actually makes it seamless. A stationary stretch is
  chosen from the middle of the recording, then its tail is mixed into its head under a
  raised-cosine fade, so the last sample leads back into the first with no step.

The loop point is chosen by measuring, not by cutting at a round number: several candidate
lengths are scored on how well the material after the cut matches the material at the start,
and the best wins. That is the same idea as the engine sampler's whole-cycle trimming.
"""
import argparse
import os
import wave

import numpy as np
from scipy.signal import butter, resample_poly, sosfilt, sosfiltfilt

RATE = 44100


def read_any(path):
    """A wav of 16, 24 or 32 bit, mono or stereo, as floats plus its rate."""
    with wave.open(path, 'rb') as w:
        channels, width, rate, frames = (w.getnchannels(), w.getsampwidth(),
                                         w.getframerate(), w.getnframes())
        raw = w.readframes(frames)

    if width == 2:
        data = np.frombuffer(raw, dtype='<i2').astype(np.float64) / 32768.0
    elif width == 3:
        #: 24-bit has no numpy dtype; unpack three bytes at a time and sign-extend.
        b = np.frombuffer(raw, dtype=np.uint8).reshape(-1, 3).astype(np.uint32)
        packed = b[:, 0] | (b[:, 1] << 8) | (b[:, 2] << 16)
        data = np.where(packed & 0x800000, packed.astype(np.int64) - 0x1000000,
                        packed).astype(np.float64) / 8388608.0
    elif width == 4:
        data = np.frombuffer(raw, dtype='<i4').astype(np.float64) / 2147483648.0
    else:
        raise SystemExit('unsupported sample width: %d bytes' % width)

    if channels == 2:
        data = data.reshape(-1, 2).mean(axis=1)

    return data, rate


def to_rate(data, rate, target=RATE):
    if rate == target:
        return data

    #: 48000 -> 44100 is 147/160 exactly, so this is a clean rational resample.
    from math import gcd
    g = gcd(int(rate), int(target))
    return resample_poly(data, target // g, rate // g)


def highpass(data, corner, rate=RATE):
    if corner <= 0:
        return data

    sos = butter(4, corner / (rate * 0.5), btype='highpass', output='sos')
    #: zero-phase, so the transients keep their shape rather than smearing
    return sosfiltfilt(sos, data)


def steadiest(data, length, rate=RATE):
    """Where in the recording the material is most uniform, for a window of `length`."""
    if len(data) <= length:
        return 0

    win = max(1, rate // 50)
    frames = len(data) // win
    env = np.array([np.sqrt(np.mean(data[i * win:(i + 1) * win] ** 2))
                    for i in range(frames)])

    need = max(2, length // win)
    best, score = 0, None

    for start in range(0, frames - need):
        piece = env[start:start + need]
        mean = piece.mean()

        if mean <= 1e-9:
            continue

        #: steady AND loud - a quiet stretch is uniform too and useless
        cost = piece.std() / mean - 0.35 * mean / max(env.max(), 1e-9)

        if score is None or cost < score:
            score, best = cost, start * win

    return best


def loop(data, seconds, rate=RATE, fade=0.08):
    """Cut a seamless loop of about `seconds`, crossfading the tail into the head."""
    want = int(rate * seconds)
    overlap = int(rate * fade)
    start = steadiest(data, want + overlap, rate)
    piece = data[start:start + want + overlap]

    if len(piece) < want + overlap:
        piece = np.resize(piece, want + overlap)

    #: Score a few lengths on how well the material past the cut matches the start; the best
    #: needs the least help from the crossfade.
    best, score = want, None

    for candidate in range(want - overlap, want + overlap, max(1, overlap // 24)):
        if candidate + overlap > len(piece):
            continue

        a = piece[:overlap]
        b = piece[candidate:candidate + overlap]
        cost = float(np.mean((a - b) ** 2))

        if score is None or cost < score:
            score, best = cost, candidate

    out = np.array(piece[:best], dtype=np.float64)
    tail = piece[best:best + overlap]

    if len(tail) == overlap and overlap > 0:
        ramp = 0.5 - 0.5 * np.cos(np.linspace(0.0, np.pi, overlap))
        out[:overlap] = out[:overlap] * ramp + tail * (1.0 - ramp)

    return out


def write_wav(path, data, peak=0.89, rate=RATE):
    out = data / max(np.max(np.abs(data)), 1e-9) * peak

    with wave.open(path, 'wb') as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes((np.clip(out, -1, 1) * 32767).astype('<i2').tobytes())


def report(name, data, rate=RATE):
    spec = np.abs(np.fft.rfft(data))
    freq = np.fft.rfftfreq(len(data), 1.0 / rate)
    p = spec ** 2
    centroid = (freq * p).sum() / p.sum()
    seam = abs(data[0] - data[-1]) / max(np.mean(np.abs(np.diff(data))), 1e-12)
    print('%-22s %5.2fs  centroid %5.0f Hz  loop seam %.2f x the typical step'
          % (name[:22], len(data) / float(rate), centroid, seam))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('source')
    ap.add_argument('out')
    ap.add_argument('--highpass', type=float, default=0.0)
    ap.add_argument('--seconds', type=float, default=2.0)
    args = ap.parse_args()

    data, rate = read_any(args.source)
    data = to_rate(data, rate)
    data = highpass(data, args.highpass)
    piece = loop(data, args.seconds)
    write_wav(args.out, piece)
    report(os.path.basename(args.out), piece)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
