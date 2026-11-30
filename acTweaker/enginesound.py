"""Engine sound for an exported Assetto Corsa car, from samples of its own engine.

WHERE THE SAMPLES COME FROM, AND WHY THAT CHANGED. This used to read them out of a BeamNG
export: Automation generates real per-engine audio and hands it to the BeamNG exporter, which
writes it to disk. That route is CLOSED - the Automation developers confirmed those sounds are
licensed for use in Automation and BeamNG only, so it does not matter how they are obtained.
The reader for it has been removed rather than left switched off, because a path that must
never be taken is better absent than tempting.

What replaces it is AngeTheGreat's Engine Simulator (MIT), which synthesises an engine note
from physics. The acExporter writes each car out as an engine-sim script - `engine-sim/
engine.mr` beside the car - built from the bore, stroke, compression, cam profile, cylinder
count, mufflers and exhaust that Automation reports. That script is run through engine-sim,
its output recorded per rpm, and the folder of WAVs handed to this module. Nothing in the
chain belongs to anyone else.

So the reader below is deliberately FORMAT-TOLERANT rather than tied to one tool. Any folder
or zip of mono WAVs whose names carry an rpm will do, which keeps this working whether the
samples come from a recorder, a headless renderer written later, or something not invented
yet. See `Source.find_samples` for exactly what it accepts.

WHY NO FMOD BANK. Every account of AC engine audio says it requires a compiled .bank, and that
a plugin cannot produce one. True of vanilla AC, false with CSP: `ac.AudioEvent.fromFile` plays
a loose file on a loop with `.pitch` and `.volume` writable every frame. An engine is then just
one looping event per recorded RPM, pitched to the RPM you actually want and crossfaded with
its neighbour. Proven in game.

NO TURBO HERE, DELIBERATELY. Turbo noise tracks BOOST, which depends on load and throttle
history, so it cannot live in samples indexed by rpm - the same 4000 rpm sample would have to
serve both coasting and full throttle. It belongs in the generated CSP script, driven by AC's
own boost simulation, which exposes it live.
"""
import io
import math
import os
import re
import struct
import zipfile

#: An rpm in the filename, with an optional load marker after it.
#:
#: Deliberately loose, because recorders name their output differently and none of it is
#: worth a code change. What they all carry is the rpm. Two marker styles are understood:
#:
#:     EXH_4000_P.wav          a word - P, load, wot, onthrottle
#:     The Average_4000_100.wav  a THROTTLE PERCENTAGE, which is what ESRecorder writes
#:
#: 3 to 5 digits for the rpm, so a "v2" cannot be read as one; the range check in
#: find_samples rejects the rest. The percentage is allowed 1 to 3 digits and must END there,
#: so the first digits of a following rpm can never be taken for one.
#:
#: THE ENGINE'S OWN NAME CAN CARRY NUMBERS, and ESRecorder puts the name first. "R271 Clone"
#: records as `R271 Clone_1150_100.wav`, and reading only the FIRST number took 271 as the rpm,
#: threw it out as below idle and skipped the file - every file - so a full recording came back
#: as "No engine samples found". See sample_rpm, which reads the name from its END instead.
NAME = re.compile(
    r'(?<!\d)(\d{3,5})(?!\d)(?:[_ -]+(p|load|wot|onthrottle|\d{1,3}(?!\d)))?',
    re.IGNORECASE)

_MARKER_WORDS = ('p', 'load', 'wot', 'onthrottle')


def sample_rpm(base):
    """(rpm, marker) from a sample's file name, or None.

    READ FROM THE END, because that is where every recorder puts the rpm and its marker, and the
    front is the engine's name - which can hold any number at all. Taking the last plausible
    number is not enough on its own: in `Road 5000_800_0.wav` a 3-digit rpm looks exactly like
    a throttle percentage, and a pattern that pairs a number with the one after it reads 5000
    with a throttle of 800. So the name is split into parts and walked backwards:

      last part a marker (P, load, wot, onthrottle, or 0-100) and the one before it an rpm
          -> that rpm, loaded or not by the marker
      last part an rpm
          -> that rpm, no marker
      otherwise, the last part anywhere that is an rpm, for names with trailing words
    """
    stem = base.rsplit('.', 1)[0]
    parts = [p for p in re.split(r'[_ \-]+', stem) if p]

    def is_rpm(part):
        return part.isdigit() and 3 <= len(part) <= 5 and RPM_MIN <= int(part) <= RPM_MAX

    def is_marker(part):
        return part.lower() in _MARKER_WORDS or (part.isdigit() and len(part) <= 3
                                                   and int(part) <= 100)

    if len(parts) >= 2 and is_marker(parts[-1]) and is_rpm(parts[-2]):
        return int(parts[-2]), parts[-1]

    if parts and is_rpm(parts[-1]):
        return int(parts[-1]), None

    for part in reversed(parts):
        if is_rpm(part):
            return int(part), None

    return None

#: What counts as a plausible engine speed. An idle below this is not a sample worth
#: blending, and nothing revs past the upper bound.
RPM_MIN, RPM_MAX = 300, 20000

#: Above this a throttle percentage counts as the loaded sample.
THROTTLE_LOADED = 50

#: HOW MANY RPM POINTS TO KEEP. Every one becomes TWO looping 3D audio events that exist
#: for the whole session, and this is the number that decides whether the engine drops out.
#:
#: 40 points - 80 events - produced audible dropouts during fast revving while sounding fine
#: when swept slowly. The blend maths was measured innocent: at every rate from 60 to 900 rpm
#: per frame the volumes summed to exactly 1.000 with two events lit and never a gap. What is
#: left is FMOD, which virtualises voices past a limit and needs a moment to make one real
#: again - so sweeping quickly through many events is exactly when it would be heard, and
#: sweeping slowly is exactly when it would not.
#:
#: 20 points, 40 events. Automation's own sets were around 31 and worked, but they were not
#: competing with a donor bank on the same car.
MAX_RPM_POINTS = 20

#: Peak to normalise the whole set to. Not 1.0 - a little headroom keeps the sum of four
#: simultaneous events from clipping.
TARGET_PEAK = 0.89

#: Used when the car has no flames.ini to say where its pipe is
DEFAULT_SOURCE = (0.0, 0.35, -1.20)

#: WHAT THE WHINE SAMPLE IS A RECORDING OF. whine.wav is built around the lobes passing on a
#: blower turning at WHINE_BLOWER_RPM, so the engine speed it corresponds to depends entirely
#: on that car's drive ratio. Automation reports the blower's shaft speed, so the ratio is
#: measured per car; WHINE_NOMINAL_RPM is only the fallback for a car exported before it was
#: written out, and matches the 2:1 pulley that used to be assumed for everything.
WHINE_BLOWER_RPM = 12000.0
WHINE_NOMINAL_RPM = 6000.0

#: THE SHAFT SPEED OF THE ONE TURBO THAT HAS BEEN JUDGED BY EAR - the MS5, a 64.2 mm wheel at
#: a 1.8 pressure ratio, which works out at about 72,700 rpm. Every other turbo is pitched
#: relative to it.
TURBO_REFERENCE_RPM = 72740.0

#: Softened rather than applied straight. The measured spread across nine turbos is 0.76 to
#: 1.37 of the reference, and taking that at face value would put a small turbo's whistle back
#: in the 2-5 kHz band the first sample had to be dragged out of. The exponent compresses it
#: to 0.85-1.21: still clearly audible as a different turbo, without reintroducing the fault.
TURBO_PITCH_SOFTENING = 0.6


def turbo_shaft_rpm(size_mm, pressure_ratio):
    """How fast this compressor turns, from its wheel and the boost it makes.

    A compressor has to reach a TIP SPEED set by the pressure ratio it is being asked for -
    that is thermodynamics, not a property of the turbo - and shaft speed is then that tip
    speed over the wheel's circumference. So a small wheel spins faster for the same boost,
    which is why little turbos whistle high.

    The useful part is that it is NOT simply "big turbo, low note": a 111 mm wheel making
    2.55 bar and a 63 mm wheel making 0.60 bar come out within 2% of each other, because the
    bigger one is being worked far harder. Size alone would have got both wrong.
    """
    if size_mm <= 0 or pressure_ratio <= 1.0:
        return 0.0

    #: ideal head for that pressure ratio, at 20 C, with a slip factor for a real impeller
    head = 1005.0 * 293.0 * (pressure_ratio ** 0.2857 - 1.0)
    tip = math.sqrt(head / 0.9)

    return tip * 60.0 / (math.pi * size_mm / 1000.0)


class SoundError(Exception):
    """Something the user can fix, phrased for them rather than for a stack trace."""


# --------------------------------------------------------------------------- reading

def _read_wav(raw, label):
    """Walk the RIFF chunks. Assuming a 44-byte header breaks on anything unusual, and
    Automation's files are not always usual."""
    if raw[0:4] != b'RIFF' or raw[8:12] != b'WAVE':
        raise SoundError('%s is not a WAV file' % label)

    p, fmt, data = 12, None, None

    while p + 8 <= len(raw):
        cid = raw[p:p + 4]
        size = struct.unpack_from('<I', raw, p + 4)[0]
        body = raw[p + 8:p + 8 + size]

        if cid == b'fmt ':
            fmt = struct.unpack_from('<HHIIHH', body, 0)
        elif cid == b'data':
            data = body

        p += 8 + size + (size & 1)

    if not fmt or data is None:
        raise SoundError('%s has no fmt or data chunk' % label)

    tag, channels, rate, _, _, bits = fmt
    return tag, channels, rate, bits, data


def _to_floats(tag, bits, data, label):
    """Whatever the file holds, as floats in -1..1."""
    if bits == 32 and tag in (3, 0xFFFE):
        n = len(data) // 4
        return list(struct.unpack('<%df' % n, data[:n * 4]))

    if bits == 16:
        n = len(data) // 2
        return [v / 32768.0 for v in struct.unpack('<%dh' % n, data[:n * 2])]

    raise SoundError('%s is an unsupported WAV format (tag %d, %d bit)' % (label, tag, bits))


def _whole_cycles(floats, rate, rpm, channels):
    """Cut a sample to the length that loops most cleanly, near a whole engine cycle.

    THIS IS WHAT "CHOPPY" WAS. Every event in the generated script loops, and a recorder
    hands back a fixed duration - 2.00 seconds - not a musical one. Two seconds at 4000 rpm
    is 66.67 engine cycles, so the loop restarts two thirds of the way through a cycle and
    the waveform jumps. One click per event per two seconds, forty events, all at different
    offsets: it reads as chopping rather than clicking, which is why the symptom does not
    point at the cause.

    A four-stroke repeats every 720 degrees - two revolutions, 120 / rpm seconds - so that is
    where to look. But it is NOT enough to cut there and stop: the engine is held at a rpm
    that is only approximately the labelled one, so the real period drifts a little from the
    arithmetic. Cutting to the theoretical length blindly made one sample measurably WORSE
    than leaving it alone, because it had happened to land near-seamless by luck.

    So the length is MEASURED rather than calculated. Candidates are taken around each whole
    number of cycles, and each is scored by how well the audio just past the cut matches the
    audio at the start - which is exactly what a loop splices together. The best scoring
    candidate wins, and the untrimmed length is scored too, so a sample that already loops
    well is left alone.

    Nothing is faded or crossfaded. A fade puts a dip in a sound meant to be continuous, and
    none is needed once the cut is in the right place.
    """
    frames = len(floats) // channels

    if channels != 1 or rpm <= 0:
        return floats

    cycle = rate * 120.0 / float(rpm)

    if cycle < 8 or cycle * 2 > frames:
        return floats

    #: The window compared across the splice. Long enough to see the waveform's shape rather
    #: than one arbitrary sample, short enough that the search stays cheap.
    window = 512
    best, best_cost = frames, None

    def cost_of(length):
        if length + window > frames or length < cycle * 2:
            return None

        total = 0.0

        for i in range(0, window, 4):
            d = floats[length + i] - floats[i]
            total += d * d

        return total

    #: Whole cycles, and a small search either side of each to absorb the drift between the
    #: labelled rpm and the one actually held.
    cycles = int(frames / cycle)
    span = max(2, int(cycle * 0.02))

    for n in (cycles, cycles - 1):
        centre = int(round(n * cycle))

        for length in range(centre - span, centre + span + 1):
            c = cost_of(length)

            if c is not None and (best_cost is None or c < best_cost):
                best, best_cost = length, c

    #: Leaving it alone is a candidate too, judged by the same measure.
    untouched = cost_of(frames - window - 1)

    if untouched is not None and best_cost is not None and untouched < best_cost:
        return floats

    return floats[:best] if best < frames else floats


def _write_wav16(path, channels, rate, floats, gain):
    """16-bit PCM, which is what to trust FMOD and CSP with."""
    pcm = bytearray(len(floats) * 2)

    for i, v in enumerate(floats):
        s = int(v * gain * 32767.0)
        if s > 32767:
            s = 32767
        elif s < -32768:
            s = -32768
        struct.pack_into('<h', pcm, i * 2, s)

    head = b'RIFF' + struct.pack('<I', 36 + len(pcm)) + b'WAVE'
    head += b'fmt ' + struct.pack('<IHHIIHH', 16, 1, channels, rate,
                                  rate * channels * 2, channels * 2, 16)
    head += b'data' + struct.pack('<I', len(pcm))

    io.open(path, 'wb').write(head + bytes(pcm))


# --------------------------------------------------------------- finding the samples

class Source(object):
    """A folder or zip of engine samples, whatever produced them."""

    def __init__(self, path):
        self.path = path
        self.zip = None

        if os.path.isfile(path) and path.lower().endswith('.zip'):
            self.zip = zipfile.ZipFile(path)
        elif not os.path.isdir(path):
            raise SoundError('%s is neither a folder nor a .zip' % path)

    def close(self):
        if self.zip:
            self.zip.close()

    def _names(self):
        if self.zip:
            return [n.replace('\\', '/') for n in self.zip.namelist()]

        out = []
        for root, _, files in os.walk(self.path):
            rel = os.path.relpath(root, self.path).replace('\\', '/')
            for f in files:
                out.append(f if rel == '.' else rel + '/' + f)
        return out

    def read(self, name):
        if self.zip:
            return self.zip.read(name)
        return io.open(os.path.join(self.path, name.replace('/', os.sep)), 'rb').read()

    def find_samples(self):
        """Every WAV whose name carries an rpm, grouped by the folder holding it.

        Returns (group, {rpm: {suffix: name}}) where suffix is '' for the off-throttle
        sample and '_P' for the loaded one, keeping the shape the rest of this module
        already expects.

        GROUPED BY FOLDER, because a recording session can leave more than one engine in
        one place and blending two engines together would sound like neither. The group
        with the most rpm points wins, which is the car's own engine in every arrangement
        seen so far.
        """
        found = {}

        for name in self._names():
            if not name.lower().endswith('.wav'):
                continue

            base = name.rsplit('/', 1)[-1]

            found_rpm = sample_rpm(base)

            if found_rpm is None:
                continue

            rpm, marker = found_rpm

            #: A word marker means loaded; a number is a throttle percentage and is
            #: loaded above half. No marker at all means the single-set case.
            suffix = ''

            if marker:
                if marker.isdigit():
                    suffix = '_P' if int(marker) >= THROTTLE_LOADED else ''
                else:
                    suffix = '_P'
            parent = name.rsplit('/', 2)[-2] if name.count('/') >= 1 else '.'

            found.setdefault(parent, {}).setdefault(rpm, {})[suffix] = name

        if not found:
            raise SoundError(
                'No engine samples found in %s.\n\n'
                'Wanted a folder or .zip of mono WAV files whose names contain the rpm '
                'they were recorded at - "4000.wav", "EXH_4000.wav" and '
                '"engine_4000_load.wav" all work. Add "_P", "_load" or "_wot" to the '
                'on-throttle ones if you have both; a single set is fine too.\n\n'
                'These come from running the car through Engine Simulator. The exporter '
                'writes the script for it as engine-sim/engine.mr beside the car.'
                % self.path)

        best = max(found.keys(), key=lambda k: len(found[k]))
        return best, found[best]


# ------------------------------------------------------------- reading the car back

def _ini_value(path, key, section=None):
    """One key out of an AC ini, without pulling in a parser for three lookups.

    SECTION-AWARE, because engine_sound.ini now carries VOLUME twice - once for the cabin
    and once for the exterior. Without this the exterior lookup silently returned the
    interior's figure, which is a plausible number and so would not have looked wrong.
    """
    if not os.path.isfile(path):
        return None

    here = None

    for line in io.open(path, encoding='utf-8', errors='replace'):
        line = line.strip()

        if line.startswith('[') and line.endswith(']'):
            here = line[1:-1].strip().upper()
            continue

        if line.startswith(';') or line.startswith('//') or '=' not in line:
            continue

        if section is not None and here != section.upper():
            continue

        k, v = line.split('=', 1)

        if k.strip().upper() == key.upper():
            return v.split(';')[0].strip()

    return None


def read_exterior(car, log=print):
    """How loud this car is from outside, relative to the noisiest one measured.

    Every set is normalised to the same peak, so without this each car is equally loud no
    matter what it is. Automation reports the engine's actual noise and the noise it would
    make with nothing fitted; the exporter turns their ratio into this multiplier. Missing
    for a car exported before that existed, and then nothing changes.
    """
    value = _ini_value(os.path.join(car, 'extension', 'engine_sound.ini'), 'VOLUME',
                       section='EXTERIOR')

    if value is None:
        return 1.0

    try:
        volume = float(value)
    except (TypeError, ValueError):
        return 1.0

    #: Clamped for the same reason as the interior figure: this multiplies a gain, and a
    #: bad value in a hand-edited file should not be able to blow the samples out or mute
    #: the car entirely.
    if volume > 1.0:
        volume = 1.0
    elif volume < 0.3:
        volume = 0.3

    log('exterior volume %.2f, from the car' % volume)
    return volume


def read_interior(car, log=print):
    """How much of the engine the cabin lets through, if the exporter worked it out.

    The exporter knows what interior the car has and how open its body is; this module only
    ever sees the finished car folder. So it writes the figure to extension/engine_sound.ini
    and this reads it back, falling through to a neutral value for a car exported before that
    existed or one built by hand.
    """
    value = _ini_value(os.path.join(car, 'extension', 'engine_sound.ini'), 'VOLUME')

    if value is None:
        log('no engine_sound.ini, so the cabin uses a neutral 0.40')
        return 0.40

    try:
        volume = float(value)
    except (TypeError, ValueError):
        return 0.40

    #: Clamped rather than trusted. Above one the cabin would be louder than standing beside
    #: the car, which is not a thing a roof can do.
    volume = max(0.05, min(1.0, volume))
    log('cabin lets through %.0f%% of the engine, from the car' % (volume * 100))
    return volume


def read_limiter(car):
    """The car's rev limit, so the pitch ceiling is that car's rather than a guess."""
    v = _ini_value(os.path.join(car, 'data', 'engine.ini'), 'LIMITER')

    try:
        rpm = float(v)
    except (TypeError, ValueError):
        return None

    return rpm if 1000.0 < rpm < 25000.0 else None


def read_exhaust_position(car):
    """Where the pipe actually is, from flames.ini, so the noise comes from the right end
    of the car. The exporter already measures that position off the exhaust fixture."""
    v = _ini_value(os.path.join(car, 'data', 'flames.ini'), 'POSITION')

    if not v:
        return None

    try:
        x, y, z = [float(p) for p in v.split(',')[:3]]
    except ValueError:
        return None

    #: Centred laterally: one pipe on one side should not put the whole engine over there
    return (0.0, y, z)


# -------------------------------------------------------------------- the CSP script

#: Wind and tyre noise, which are not samples of this car's engine and are the same for
#: every car. Shipped beside this module; see sounds/NOTICE.txt for where they came from.
SOUNDS = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'sounds')

AMBIENT = ('wind', 'skid')


def copy_ambient(car, log=print, enabled=False):
    """Put wind and tyre noise beside the engine samples. Returns what was installed.

    THESE DO NOT COME FROM THE CAR. Every other sample here was recorded from this engine;
    these two are the same files on every car, because wind is wind.

    OFF BY DEFAULT, and that is about which sound bank the car has. They exist for a car
    built with the SILENT bank, which has no tyre or wind noise of its own. A car with a
    borrowed bank already has Kunos' recordings of both, and installing these replaces them -
    the script mutes the bank's versions to make room. Swapping a professional recording for
    a CC0 one is a downgrade, so it only happens when asked for.

    Missing files are not an error either. A car can perfectly well have engine sound and
    nothing else, which is exactly what it had before this existed.
    """
    if not enabled:
        return []

    out = os.path.join(car, 'extension', 'engine')
    installed = []

    for name in AMBIENT:
        source = os.path.join(SOUNDS, name + '.wav')

        if not os.path.isfile(source):
            continue

        with io.open(source, 'rb') as src:
            data = src.read()

        with io.open(os.path.join(out, name + '.wav'), 'wb') as dst:
            dst.write(data)

        installed.append(name)

    if installed:
        log('%s installed alongside the engine' % ' and '.join(installed))

    return installed


ELECTRIC_GEAR_SILENCE = (
    "  --AN ELECTRIC CAR'S SHIFT MAKES NO NOISE, so unlike every other transient the donor bank\n"
    '  --carries, this one is silenced. The reasoning above - that a clunk from the wrong car is\n'
    '  --less noticeable than a continuous tone - holds for an ENGINE, where a gearbox really does\n'
    '  --clunk and silence would be the stranger of the two. On a two-speed electric drive there is\n'
    "  --nothing to hear, and a manual gearbox's mechanical clack is exactly the sound that gives\n"
    '  --away what the car used to be.\n'
    '  ac.CarAudioTweak.setVolume(ac.CarAudioEventID.GearExt, 0)\n'
    '  ac.CarAudioTweak.setVolume(ac.CarAudioEventID.GearInt, 0)\n'
)


def build_lua(rpms, limiter, source, interior=0.40, diagnose=False,
              ambient=(), boost=(), aspiration=None, electric=False):
    top = rpms[-1]

    #: The samples stop at the recorder's top point, and the engine usually revs past
    #: that - so the last stretch IS one sample pitched up. Clamp to what this car actually
    #: needs rather than to a fixed figure that is wrong on both sides.
    ceiling = 1.45 if not limiter else max(1.05, min(2.0, limiter / float(top)))

    lines = []
    lines.append('--Engine sound synthesised from the physics of this engine by engine-sim')
    lines.append('--(MIT, AngeTheGreat), recorded per RPM and blended by CSP.')
    lines.append('--')
    lines.append('--Written by acTweaker. Re-running it overwrites this file, and a re-export of')
    lines.append('--the car overwrites ext_config.ini - so run acTweaker again after re-exporting.')
    lines.append('--')
    lines.append('--HOW THIS WORKS WITHOUT AN FMOD BANK. ac.AudioEvent.fromFile plays a loose')
    lines.append('--file on a loop with .pitch and .volume writable every frame, so an engine is')
    lines.append('--one looping event per recorded RPM, pitched to the RPM wanted and crossfaded')
    lines.append('--with its neighbour. Two load states are recorded per RPM, so four')
    lines.append('--events carry volume at any moment: two RPM neighbours by two load states.')
    lines.append('')
    lines.append('local RPMS = {')
    lines.append(',\n'.join('  %d' % r for r in rpms))
    lines.append('}')
    lines.append('')
    lines.append('--Where the noise comes from, relative to the car')
    lines.append('local SOURCE = vec3(%.3f, %.3f, %.3f)' % source)
    lines.append('')
    lines.append('--The samples stop at %d rpm and this engine runs to %s, so the top of the'
                 % (top, ('%d' % limiter) if limiter else 'an unknown limit'))
    lines.append('--range is the last sample pitched up. Clamped so it cannot become a whine.')
    lines.append('local MAX_PITCH = %.3f' % ceiling)
    lines.append('')
    lines.append('''local coast, power = {}, {}

for i = 1, #RPMS do
  local function load(suffix)
    local e = ac.AudioEvent.fromFile({
      filename = string.format('engine/EXH_%d%s.wav', RPMS[i], suffix),
      use3D = true,
      loop = true,
      --RESTORED, after being raised on a wrong diagnosis. When distant cars sounded strange
      --these were briefly 12 and 400, on the theory that forty events all sitting near two
      --percent were flickering across FMOD's virtualisation threshold. That was wrong: the
      --cause was CSP culling the script by LOD, so the pitch froze. The rolloff was never
      --involved, and the only thing raising it achieved was making faraway cars too loud.
      --
      --3 and 180 were settled by ear before any of that and are what they go back to.
      minDistance = 3,
      maxDistance = 180,
      --DOPPLER, AND IT IS ONLY EVER HEARD FROM A TV CAMERA.
      --
      --Doppler needs the listener and the source to be moving RELATIVE to each other. The
      --interior and chase cameras travel with the car, so there is none and this value does
      --nothing. A trackside replay camera is static while the car goes past, which makes it
      --the only view where the setting has any effect at all - so a fault that appears there
      --and nowhere else points straight at this line.
      --
      --At full strength it is roughly a fifth of a tone either side at 200 km/h, swinging
      --through zero as the car passes. That lands on top of the pitch shifting this script is
      --already doing, and on samples that are already stretched to cover the gaps between
      --recorded rpm points. The three stack.
      --
      --RULED OUT as the cause of the trackside problem - that turned out to be the script
      --being culled by LOD - so it is back on, but at a third rather than full. A car really
      --should change pitch as it passes a static camera; at full strength the swing lands on
      --top of the pitch shifting this script already does and on samples that are already
      --stretched between recorded rpm points.
      dopplerEffect = 0.33,
    }, true)
    e.volume = 0
    --HOW MUCH OF THE ENGINE REACHES THE COCKPIT, and it is a VOLUME, not a filter.
    --
    --Vanilla AC muffles the interior properly: an FMOD bank carries engine_ext and engine_int
    --as two separately authored recordings, and the interior one is genuinely filtered rather
    --than turned down. CSP's loose-file events cannot do that - ac.AudioEvent exposes only
    --cameraInteriorMultiplier, cameraExteriorMultiplier and cameraTrackMultiplier, all plain
    --volumes with no DSP anywhere on the event. With one sample set, quieter is the only
    --muffling available.
    --
    --CSP's own default is 0.25 and this was 0.75, chosen by ear when the donor bank's engine
    --was being muted and nothing else filled the cabin. It is now per-car: the exporter reads
    --the interior type and how open the body is, and writes the figure to
    --extension/engine_sound.ini. A luxury cabin is lined with deadening and a stripped sports
    --interior is not, and a convertible has no roof in the way at all.
    e.cameraInteriorMultiplier = __INTERIOR__
    e:setPosition(SOURCE, nil, nil, nil)
    e:start()
    return e
  end

  coast[i] = load('')
  power[i] = load('_P')
end''')

    if ambient:
        lines.append('')
        lines.append("""--WIND AND TYRE NOISE, which are not this engine and not this car.
--
--Every other sample here was recorded from this car's own engine. These two are the same
--files on every car, because wind is wind - and they exist at all because a car built with
--the silent sound bank has none of its own. The borrowed bank used to supply them.
--
--Neither is a recording of anything Kunos made: the tyre squeal is CC0 from BigSoundBank,
--and the wind is that plus generated noise for the air rush the recording lacks. See
--acTweaker/sounds/NOTICE.txt.""")

    if 'wind' in ambient:
        lines.append("""
local wind = ac.AudioEvent.fromFile({
  filename = 'engine/wind.wav',
  use3D = true,
  loop = true,
  minDistance = 3,
  maxDistance = 180,
}, false)

--Positioned like the engine events are, with nil for the vectors - the exhaust position is
--as good a place as any for wind and the direction of an omnidirectional loop means nothing.
--Passing vectors here got them the wrong way round: the signature is (pos, dir, up, vel).
wind:setPosition(SOURCE, nil, nil, nil)
wind.volume = 0
wind:start()""")

    #: How much of the stutter to mix into a lift. Zero on an engine Automation reports no
    #: surge for, and on any car exported before the figure existed - so the blow-off stays
    #: exactly as it was rather than gaining a noise nobody asked for. Defined up here
    #: because both the constant below and the firing code far below read it.
    surge = min(1.0, (aspiration or {}).get('surge', 0.0) / FULL_SURGE)

    if boost:
        lines.append("")
        lines.append("""--THE CHARGER, which the bank cannot supply.
--
--The script mutes the bank's own turbo a few lines down, and has to: a borrowed bank's turbo
--is the wrong car's, and AC drives it from THIS car's boost, so it follows the throttle
--convincingly enough to be mistaken for part of the engine. Muting it and putting nothing
--back is what left every turbocharged car with no charger sound at all.""")
        peak = aspiration['peak'] if aspiration else 1.0
        lines.append("local PEAK_BOOST = %.3f" % peak)

        #: HOW MUCH OF A NOISE THIS PARTICULAR CHARGER MAKES.
        #:
        #: Everything the script does with boost is divided by this car's own peak, so the
        #: layer sat in exactly the same place whatever the charger was doing - a 0.29 bar
        #: blower on a luxury barge and a 1.5 bar turbo were equally loud, which is not how
        #: either sounds. The shape still wants normalising (that is what tracks the spool);
        #: the LEVEL wants the absolute figure.
        #:
        #: THE EXPONENT IS SET BY THE CAP, not chosen for its own sake. Square-rooting put
        #: everything above 0.68 bar on the ceiling - which is most turbos - so the scaling
        #: stopped discriminating at exactly the point it was meant to. 0.20 spreads the real
        #: range of 0.3 to 2.5 bar smoothly underneath it and only clips the very top.
        #:
        #: Anchored at 0.30 bar either way, so the supercharged car that was judged by ear
        #: keeps the level it was approved at.
        #: The ceiling is reached at about 0.68 bar. It was 2.0, set with only a 0.29 bar
        #: car judged by ear; the first big-boost cars - a 2.04 bar twincharge and a 1.83 bar
        #: centrifugal - both came back too loud at it. 1.5 puts them at 0.33 against the
        #: 0.215 that was approved, which is still more for more boost without doubling it.
        #: TWO TURBOS ARE TWO SOURCES. Uncorrelated sources add as the square root of their
        #: number, so a twin is about 1.4x a single of the same size - and each wheel is
        #: already sized individually, so the pitch side needs nothing. Folded in BEFORE the
        #: cap, so a twin on high boost lands on the ceiling rather than sailing past it.
        turbos = max(1, (aspiration or {}).get('turbos', 1))
        level = min(1.5, max(0.8, (peak / 0.30) ** 0.20 * turbos ** 0.15))
        lines.append("local CHARGER_LEVEL = %.3f  --%.2f bar" % (level, peak))
        lines.append("local SURGE = %.3f  --how near this compressor runs to surging"
                     % surge)

    #: This turbo's note against the one that was tuned by ear. Falls back to no change at
    #: all for a car exported before the wheel size and pressure ratio were written out.
    pitch_scale = 1.0
    shaft = turbo_shaft_rpm((aspiration or {}).get('size', 0.0),
                            (aspiration or {}).get('ratio', 0.0))

    if shaft > 0:
        pitch_scale = (shaft / TURBO_REFERENCE_RPM) ** TURBO_PITCH_SOFTENING

    if 'turbo' in boost:
        lines.append("""
local turbo = ac.AudioEvent.fromFile({
  filename = 'engine/turbo.wav',
  use3D = true,
  loop = true,
  minDistance = 3,
  maxDistance = 120,
}, false)

turbo:setPosition(SOURCE, nil, nil, nil)
turbo.volume = 0

--MUFFLED FROM INSIDE, exactly as the engine is. Without this the cabin quietened
--the engine to __INTERIOR__ and left the charger at full strength, so from the driver's seat
--the turbo was over half the engine - in the band the ear is sharpest in - while
--reading as correct from outside. Three rounds of turning the volume down chased
--that, because the level was never the fault: the REFERENCE was being muffled and
--this was not.
turbo.cameraInteriorMultiplier = __INTERIOR__
turbo:start()""")

    if 'blowoff' in boost:
        lines.append("""
--NOT LOOPED. The valve fires once per lift and has to be restarted each time, which is what
--`false` here and the :stop() before :start() below are for.
local bov = ac.AudioEvent.fromFile({
  filename = 'engine/blowoff.wav',
  use3D = true,
  loop = false,
  minDistance = 3,
  maxDistance = 120,
}, false)

bov:setPosition(SOURCE, nil, nil, nil)
bov.volume = 0

--MUFFLED FROM INSIDE, exactly as the engine is. Without this the cabin quietened
--the engine to __INTERIOR__ and left the charger at full strength, so from the driver's seat
--the turbo was over half the engine - in the band the ear is sharpest in - while
--reading as correct from outside. Three rounds of turning the volume down chased
--that, because the level was never the fault: the REFERENCE was being muffled and
--this was not.
bov.cameraInteriorMultiplier = __INTERIOR__

--A LIFT IS MEASURED OVER TIME, not between frames. A throttle closing over half a second
--moves by almost nothing per frame, so comparing to the last frame either never fires or
--fires on noise. This follower lags the throttle by about 150 ms and the gap between them
--is what "lifted" means.
local gasLag = 0
local bovWait = 0""")

    #: Which blower this is, and so how its noise builds. Defaults to the Roots for a car
    #: exported before the type was written out, which is what it would have had anyway.
    rise = BLOWERS[(aspiration or {}).get('blower') or 'roots']['rise']


    #: THE ENGINE SPEED THE WHINE SAMPLE STANDS FOR.
    #:
    #: The sample is a blower turning at WHINE_BLOWER_RPM, so the engine speed that
    #: corresponds to depends on how hard this car's blower is driven. That drive ratio was
    #: ASSUMED to be 2:1 and is now measured - Automation reports the blower's shaft speed at
    #: the engine's max rpm, and this car's works out at 1.71:1, which had the note about 17%
    #: sharp. Every blower is geared differently and a guess cannot cover them.
    #:
    #: Falls back to the assumed ratio for a car exported before the figure was written.
    nominal = WHINE_NOMINAL_RPM
    drive = 0.0

    if aspiration and aspiration.get('charger_rpm') and aspiration.get('engine_rpm'):
        drive = aspiration['charger_rpm'] / max(aspiration['engine_rpm'], 1.0)

    if drive > 0.1:
        #: engine rpm at which THIS blower reaches the speed ITS sample was drawn at
        nominal = BLOWERS[(aspiration or {}).get('blower') or 'roots']['blower_rpm'] / drive

    if 'flutter' in boost and surge > 0.0:
        lines.append("""
--COMPRESSOR SURGE, which is a different event to the blow-off above and not a variant of it.
--A blow-off VENTS the pressure and is over; surge is the flow through the compressor
--breaking down and recovering several times a second because it could not get out. Both can
--happen on the same lift, which is why this is mixed with the valve rather than replacing it.
local flutter = ac.AudioEvent.fromFile({
  filename = 'engine/flutter.wav',
  use3D = true,
  loop = false,
  minDistance = 3,
  maxDistance = 120,
}, false)

flutter:setPosition(SOURCE, nil, nil, nil)
flutter.volume = 0

--MUFFLED FROM INSIDE, exactly as the engine is. Without this the cabin quietened
--the engine to __INTERIOR__ and left the charger at full strength, so from the driver's seat
--the turbo was over half the engine - in the band the ear is sharpest in - while
--reading as correct from outside. Three rounds of turning the volume down chased
--that, because the level was never the fault: the REFERENCE was being muffled and
--this was not.
flutter.cameraInteriorMultiplier = __INTERIOR__""")

    if 'whine' in boost:
        lines.append("""
--A SUPERCHARGER IS NOT A TURBO. Belt driven, so it turns with the crank: no lag, no valve,
--audible from idle, and its pitch follows RPM rather than boost.
local whine = ac.AudioEvent.fromFile({
  filename = 'engine/whine.wav',
  use3D = true,
  loop = true,
  minDistance = 3,
  maxDistance = 120,
}, false)

whine:setPosition(SOURCE, nil, nil, nil)
whine.volume = 0

--MUFFLED FROM INSIDE, exactly as the engine is. Without this the cabin quietened
--the engine to __INTERIOR__ and left the charger at full strength, so from the driver's seat
--the turbo was over half the engine - in the band the ear is sharpest in - while
--reading as correct from outside. Three rounds of turning the volume down chased
--that, because the level was never the fault: the REFERENCE was being muffled and
--this was not.
whine.cameraInteriorMultiplier = __INTERIOR__
whine:start()""")

    if 'skid' in ambient:
        lines.append("""
--ONE PER WHEEL. AC gives slip per wheel and CSP gives four skid slots, so four events
--squealing at slightly different moments and pitches is both free and much closer to a real
--car than one sample doing all of it - the front outside tyre lets go before the rest.
local skid = {}

for i = 0, 3 do
  local e = ac.AudioEvent.fromFile({
    filename = 'engine/skid.wav',
    use3D = true,
    loop = true,
    minDistance = 3,
    maxDistance = 140,
  }, false)
  e.volume = 0
  e:start()
  skid[i] = e
end

--WHERE THE SQUEAL STARTS. ndSlip is normalised slip: about 1 is the slip at peak grip, and
--a tyre is quiet until it is genuinely sliding. Below the threshold nothing plays at all,
--which is what stops the noise flickering on every small correction.
local SKID_START = 1.00
local SKID_RANGE = 0.60""")

    lines.append('''

--WHAT EACH EVENT IS HEADING TOWARDS, AND WHERE IT HAS GOT TO.
--
--Volumes used to be written straight to the events, which is fine until the rpm moves
--faster than the samples are spaced. Revving in NEUTRAL is the extreme case - no load, so
--the engine gains 250 rpm or more between frames while the samples at the bottom of the
--range sit 144 rpm apart. The crossfade between two neighbours then finishes inside a
--single frame: not a crossfade at all, but a hard switch, and forty of them in a second is
--the chopping that was left after the event count came down.
--
--So a volume travels to its target at a limited rate. Anything below FADE_SECONDS to cross
--full scale is inaudible as a fade and still long enough to be a splice rather than a step -
--and it gives FMOD a moment to make a virtualised voice real before it is needed at full
--volume, which the instant version never did.
local wantC, wantP, haveC, haveP = {}, {}, {}, {}

for i = 1, #RPMS do
  wantC[i], wantP[i], haveC[i], haveP[i] = 0, 0, 0, 0
end

local FADE_SECONDS = 0.06

local function approach(now, want, step)
  if now < want then
    now = now + step
    if now > want then now = want end
  elseif now > want then
    now = now - step
    if now < want then now = want end
  end
  return now
end

function script.update(dt)
  --The donor bank is still loaded and would otherwise play over the top of this
  ac.CarAudioTweak.setVolume(ac.CarAudioEventID.EngineExt, 0)
  ac.CarAudioTweak.setVolume(ac.CarAudioEventID.EngineInt, 0)
  --TRANSMISSION GOES TOO, and it is the one that gets noticed. The donor is chosen
  --for its rev range, not its gearbox, so a lazy V8 can end up borrowing a bank whose
  --straight-cut whine sings away underneath - which is exactly what a Lamborghini
  --Countach bank did to a 4000 rpm sedan. The engine sounded right and the gearbox
  --did not. Shift sounds are left alone: a clunk from the wrong car is far less
  --noticeable than a continuous tone, and silence there would be worse than both.
  ac.CarAudioTweak.setVolume(ac.CarAudioEventID.Transmission, 0)

  --AND THE TWO ENGINE SOUNDS THAT ARE NOT CALLED "ENGINE".
  --
  --The donor bank carries a TURBO and a LIMITER as separate events, and muting EngineExt,
  --EngineInt and Transmission leaves both of them playing. They are the wrong engine's, they
  --are continuous and tonal rather than a passing clunk, and AC drives them from this car's
  --boost and rev limit - so they follow the throttle convincingly enough to be mistaken for
  --part of the engine note.
  --
  --This is why a car sounded worse ON TRACK than in the showroom: on track it sits under
  --boost and near the limiter, and a borrowed turbo whistle over the top reads as the engine
  --being high-pitched. In a showroom neither event has much reason to play.
  ac.CarAudioTweak.setVolume(ac.CarAudioEventID.Turbo, 0)
  ac.CarAudioTweak.setVolume(ac.CarAudioEventID.Limiter, 0)

  --BACKFIRES ARE LEFT ALONE, on the same reasoning as the shift sounds: a transient from the
  --wrong car is far less noticeable than a continuous tone, and silence on overrun would be
  --worse than a borrowed pop.
''' + (ELECTRIC_GEAR_SILENCE if electric else '') + '''
  local rpm = car.rpm
''')

    if ambient:
        lines.append("""
  --The bank's own wind and tyre noise go, for the same reason the engine's did: with a
  --borrowed bank they are the wrong car's, and with the silent bank they are nothing at all.
  --Muting something that is already silent costs nothing.""")

    if 'wind' in ambient:
        lines.append("""  ac.CarAudioTweak.setVolume(ac.CarAudioEventID.Wind, 0)""")

    if 'skid' in ambient:
        lines.append("""
  for i = 0, 3 do
    ac.CarAudioTweak.setVolume(ac.CarAudioEventID.SkidExtLF + i, 0)
    ac.CarAudioTweak.setVolume(ac.CarAudioEventID.SkidIntLF + i, 0)
    ac.CarAudioTweak.setVolume(ac.CarAudioEventID.WheelLF + i, 0)
  end""")

    if 'wind' in ambient:
        lines.append("""
  --WIND, from speed alone. Rising a little faster than linear because air noise goes with
  --roughly the square of speed, and pitched up with it so it tightens rather than just
  --getting louder.
  local fast = math.min(car.speedKmh / 250.0, 1.4)
  wind.volume = %.2f * fast ^ 1.6
  wind.pitch = 0.72 + 0.55 * fast""" % (0.85 * 1.0))

    if 'skid' in ambient:
        lines.append("""
  --TYRE NOISE, per wheel, from how far past grip that wheel is.
  for i = 0, 3 do
    local nd = car.wheels[i].ndSlip
    local live = (nd - SKID_START) / SKID_RANGE

    if live < 0 then live = 0 elseif live > 1.3 then live = 1.3 end

    --A knee rather than a straight line: a tyre makes almost nothing at the edge of grip
    --and a great deal once it is sliding.
    skid[i].volume = live ^ 1.35
    skid[i].pitch = 0.88 + 0.26 * live
  end""")

    if boost:
        lines.append("""
  --HOW HARD IT IS BLOWING, as a fraction of what this engine actually makes. AC reports
  --boost in its own units; dividing by the car's own peak keeps the layer in the same place
  --on a mild turbo and a big one.
  local blowing = car.turboBoost / PEAK_BOOST

  if blowing < 0 then blowing = 0 elseif blowing > 1.4 then blowing = 1.4 end""")

    if 'turbo' in boost:
        lines.append("""
  --Rising a little faster than the boost itself, and pitching up with it - a compressor
  --sings higher as the shaft speeds up, and that rise is most of what spool sounds like.
  --QUIETER THAN THE BLOWER AT THE SAME LEVEL, on purpose. 0.22 was shared with the whine and
  --came out clearly too loud on the first turbo car heard, at a setting the whine was fine
  --at. The reason is not the boost scaling: a turbo whistles around 3.3 kHz where a Roots
  --buzzes around 1.2 kHz, and hearing is most sensitive between roughly 2 and 5 kHz - so the
  --same amplitude simply IS louder up there. It is a property of the sample, so it belongs in
  --the sample's own constant rather than in the level shared with everything else.
  --
  --0.22 was clearly too loud, and 0.13 - which put this car level with the whine at 0.212 -
  --was STILL too loud. So parity with the blower is not the right target either, and the
  --2-5 kHz sensitivity above is the reason: matching amplitudes does not match loudness. It
  --sits below the whine now rather than beside it.
  turbo.volume = 0.075 * CHARGER_LEVEL * blowing ^ 1.15
  turbo.pitch = (0.55 + 0.85 * blowing) * %.3f""" % pitch_scale)

    if 'blowoff' in boost:
        lines.append("""
  --THE VALVE. Fires when the throttle has dropped sharply against the follower AND there is
  --boost to dump - without the second test it goes off every time you lift off idle, which
  --is a noise no car makes.
  local lag = 1 - math.exp(-dt / 0.15)
  gasLag = gasLag + (car.gas - gasLag) * lag
  bovWait = bovWait - dt

  if bovWait <= 0 and blowing > 0.30 and (gasLag - car.gas) > 0.20 then
    --SCALED BY WHAT THIS TURBO ACTUALLY MAKES. This was `blowing`, which is divided by the
    --car's own peak, so a 0.4 bar economy turbo let go exactly as hard as a 2 bar one - the
    --same fault the whine had.
    bov.volume = math.min(1, blowing) * 0.21 * CHARGER_LEVEL * (1 - 0.45 * SURGE)
    bov:stop()
    bov:start()
    bovWait = 0.45""")

        #: SEPARATE APPEND, because the event only exists on an engine that surges. Left in
        #: the block above it would be a nil index on every other car - and Lua raises that
        #: at the moment of the first lift, in game, rather than when the script loads.
        if 'flutter' in boost and surge > 0.0:
            lines.append("""
    --and the stutter over the top of it. The valve is ducked a little as it comes up: on a
    --real engine the two share one pressure, so what goes into stalling the compressor does
    --not also come out of the vent.
    flutter.volume = math.min(1, blowing) * 0.25 * CHARGER_LEVEL * SURGE
    flutter:stop()
    flutter:start()""")

        lines.append("  end")

    if 'whine' in boost:
        lines.append("""
  --Geared to the engine, so this follows revs. Throttle only opens it up a little: a blower
  --is audible off the throttle too, which is exactly what distinguishes it from a turbo.
  --
  --PITCH IS PROPORTIONAL TO RPM, against the engine speed the sample was drawn at rather
  --than against this car's limiter. The lobes pass at a rate set by shaft speed, so twice
  --the revs is twice the frequency - there is no offset term in that. The floor is only to
  --keep the resampling from turning to mush down near idle.
  --
  --Measured against 6000 rpm because that is what whine.wav represents; a low-revving engine
  --should sound lower than a screamer, and dividing by each car's own limiter would have
  --hidden that by putting every blower at the same note at redline.
  local spin = rpm / %.0f

  --PITCH may run past the reference; VOLUME may not. Squaring an overshoot is what turned a
  --spin of 1.5 into more than double the level intended at 1.0 - the curve is meant to say
  --how the blower comes IN, not to keep growing once it is all the way in.
  local heard = spin

  if heard > 1.0 then heard = 1.0 end
  if spin > 1.5 then spin = 1.5 end

  --Quieter than it was by more than half. The engine layers sum to 1.0 between them, so the
  --old 0.50 ceiling put the blower level with the entire engine; it is a layer over the top
  --of one, not a second engine.
  --HOW IT COMES IN. A Roots or a screw shifts a fixed volume per turn, so it is there from
  --idle and builds steadily. A centrifugal is an impeller: its boost goes with the SQUARE of
  --shaft speed, so it is nearly silent low down and arrives hard at the top. Squaring the rpm
  --term is that difference, and it is the same exponent the boost itself follows.
  whine.volume = (%.2f + %.2f * heard ^ %.1f) * (0.45 + 0.55 * car.gas) * CHARGER_LEVEL
  whine.pitch = math.max(0.30, spin)""" % (
            (nominal,) + ((0.02, 0.20, 2.0) if rise > 1.5 else (0.07, 0.15, 1.0))))

    lines.append('''
  for i = 1, #RPMS do
    wantC[i], wantP[i] = 0, 0
  end

  --An engine that is not turning makes no noise, and pitching a sample that far down
  --produces a groan rather than silence. The fade below still runs, so it dies away
  --rather than cutting off.
  if rpm >= 300 then
    local a = 1

    while a < #RPMS - 1 and RPMS[a + 1] < rpm do
      a = a + 1
    end

    local b = math.min(a + 1, #RPMS)
    local span = RPMS[b] - RPMS[a]
    local t = span > 0 and math.min(math.max((rpm - RPMS[a]) / span, 0), 1) or 0

    --Throttle picks between the two recorded load states
    local gas = math.min(math.max(car.gas, 0), 1)

    --Below the lowest recorded sample there is nothing to reach for but the bottom one,
    --and dragging it down far enough turns an engine into a groan. Fade out instead.
    local low = 1

    if rpm < RPMS[1] then
      low = math.max(0, (rpm - 300) / (RPMS[1] - 300))
    end

    wantC[a], wantP[a] = (1 - t) * low * (1 - gas), (1 - t) * low * gas
    wantC[b], wantP[b] = t * low * (1 - gas), t * low * gas
  end

  local step = dt / FADE_SECONDS

  if step > 1 then step = 1 end

  local wantTotal, haveTotal = 0, 0

  for i = 1, #RPMS do
    haveC[i] = approach(haveC[i], wantC[i], step)
    haveP[i] = approach(haveP[i], wantP[i], step)
    wantTotal = wantTotal + wantC[i] + wantP[i]
    haveTotal = haveTotal + haveC[i] + haveP[i]
  end

  --HOLD THE TOTAL WHILE THE CROSSFADE MOVES.
  --
  --Fading at a limited rate fixes the hard switch but introduces its own fault: what is
  --fading in has not arrived while what is fading out has partly gone, so the total dips.
  --Measured on a neutral snap it fell to 0.60 - not a hole, but a loudness wobble, and
  --audible as exactly the unevenness that was left after the fade went in.
  --
  --Scaling the whole set back up to the total it was asked for keeps the level steady and
  --changes nothing about WHICH samples are playing or in what proportion to each other.
  --Guarded so it cannot divide by nothing, or turn a fading tail into a roar as it dies.
  local scale = 1

  if haveTotal > 0.02 and wantTotal > 0.02 then
    scale = wantTotal / haveTotal

    if scale > 2.5 then scale = 2.5 end
  end

  for i = 1, #RPMS do

    local vc, vp = haveC[i] * scale, haveP[i] * scale

    if vc > 0.0005 or vp > 0.0005 then
      --Pitch only matters on something audible, and a sample far from the current rpm
      --would ask for a ratio the clamp has to catch anyway.
      local pitch = math.min(math.max(rpm / RPMS[i], 0.80), MAX_PITCH)
      coast[i].pitch = pitch
      power[i].pitch = pitch
    end

    coast[i].volume = vc
    power[i].volume = vp
  end

  --DIAGNOSTICS, written once a second to the Custom Shaders Patch log.
  --
  --Added because the same symptom - our engine in the showroom, the donor bank on track -
  --survived three different theories about why. Guessing again is worse than asking the
  --game. Each line says whether update is running at all, what rpm it sees, how much volume
  --our own events are carrying, and crucially whether the mute on the donor's engine is
  --still zero when read back. If AC is overwriting it every frame, that is what shows.
  __diag = (__diag or 0) + dt

  if __diag > 1.0 then
    __diag = 0

    local sum = 0

    for i = 1, #RPMS do
      sum = sum + haveC[i] + haveP[i]
    end

    --EVERY EVENT THE DONOR BANK CAN PLAY, not just the ones being muted. The bank carries
    --seventeen and only five are silenced; wind, bodywork, dirt and the skids all belong to
    --a car this one is not, and all of them only exist while moving - which is exactly the
    --difference between a showroom and a track. Reporting the whole set stops the next
    --theory being a guess.
    local names = {
      [0] = 'engineExt', [1] = 'engineInt', [2] = 'gearExt', [3] = 'gearInt',
      [4] = 'bodywork', [5] = 'wind', [6] = 'dirt', [7] = 'downshift',
      [8] = 'horn', [9] = 'gearGrind', [10] = 'backfireExt', [11] = 'backfireInt',
      [12] = 'tcExt', [13] = 'tcInt', [14] = 'transmission', [15] = 'limiter',
      [16] = 'turbo', [20] = 'wheelLF', [30] = 'skidIntLF', [40] = 'skidExtLF'
    }

    local audible = ''

    for id, label in pairs(names) do
      local v = ac.CarAudioTweak.getVolume(id)

      --nan means the bank has no such event at all, which is information rather than noise
      if v ~= v then
        audible = audible .. string.format(' %s=absent', label)
      elseif v > 0.001 then
        audible = audible .. string.format(' %s=%.2f', label, v)
      end
    end

    ac.log(string.format('acTweaker engine: rpm %.0f gas %.2f speed %.0f | ours %.3f |'
      .. ' donor still audible:%s', car.rpm, car.gas, car.speedKmh or 0, sum,
      (audible ~= '') and audible or ' none'))
  end
end''')

    #: Substituted after the block is assembled, not inside it - the script is one
    #: long literal, so a format expression written in there would reach the
    #: generated Lua verbatim.
    out = '\n'.join(lines).replace('__INTERIOR__', '%.2f' % interior)

    #: The diagnostic block is kept only when asked for - a car in normal use must
    #: not write a line a second into the patch log. Cut at its own comment marker,
    #: which is why that marker is a fixed string rather than prose.
    if not diagnose:
        marker = '  --DIAGNOSTICS, written once a second'

        if marker in out:
            out = out[:out.index(marker)].rstrip() + '\nend'

    return out + '\n'


MARK_OPEN = '; >>> acTweaker engine sound - regenerate rather than editing'
MARK_CLOSE = '; <<< acTweaker engine sound'

#: THE TOOL WAS CALLED acTuner UNTIL 2026-09-01, and cars installed before that carry the old
#: markers. The replacement below finds a block by its OPENING marker, so renaming without
#: this would leave the old block in place and add a second one beside it - two [SCRIPT_...]
#: sections, which is exactly the doubling the markers exist to prevent. Only ever written
#: with the current name; the old pair is recognised so it gets cleaned up on the next run.
LEGACY_MARKS = [
    ('; >>> acTuner engine sound - regenerate rather than editing',
     '; <<< acTuner engine sound'),
]


def _without_orphan_block(rest):
    """What follows an opening marker that lost its closing one, less our own section.

    Our block is exactly one [SCRIPT_...] section of key = value lines. If the orphaned marker
    still heads that, the section is dropped up to the next header or comment; anything else is
    left exactly as it was, since there is no telling where a hand-edited block was meant to end.
    """
    lines = rest.splitlines(True)
    i = 0

    while i < len(lines) and not lines[i].strip():
        i += 1

    if i < len(lines) and lines[i].strip() == '[SCRIPT_...]':
        i += 1

        while i < len(lines) and not lines[i].lstrip().startswith(('[', ';')):
            i += 1

        return ''.join(lines[i:])

    return rest


def register_script(car, log):
    """Add the [SCRIPT_...] block to ext_config.ini, replacing our own previous one.

    The exporter rewrites this file on every export, so the block goes missing regularly and
    this has to be safe to run again and again. Only the region between our two markers is
    touched, so anything the exporter or the user put there survives."""
    ext = os.path.join(car, 'extension')

    if not os.path.isdir(ext):
        os.makedirs(ext)

    path = os.path.join(ext, 'ext_config.ini')
    text = io.open(path, encoding='utf-8', errors='replace').read() if os.path.isfile(path) else ''

    had = MARK_OPEN in text

    for opener, closer in [(MARK_OPEN, MARK_CLOSE)] + LEGACY_MARKS:
        while opener in text:
            head, rest = text.split(opener, 1)

            if closer in rest:
                text = head + rest.split(closer, 1)[1]
            else:
                #: AN OPENING MARKER WITH NO CLOSING ONE - a hand edit, or a write cut short by
                #: a file Content Manager held open. This used to throw away EVERYTHING after the
                #: opener, and since the exporter carries our block over into a file it regenerates,
                #: that could be every section below it: lamps, the dash display, hand edits. Now
                #: only our own section goes and whatever follows it is kept.
                text = head + _without_orphan_block(rest)

    #: EVERY ONE OF THESE MATTERS, and the block used to carry none of them.
    #:
    #: ACTIVE_FOR_LOD is the one that bites. CSP stops running a car's script once the car
    #: drops to a further LOD, and LOD switching is by distance - so past a certain range
    #: script.update simply stopped being called. The looping events carried on at whatever
    #: pitch was set last, which is heard as the engine locking to one note as the car gets
    #: far away. Nothing about the audio was wrong; the script had just stopped.
    #:
    #: SKIP_FRAMES defaults to 1, meaning the script runs every OTHER frame. The fades here
    #: are computed from dt so they survive that, but pitch is not interpolated and half rate
    #: makes it steppier for nothing.
    #:
    #: ACTIVE_FOR_UNFOCUSED matters for replays and for any car that is not the one being
    #: driven - without it, every other car on the grid has this exact problem permanently.
    text = text.rstrip() + '\n\n' + MARK_OPEN + '\n'
    text += '[SCRIPT_...]\n'
    text += 'SCRIPT = engine.lua\n'
    text += 'SKIP_FRAMES = 0\n'
    text += 'ACTIVE_FOR_UNFOCUSED = 1\n'
    text += 'ACTIVE_FOR_LOD = D\n'
    text += 'ACTIVE_FOR_NEAREST = 16\n'
    text += MARK_CLOSE

    io.open(path, 'w', encoding='utf-8', newline='\n').write(text)
    log('%s ext_config.ini' % ('updated the block in' if had else 'added a [SCRIPT_...] block to'))


# -------------------------------------------------------------------------- the job

def verify(car, log=print):
    """Read back the three things a working car needs, and refuse to claim success without.

    A CAR IS SILENT UNLESS ALL THREE ARE PRESENT - the samples, engine.lua, and the block in
    ext_config.ini that tells CSP to run it - and they are written at three different moments
    by three different pieces of code. This was found the hard way: a car came back with 40
    samples and a script written, no block, and an install that had said "Done". The samples
    and the lua were on disk, so nothing looked wrong until the car was driven and made no
    noise at all.

    The cause of that particular run is not known - most likely ext_config.ini was locked by
    Content Manager or the game holding it open. Rather than guess at it, this checks the
    outcome, which covers every cause including ones not thought of.
    """
    ext = os.path.join(car, 'extension')
    engine = os.path.join(ext, 'engine')
    missing = []

    wavs = [f for f in os.listdir(engine)
            if f.lower().endswith('.wav')] if os.path.isdir(engine) else []

    if not wavs:
        missing.append('no samples in extension/engine')

    if not os.path.isfile(os.path.join(ext, 'engine.lua')):
        missing.append('no extension/engine.lua')

    config = os.path.join(ext, 'ext_config.ini')
    text = io.open(config, encoding='utf-8',
                   errors='replace').read() if os.path.isfile(config) else ''

    if MARK_OPEN not in text or 'SCRIPT = engine.lua' not in text:
        missing.append('ext_config.ini has no [SCRIPT_...] block, so CSP will never run the '
                       'engine script and the car will be silent')

    if missing:
        raise SoundError('The install did not complete: %s. Close Content Manager and the '
                         'game if either is open on this car, then run it again.'
                         % '; '.join(missing))

    log('verified: %d samples, engine.lua, and the script block are all in place'
        % len(wavs))


def read_aspiration(car, log=print):
    """What is forcing air into this engine, and how hard.

    Written by the exporter into engine_sound.ini. A car exported before that existed reads as
    naturally aspirated, which is the safe answer: no layer is added and nothing changes.
    """
    ini = os.path.join(car, 'extension', 'engine_sound.ini')
    kind = (_ini_value(ini, 'TYPE', section='ASPIRATION') or 'natural').strip().lower()

    if kind not in ('turbo', 'supercharger', 'twincharged'):
        return None

    def number(key, fallback):
        try:
            return float(_ini_value(ini, key, section='ASPIRATION'))
        except (TypeError, ValueError):
            return fallback

    peak = number('PEAK_BOOST', 0.0)

    #: Boost of zero with a charger fitted is a contradiction the script cannot divide by.
    if peak <= 0.01:
        log('%s fitted but no boost figure, so no charger sound' % kind)
        return None

    #: WHICH BLOWER. Three machines that sound nothing alike, and every one of them was
    #: getting the Roots. A car exported before this reads 'none' and falls back to Roots,
    #: which is what it would have had anyway.
    blower = (_ini_value(ini, 'SUPERCHARGER', section='ASPIRATION') or '').strip().lower()

    if blower not in BLOWERS:
        blower = 'roots'

    found = {'kind': kind, 'peak': peak, 'rpm': number('PEAK_BOOST_RPM', 0.0),
             'blower': blower, 'size': number('CHARGER_SIZE', 0.0),
             #: All zero on a car exported before these were written, and every use below
             #: falls back to the old assumed value when they are - so an old car sounds
             #: exactly as it did rather than breaking.
             'charger_rpm': number('CHARGER_RPM_MAX', 0.0),
             'engine_rpm': number('ENGINE_RPM_MAX', 0.0),
             'ratio': number('PRESSURE_RATIO', 0.0),
             'surge': number('SURGE', 0.0),
             #: The real one, from Automation's own 1/2/4 column. CHARGER_COUNT is still read
             #: so a car exported before the rename keeps working, but it counted aspiration
             #: ITEMS and read 1 on a twin-turbo.
             'turbos': int(number('TURBO_COUNT', 0)) or int(number('CHARGER_COUNT', 1)),
             'vgt': (_ini_value(ini, 'VGT', section='ASPIRATION') or '0').strip() == '1',
             'bearing': (_ini_value(ini, 'BEARING', section='ASPIRATION')
                         or 'unknown').strip().lower()}
    log('%s%s, %.2f bar peak%s' % (kind,
        (' (%s)' % blower) if kind != 'turbo' else '', peak,
        (' at %.0f rpm' % found['rpm']) if found['rpm'] > 0 else ''))
    return found


#: The three superchargers, and how each one behaves.
#:
#: `sample` is the file to install as the car's whine.wav - the script always plays a file of
#: that name, so the character lives in the sample rather than in the generated code.
#:
#: `rise` is the exponent on rpm in the volume curve, and it is the one number that is not
#: taste. A positive-displacement blower shifts a fixed volume per turn, so its output - and
#: its noise - climbs roughly with rpm. A centrifugal is an impeller: its boost goes with the
#: SQUARE of shaft speed, so it is nearly silent low down and arrives hard at the top, which
#: is the whole reason it feels different to drive.
#: `blower_rpm` is THE SHAFT SPEED ITS SAMPLE WAS DRAWN AT, and it is per blower because the
#: three machines do not turn at remotely similar speeds. A Roots on a 2:1 pulley is doing
#: 12,000 rpm; a centrifugal has an internal step-up on top of the pulley and one measured car
#: reports 88,286.
#:
#: This was a single constant of 12,000 for all three - a Roots figure - so a centrifugal's
#: sample was treated as representing the blower at 1,142 ENGINE rpm. Everything above 2,000
#: rpm then sat at the top of the curve, and with the squared rise that is 0.94 against an
#: approved 0.215: loud at idle and deafening everywhere else.
BLOWERS = {
    'roots': {'sample': 'whine', 'rise': 1.0, 'blower_rpm': 12000.0},
    'screw': {'sample': 'whine_screw', 'rise': 1.0, 'blower_rpm': 20000.0},
    'centrifugal': {'sample': 'whine_centrifugal', 'rise': 2.0, 'blower_rpm': 51000.0},
}


#: What each kind of charger needs beside the engine.
BOOST_SOUNDS = {
    'turbo': ('turbo', 'blowoff', 'flutter'),
    'supercharger': ('whine',),
    'twincharged': ('whine', 'turbo', 'blowoff', 'flutter'),
    #: SEQUENTIAL AND COMPOUND ARE TURBOS. They became distinguishable the moment
    #: AspirationType was read properly, and a dict keyed by name silently gives a type it
    #: has never heard of NOTHING - so the first sequential car exported would have had no
    #: charger sound at all, which is a worse failure than calling it a plain turbo.
    'sequential': ('turbo', 'blowoff', 'flutter'),
    'compound': ('turbo', 'blowoff', 'flutter'),
}

#: SURGE AT WHICH THE FLUTTER IS AT FULL STRENGTH.
#:
#: Automation reports StressSurge per engine, and this converts it to how much stutter to mix
#: in against the clean blow-off. CALIBRATED 2026-09-06 against five exported cars, having
#: been a guess from one before that:
#:
#:      0.0000  a ball-bearing single turbo, and a twincharged roots-plus-turbo
#:      0.0327  the MS5, a standard-geometry journal turbo
#:      0.3089  a centrifugal supercharger
#:      0.4917  a twin-scroll turbo at 2.55 bar
#:
#: So the range runs to about 0.5, and the first guess of 0.05 was TEN TIMES too small -
#: every engine that surged at all was pinned at full flutter, and the MS5 was sitting at
#: 0.65 when the measurement says it barely surges.
#:
#: An engine with no surge gets none of it, which was the only part that was ever certain.
FULL_SURGE = 0.50


def copy_boost(car, aspiration, log=print):
    """Install the charger sounds this car needs. Returns what was installed.

    ON BY DEFAULT, unlike wind and tyre noise, and the difference is which gap is being
    filled. The script MUTES the bank's own turbo - it has to, because a borrowed bank's
    turbo is the wrong car's and follows this car's boost convincingly enough to be mistaken
    for the engine. Muting it and putting nothing back leaves a turbocharged car with no
    charger sound at all, which is what happened until now.
    """
    if not aspiration:
        return []

    out = os.path.join(car, 'extension', 'engine')
    installed = []

    for name in BOOST_SOUNDS.get(aspiration['kind'], ()):
        #: The whine is the only one that varies. It is installed under the plain name
        #: whatever it came from, so the script has one filename to play.
        wanted = name

        if name == 'whine':
            wanted = BLOWERS[aspiration.get('blower', 'roots')]['sample']

        source = os.path.join(SOUNDS, wanted + '.wav')

        #: SAY SO. This skipped quietly at first, and because a missing file only means one
        #: fewer event rather than an error, a turbocharged car came out with no charger
        #: layer at all while the log read exactly like a success.
        if not os.path.isfile(source):
            log('%s.wav is missing, so the %s gets no %s'
                % (wanted, aspiration['kind'], name))
            continue

        with io.open(source, 'rb') as src:
            data = src.read()

        with io.open(os.path.join(out, name + '.wav'), 'wb') as dst:
            dst.write(data)

        installed.append(name)

    if installed:
        log('%s installed for the %s%s' % (' and '.join(installed), aspiration['kind'],
            (' (%s)' % aspiration['blower']) if 'whine' in installed else ''))

    return installed


def mirror_to_export(car, log=print, export_root=None):
    """Put the script block in the export folder too, so a re-export keeps working sound.

    THE BLOCK DIES AT THE COPY, not at the export. acTweaker writes to the car in
    content/cars; the exporter writes to the export folder; and the block is lost when one is
    copied over the other. The exporter now carries over any block it finds in the file it is
    about to rewrite - so putting one there closes the loop, and the normal round of
    re-export, copy, drive keeps its sound without acTweaker being run again.

    Best effort by design. No export folder, a different name, no permission - none of that is
    a failure, it only means the old behaviour, where a re-export reverts the car to the donor
    engine until the sound job runs again.
    """
    try:
        import enginesim
        #: The export folder the user set in Paths, if any - without it a non-default export
        #: folder was never found and the block silently never mirrored
        export = enginesim.find_export(car, export_root)
    except Exception:                                             # noqa: BLE001
        return False

    ext = os.path.join(export, 'extension')

    if not os.path.isdir(ext):
        try:
            os.makedirs(ext)
        except OSError:
            return False

    try:
        register_script(export, lambda *a: None)
    except Exception as problem:                                  # noqa: BLE001
        log('could not update the export folder (%s), so a re-export will need this job '
            'run again' % problem)
        return False

    log('block mirrored to the export, so a re-export keeps it')
    return True


def install(car, source_path, log=print, ambient_sounds=False, electric=False, export_root=None):
    """Convert a BeamNG export's engine samples into CSP engine sound on an AC car."""
    if not os.path.isdir(os.path.join(car, 'data')):
        raise SoundError('%s does not look like an AC car folder - it has no data folder.'
                         % car)

    source = Source(source_path)

    try:
        engine_hash, samples = source.find_samples()
        log('engine %s: %d rpm points' % (engine_hash, len(samples)))

        rpms = sorted(samples)

        #: A SINGLE SET IS ALLOWED NOW. This used to require both load states at every rpm
        #: and drop any point missing one, which was right when the samples came from a
        #: source that always shipped pairs. A recorder driven by hand often produces one
        #: sweep, and refusing that outright would have meant no sound at all rather than
        #: sound that does not change with load.
        #:
        #: Where a point has only one variant, that variant is used for both. The blend
        #: script still crossfades by rpm; it simply stops distinguishing throttle.
        for r in rpms:
            if '' not in samples[r] and '_P' in samples[r]:
                samples[r][''] = samples[r]['_P']
            elif '_P' not in samples[r] and '' in samples[r]:
                samples[r]['_P'] = samples[r]['']

        usable = [r for r in rpms if '' in samples[r] and '_P' in samples[r]]

        #: THINNED, EVENLY, KEEPING BOTH ENDS. Every point kept becomes a looping event that
        #: lives for the whole session, and the blend only ever plays the two bracketing the
        #: current rpm - so past a few dozen the extra points cost voices and memory and buy
        #: nothing audible. The ends are kept explicitly because losing the top one is what
        #: makes the blend pitch a low sample far up near the limiter, which is the one
        #: artefact that really does sound wrong.
        if len(usable) > MAX_RPM_POINTS:
            #: SPACED BY RATIO, NOT BY RPM. What a sample has to do is stretch in pitch to
            #: cover the gap to its neighbour, and pitch is a ratio - so evenly spaced rpm
            #: values are the wrong shape. 800 to 1212 is half an octave; 6500 to 6912 is
            #: nothing. Linear spacing spends most of its points where they buy least and
            #: leaves the bottom of the range stretched hardest, which is where an engine
            #: idles and where stretching is most audible.
            #:
            #: Geometric spacing gives every neighbour the same ratio, so the worst stretch
            #: any sample faces is the same everywhere and is as small as the budget allows.
            lo, hi = float(usable[0]), float(usable[-1])
            keep = set()

            for i in range(MAX_RPM_POINTS):
                want = lo * ((hi / lo) ** (i / float(MAX_RPM_POINTS - 1)))
                keep.add(min(usable, key=lambda r, w=want: abs(r - w)))

            keep = sorted(keep)
            worst = max(keep[i + 1] / float(keep[i]) for i in range(len(keep) - 1))
            log('%d rpm points thinned to %d, %d..%d, worst pitch stretch %.0f%%'
                % (len(usable), len(keep), keep[0], keep[-1], (worst - 1) * 100))
            usable = keep

        paired = sum(1 for r in usable if samples[r][''] != samples[r]['_P'])

        if len(usable) < 4:
            raise SoundError('Only %d usable rpm points. At least 4 are needed to blend '
                             'an engine across its rev range.' % len(usable))

        if paired == 0:
            log('one load state only - throttle will not change the note')
        elif paired != len(usable):
            log('%d of %d rpm points have both load states'
                % (paired, len(usable)))

        log('reading %d files...' % (len(usable) * 2))

        loaded = {}
        peak = 0.0
        channels = rate = 0

        for rpm in usable:
            for suffix in ('', '_P'):
                name = samples[rpm][suffix]
                tag, ch, hz, bits, data = _read_wav(source.read(name), name)
                vals = _to_floats(tag, bits, data, name)
                loaded[(rpm, suffix)] = vals
                channels, rate = ch, hz

                for v in vals:
                    a = -v if v < 0 else v
                    if a > peak:
                        peak = a

        log('%d ch, %d Hz, peak %.4f across the whole set' % (channels, rate, peak))

        #: ONE gain for every sample. The loudness difference between them is the engine
        #: getting louder with revs, and normalising each file on its own destroys exactly
        #: that. Automation's floats peak around 0.1, so this is a large number by design.
        gain = (TARGET_PEAK / peak) if peak > 0 else 1.0

        #: SCALED BY HOW LOUD THE CAR ACTUALLY IS. Normalising to a fixed peak makes every
        #: car equally loud from outside, which is wrong: a deadened luxury cruiser and a
        #: stripped racer came out the same. The exporter works the figure out from
        #: Automation's own noise result and writes it to engine_sound.ini.
        gain *= read_exterior(car, log)
        log('single gain applied to all: %.2fx' % gain)

        out = os.path.join(car, 'extension', 'engine')

        #: EMPTIED FIRST. Each run writes a sample per rpm point it kept, and a different
        #: run keeps different points - so without this the folder accumulates every set
        #: ever installed. Found at 110 files where 40 were expected, from three runs at
        #: different point counts. The strays are not referenced by the script and are
        #: inaudible, which is exactly why nobody would notice them: they just ship with the
        #: car as dead weight and misrepresent what it is actually playing.
        if os.path.isdir(out):
            for stale in os.listdir(out):
                if stale.lower().endswith('.wav'):
                    os.remove(os.path.join(out, stale))
        else:
            os.makedirs(out)

        trimmed = 0

        for rpm in usable:
            for suffix in ('', '_P'):
                vals = loaded[(rpm, suffix)]
                cut = _whole_cycles(vals, rate, rpm, channels)

                if len(cut) < len(vals):
                    trimmed += 1

                _write_wav16(os.path.join(out, 'EXH_%d%s.wav' % (rpm, suffix)),
                             channels, rate, cut, gain)

        if trimmed:
            log('%d of %d samples trimmed to whole engine cycles, so they loop cleanly'
                % (trimmed, len(usable) * 2))

        written = sum(os.path.getsize(os.path.join(out, f)) for f in os.listdir(out))
        log('%d files written, %.1f MB' % (len(usable) * 2, written / 1048576.0))

        ambient = copy_ambient(car, log, enabled=ambient_sounds)
        aspiration = read_aspiration(car, log)
        boost = copy_boost(car, aspiration, log)

        limiter = read_limiter(car)
        position = read_exhaust_position(car) or DEFAULT_SOURCE

        log('limiter %s, sound source at %.2f, %.2f, %.2f'
            % (('%d rpm' % limiter) if limiter else 'not found in engine.ini',
               position[0], position[1], position[2]))

        if limiter and limiter > usable[-1]:
            log('samples stop at %d rpm, so the top %d rpm is the last one pitched up by %.0f%%'
                % (usable[-1], limiter - usable[-1], 100.0 * (limiter / usable[-1] - 1.0)))

        lua = build_lua(usable, limiter, position, read_interior(car, log),
                        ambient=ambient, boost=boost, aspiration=aspiration,
                        electric=electric)
        io.open(os.path.join(car, 'extension', 'engine.lua'), 'w',
                encoding='utf-8', newline='\n').write(lua)

        log('engine.lua written (%d rpm points)' % len(usable))

        register_script(car, log)
        mirror_to_export(car, log, export_root)
        verify(car, log)

        return 'Done - %d samples, %.1f MB. Load the car in Content Manager to hear it.' \
            % (len(usable) * 2, written / 1048576.0)

    finally:
        source.close()
