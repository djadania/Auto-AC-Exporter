"""Mirror an FMOD project's audio assets as silence, so the bank it builds carries no audio.

    python silentassets.py <source Assets dir> <destination dir> [max seconds per file]

WHY. Assetto Corsa refuses to run a car with no sound bank, so a car needs one whether or not
we have anything to put in it. Kunos ship the FMOD project their own cars are built from, in
<AC>/sdk/audio/, with every event already wired to the right parameters - but its assets are
their recordings, which are not ours to redistribute.

The events are the part we need and the audio is the part we cannot use, so this replaces the
second without touching the first. FMOD Studio's `-shared-audio-source-dir` points a build at a
different assets folder, so a mirror of same-named silent files produces the same events with
nothing in them, and the project itself is never modified.

SAME CHANNELS, RATE AND DURATION as the original. An event can carry loop regions, markers and
timing that refer to positions inside a file, so a one-sample placeholder is not equivalent to
a silent copy - it is a file whose end arrives before the project expects it. Matching the
shape costs nothing, because silence compresses to almost nothing in the built bank.
"""
import os
import struct
import sys
import wave


def silent_like(source, target, max_seconds=0.0):
    """Write a file with the same format as `source`, containing zeros.

    LENGTH IS KEPT BY DEFAULT because an event can carry loop regions and markers that refer
    to positions inside the file, and a shorter file is not a silent equivalent - it is one
    that ends before the project expects. Pass `max_seconds` to truncate anyway: the bank is
    fixed-bitrate, so its size on disk follows total audio DURATION rather than content, and
    ten minutes of silence costs the same 33 MB that ten minutes of engine does.
    """
    with wave.open(source, 'rb') as r:
        channels = r.getnchannels()
        width = r.getsampwidth()
        rate = r.getframerate()
        frames = r.getnframes()

    if max_seconds > 0:
        frames = min(frames, max(1, int(rate * max_seconds)))

    folder = os.path.dirname(target)

    if folder and not os.path.isdir(folder):
        os.makedirs(folder, exist_ok=True)

    with wave.open(target, 'wb') as w:
        w.setnchannels(channels)
        w.setsampwidth(width)
        w.setframerate(rate)

        #: In chunks, because some of these run to minutes and a whole buffer of zeros is
        #: pointlessly large in memory.
        block = 1 << 16
        empty = b'\0' * (block * channels * width)
        left = frames

        while left > 0:
            n = min(block, left)
            w.writeframes(empty[:n * channels * width])
            left -= n

    return frames / float(rate)


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1

    source, dest = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
    cap = float(sys.argv[3]) if len(sys.argv) > 3 else 0.0
    made = 0
    copied = 0
    seconds = 0.0

    for base, dirs, files in os.walk(source):
        for name in files:
            full = os.path.join(base, name)
            rel = os.path.relpath(full, source)
            target = os.path.join(dest, rel)

            if name.lower().endswith('.wav'):
                try:
                    seconds += silent_like(full, target, cap)
                    made += 1
                    continue
                except (wave.Error, EOFError) as problem:
                    print('  cannot read %s (%s), copying as-is' % (rel, problem))

            #: Anything that is not a readable wav is metadata the build may still want.
            folder = os.path.dirname(target)

            if folder and not os.path.isdir(folder):
                os.makedirs(folder, exist_ok=True)

            with open(full, 'rb') as src, open(target, 'wb') as dst:
                dst.write(src.read())

            copied += 1

    print('%d wav files silenced (%.1f minutes of audio), %d other files copied'
          % (made, seconds / 60.0, copied))
    print('-> %s' % dest)
    return 0


if __name__ == '__main__':
    sys.exit(main())
