"""Check the engine sound job without launching Assetto Corsa.

Two things are tested, and both have bitten before.

INSTALLING TWICE MUST NOT DOUBLE ANYTHING. The exporter rewrites ext_config.ini on every export,
so this tool gets run again and again on the same car, and a block that appends rather than
replaces would stack up silently until CSP loaded the script four times.

THE GENERATED LUA MUST ACTUALLY RUN. It is written by string building and shipped to a game that
reports Lua errors quietly, so it is executed here under a real Lua with the CSP objects stubbed,
and swept across the rev range looking for the faults that would be AUDIBLE: a gap where nothing
plays, more than four voices at once, volumes that do not sum to one, or a pitch running away at
the top where the samples stop.

    python test_enginesound.py [folder of sample WAVs]
"""
import hashlib
import io
import os
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import enginesound                                              # noqa: E402

def make_samples(naming='EXH_%d.wav', loaded=True, points=8, rate=44100):
    """A throwaway set of engine samples, synthesised here rather than taken from anywhere.

    THE TEST USED TO POINT AT A BEAMNG EXPORT on this machine. That is the source the
    Automation developers ruled out, so depending on it in a test is both a licensing
    problem and a portability one - nobody else could run this. These are generated: a
    plain tone per rpm, which is all the reader and the blend script care about, since
    neither listens to anything.

    `naming` is a format string so the same test can prove the reader copes with the
    different ways recorders name their output.
    """
    import math
    import struct

    root = os.path.join(tempfile.gettempdir(), 'actweaker_selftest_samples')

    if os.path.isdir(root):
        shutil.rmtree(root)

    os.makedirs(root)
    rpms = [800 + i * 900 for i in range(points)]

    for rpm in rpms:
        variants = [('', 0.30)] + ([('_P', 0.55)] if loaded else [])

        for suffix, level in variants:
            name = naming % rpm

            if suffix:
                name = name.replace('.wav', suffix + '.wav')

            #: One full second, and an exact number of cycles so it would loop cleanly -
            #: the same property the real samples need.
            hz = rpm / 60.0 * 2.0
            frames = int(rate / hz) * int(hz)
            pcm = b''.join(
                struct.pack('<h', int(level * 32000 *
                                      math.sin(2 * math.pi * hz * n / rate)))
                for n in range(frames))

            with io.open(os.path.join(root, name), 'wb') as fh:
                fh.write(b'RIFF' + struct.pack('<I', 36 + len(pcm)) + b'WAVEfmt ')
                fh.write(struct.pack('<IHHIIHH', 16, 1, 1, rate, rate * 2, 2, 16))
                fh.write(b'data' + struct.pack('<I', len(pcm)) + pcm)

    return root, rpms


STUBS = r'''
files = {}
tweaked = {}
vec3 = function(x, y, z) return { x = x, y = y, z = z } end

local mt = {}
mt.__index = mt
function mt:setPosition() return self end
function mt:start() self.started = true self.starts = (self.starts or 0) + 1 return self end
function mt:stop() return self end

ac = {
  AudioEvent = { fromFile = function(p)
      files[#files + 1] = p.filename
      return setmetatable({ volume = 0, pitch = 1, filename = p.filename }, mt)
    end },
  CarAudioTweak = { setVolume = function(id, v) tweaked[id] = v end },
  --COPIED FROM CSP'S OWN DEFINITIONS, not approximated - extension/internal/lua-sdk in an
  --Assetto Corsa install. It has to be exact twice over: a wrong id mutes nothing silently,
  --and an id the script names that is MISSING here fails as a nil index, which is how the
  --per-wheel entries below came to be added. This stub had 17 entries and the real enum has
  --29; the twelve per-wheel ones were simply not known about.
  CarAudioEventID = { EngineExt = 0, EngineInt = 1, GearExt = 2, GearInt = 3,
                      Bodywork = 4, Wind = 5, Dirt = 6, Downshift = 7, Horn = 8,
                      GearGrind = 9, BackfireExt = 10, BackfireInt = 11,
                      TractionControlExt = 12, TractionControlInt = 13,
                      Transmission = 14, Limiter = 15, Turbo = 16,
                      WheelLF = 20, WheelRF = 21, WheelLR = 22, WheelRR = 23,
                      SkidIntLF = 30, SkidIntRF = 31, SkidIntLR = 32, SkidIntRR = 33,
                      SkidExtLF = 40, SkidExtRF = 41, SkidExtLR = 42, SkidExtRR = 43 },
}

--The car state the script reads. Wheels are zero-based and carry ndSlip - normalised slip,
--where about 1 is the slip at peak grip - which is what drives the tyre noise.
--turboBoost is what the charger layer reads; a car without one reports zero, which is what
--a naturally aspirated car does in game too.
car = { rpm = 1000, gas = 0.5, speedKmh = 0, turboBoost = 0,
        wheels = { [0] = { ndSlip = 0 }, [1] = { ndSlip = 0 },
                   [2] = { ndSlip = 0 }, [3] = { ndSlip = 0 } } }
script = {}
'''


def build_car(src):
    """A throwaway car carrying only what the job reads, so nothing installed is touched."""
    car = os.path.join(tempfile.gettempdir(), 'actweaker_selftest')

    if os.path.isdir(car):
        shutil.rmtree(car)

    os.makedirs(os.path.join(car, 'data'))
    os.makedirs(os.path.join(car, 'extension'))

    io.open(os.path.join(car, 'data', 'engine.ini'), 'w').write(
        '[ENGINE_DATA]\nLIMITER=7700\n')
    io.open(os.path.join(car, 'data', 'flames.ini'), 'w').write(
        '[FLAME_0]\nPOSITION=0.31,0.22,-2.03\n')
    #: A TURBO IS FITTED, so the charger layer is actually generated. Left off, the car reads
    #: as naturally aspirated, no charger events exist, and every check below quietly passes
    #: by testing nothing - which is how a whole feature stays green while being untested.
    io.open(os.path.join(car, 'extension', 'engine_sound.ini'), 'w').write(
        '[INTERIOR]\nVOLUME=0.34\n\n'
        '[ASPIRATION]\nTYPE=turbo\nPEAK_BOOST=0.800\nPEAK_BOOST_RPM=2600\n'
        #: AND IT SURGES, so the flutter event is created and fired. The flutter is
        #: built in a SEPARATE append from the valve that triggers it, and a mistake
        #: there is a nil index Lua raises at the first lift in game rather than when
        #: the script loads - which is the kind of fault this file exists to catch.
        '\nSURGE=0.0327\nBEARING=journal\nVGT=0\nCHARGER_COUNT=1\n')
    #: seeded with a block from when the tool was called acTuner, so the cleanup of
    #: the old markers is exercised rather than assumed. Without it a renamed tool
    #: leaves the stale block in place and adds a second one beside it.
    io.open(os.path.join(car, 'extension', 'ext_config.ini'), 'w').write(
        '[BASIC]\nKEEP_ME=1\n\n'
        '; >>> acTuner engine sound - regenerate rather than editing\n'
        '[SCRIPT_...]\nSCRIPT = engine.lua\n'
        '; <<< acTuner engine sound\n')

    return car


def check_reader():
    """The reader must cope with however a recorder chose to name its output."""
    fails = 0

    for label, naming, loaded in (
            ('EXH_<rpm>.wav', 'EXH_%d.wav', True),
            ('<rpm>.wav', '%d.wav', True),
            ('engine_<rpm>.wav', 'engine_%d.wav', True),
            ('one load state only', 'EXH_%d.wav', False)):
        root, rpms = make_samples(naming, loaded)
        source = enginesound.Source(root)

        try:
            _, samples = source.find_samples()
        except enginesound.SoundError as e:
            print('FAIL: %s not read - %s' % (label, e))
            fails += 1
            continue
        finally:
            source.close()

        if sorted(samples) != rpms:
            print('FAIL: %s gave rpms %s, wanted %s'
                  % (label, sorted(samples), rpms))
            fails += 1
        else:
            print('  reads %-22s %d rpm points' % (label, len(samples)))

    #: A sample rate in the filename must not be mistaken for an engine speed.
    root, _ = make_samples('EXH_%d.wav', True)
    io.open(os.path.join(root, 'notes_44100.wav'), 'wb').write(b'RIFF')
    source = enginesound.Source(root)
    _, samples = source.find_samples()
    source.close()

    if 44100 in samples:
        print('FAIL: 44100 in a filename was read as an engine speed')
        fails += 1
    else:
        print('  ignores an out-of-range number in a filename')

    #: A NUMBER IN THE ENGINE'S NAME. ESRecorder writes `<engine>_<rpm>_<throttle>.wav`, and an
    #: engine called "R271 Clone" came back as "No engine samples found": the first number, 271,
    #: was taken for the rpm and rejected as below idle, file after file. The second name has a
    #: number that IS a plausible rpm, so reading the first one would not even fail - it would
    #: silently file every sample under 5000.
    #: In a folder of its own: make_samples' folder is shared, and a later install test reads
    #: real WAVs out of it - stub files left there broke that test, not this one.
    rpms = [800 + i * 900 for i in range(8)]

    for engine in ('R271 Clone', 'Road 5000'):
        root = tempfile.mkdtemp(prefix='actweaker_names_')

        for rpm in rpms:
            for throttle in (0, 100):
                io.open(os.path.join(root, '%s_%d_%d.wav' % (engine, rpm, throttle)),
                        'wb').write(b'RIFF')

        source = enginesound.Source(root)

        try:
            _, samples = source.find_samples()
        except enginesound.SoundError as e:
            print('FAIL: %r recordings not read - %s' % (engine, str(e).splitlines()[0]))
            fails += 1
            continue
        finally:
            source.close()
            shutil.rmtree(root, ignore_errors=True)

        both = all(set(samples.get(r, {})) == {'', '_P'} for r in rpms)

        if sorted(samples) != rpms or not both:
            print('FAIL: %r gave rpms %s (both throttles on every point: %s)'
                  % (engine, sorted(samples), both))
            fails += 1
        else:
            print('  reads %-22s %d rpm points, on and off throttle'
                  % ('"%s_<rpm>_<thr>"' % engine, len(samples)))

    return fails


def check_blowers():
    """The three superchargers must actually differ, in sample and in how they come in.

    The test car is TURBOCHARGED, so nothing else here touches this. All three shared one
    sample and one curve until now, which is the state this exists to stop returning to - and
    a bug that puts them back would not fail a single other check in this file.
    """
    fails = 0
    car = os.path.join(tempfile.gettempdir(), 'actweaker_blowertest')
    seen = {}

    print('\nsuperchargers')

    for blower in sorted(enginesound.BLOWERS):
        shutil.rmtree(car, ignore_errors=True)
        os.makedirs(os.path.join(car, 'extension', 'engine'))

        found = {'kind': 'supercharger', 'peak': 0.5, 'rpm': 4000,
                 'blower': blower, 'size': 0.0}
        installed = enginesound.copy_boost(car, found, log=lambda *_: None)

        if installed != ['whine']:
            print('  FAIL: %s installed %r' % (blower, installed))
            fails += 1
            continue

        #: installed under the plain name whatever it came from, so the script has one
        #: filename to play
        with io.open(os.path.join(car, 'extension', 'engine', 'whine.wav'), 'rb') as fh:
            digest = hashlib.md5(fh.read()).hexdigest()

        lua = enginesound.build_lua([1000, 3000, 6000], 7000, (0.0, 0.3, -1.2), 0.40,
                                    boost=['whine'], aspiration=found)
        drive = [ln for ln in lua.splitlines() if 'whine.volume' in ln][-1].strip()
        seen[blower] = (digest, drive)
        print('  %-12s %s' % (blower, drive.split('=', 1)[1].strip()))

    shutil.rmtree(car, ignore_errors=True)

    samples = set(v[0] for v in seen.values())

    if len(samples) != len(seen):
        print('  FAIL: %d blowers share only %d samples between them'
              % (len(seen), len(samples)))
        fails += 1

    #: A centrifugal is an impeller - its boost goes with the square of shaft speed, so it
    #: must not build like a positive-displacement blower.
    if 'centrifugal' in seen and '^ 2.0' not in seen['centrifugal'][1]:
        print('  FAIL: the centrifugal builds like a Roots')
        fails += 1

    if 'roots' in seen and '^ 1.0' not in seen['roots'][1]:
        print('  FAIL: the Roots does not build linearly with rpm')
        fails += 1

    if not fails:
        print('  three distinct samples, and the centrifugal arrives with rpm squared')

    fails += check_muffling()
    return fails


def check_muffling():
    """Every charger event must be muffled from inside, exactly as the engine is.

    THE ENGINE IS THE REFERENCE, and it is the quiet one in a cockpit: the script drops it to
    cameraInteriorMultiplier and leaves anything that misses that line at full strength. A
    charger without it is over half the engine from the driver's seat while sounding correct
    from outside, which is not a level problem and cannot be fixed by turning it down - it
    was chased through three separate reductions before the cause was found.
    """
    import re

    fails = 0
    print('\ncabin muffling')

    cases = (('turbo', {'kind': 'turbo', 'peak': 0.8, 'rpm': 2600, 'blower': 'roots',
                        'surge': 0.0327}, ['turbo', 'blowoff', 'flutter']),
             ('supercharger', {'kind': 'supercharger', 'peak': 0.3, 'rpm': 4000,
                               'blower': 'roots', 'surge': 0.0}, ['whine']))

    for label, found, boost in cases:
        lua = enginesound.build_lua([1000, 3000, 6000], 7000, (0.0, 0.3, -1.2), 0.34,
                                    boost=boost, aspiration=found)

        code = [ln for ln in lua.splitlines() if not ln.strip().startswith('--')]
        made = set()
        for line in code:
            m = re.search(r'(\w+)\s*=\s*ac\.AudioEvent\.fromFile', line)
            if m:
                made.add(m.group(1))

        muffled = set()
        for line in code:
            m = re.search(r'(\w+)\.cameraInteriorMultiplier', line)
            if m:
                muffled.add(m.group(1))

        #: `e` is the engine, created inside a loop and muffled there.
        missing = sorted(made - muffled)
        print('  %-13s events %s' % (label, ', '.join(sorted(made))))

        if missing:
            print('  FAIL: %s at full strength in the cabin: %s'
                  % (label, ', '.join(missing)))
            fails += 1

    if not fails:
        print('  every event the charger adds is muffled like the engine')

    return fails


def check_orphan_marker():
    """An opening marker with no closing one must cost our own section and nothing else.

    It used to cost EVERYTHING after the marker: `rest.split(closer)[1] if closer in rest else ''`
    replaced the whole remainder of ext_config.ini with nothing. A hand edit that deleted the
    closing line, or a write interrupted part way, was enough to erase the exporter's lamps and
    dash display below it."""
    fails = 0
    quiet = lambda *_: None                                     # noqa: E731

    exporter_tail = ('[LIGHT_HEADLIGHT_0]\nCOLOR=255,250,240,20\n\n'
                     '; the dash, painted by the exporter\n'
                     '[SCRIPTABLE_DISPLAY_...]\nMESHES=DASH_SCREEN\n')

    cases = [
        ('orphaned opener, our section, then the exporter\'s',
         '[BASIC]\nKEEP_ME=1\n\n' + enginesound.MARK_OPEN + '\n[SCRIPT_...]\n'
         'SCRIPT = engine.lua\nSKIP_FRAMES = 0\n\n' + exporter_tail),
        ('orphaned opener straight onto the exporter\'s sections',
         '[BASIC]\nKEEP_ME=1\n\n' + enginesound.MARK_OPEN + '\n' + exporter_tail),
        ('orphaned opener from the old acTuner name',
         '[BASIC]\nKEEP_ME=1\n\n' + enginesound.LEGACY_MARKS[0][0] + '\n[SCRIPT_...]\n'
         'SCRIPT = engine.lua\n\n' + exporter_tail),
    ]

    for label, before in cases:
        car = tempfile.mkdtemp()
        os.makedirs(os.path.join(car, 'extension'))
        path = os.path.join(car, 'extension', 'ext_config.ini')
        io.open(path, 'w', encoding='utf-8', newline='\n').write(before)

        enginesound.register_script(car, quiet)
        enginesound.register_script(car, quiet)
        after = io.open(path, encoding='utf-8').read()

        problems = []
        if 'KEEP_ME=1' not in after:
            problems.append('content ABOVE the marker lost')
        if '[LIGHT_HEADLIGHT_0]' not in after or 'MESHES=DASH_SCREEN' not in after:
            problems.append('the exporter\'s sections BELOW the marker lost')
        if '; the dash, painted by the exporter' not in after:
            problems.append('a comment below the marker lost')
        if after.count('SCRIPT = engine.lua') != 1:
            problems.append('%d script blocks' % after.count('SCRIPT = engine.lua'))
        if after.count(enginesound.MARK_OPEN) != 1 or after.count(enginesound.MARK_CLOSE) != 1:
            problems.append('the block is not closed exactly once')
        if 'acTuner' in after:
            problems.append('the old marker survived')

        shutil.rmtree(car, ignore_errors=True)
        fails += bool(problems)
        print('  %-4s %s%s' % ('ok' if not problems else 'FAIL', label,
                               '' if not problems else ': ' + '; '.join(problems)))

    return fails


def main():
    if len(sys.argv) > 1:
        src = sys.argv[1]

        if not os.path.exists(src):
            print('no sample folder at %s' % src)
            return 1
    else:
        src, _ = make_samples()

    print('a block that lost its closing marker...')
    fails_reader = check_reader() + check_blowers() + check_orphan_marker()

    car = build_car(src)
    quiet = lambda *_: None                                     # noqa: E731

    #: ambient_sounds=True even though it is OFF by default. Wind and tyre noise are only
    #: wanted on a car with the silent bank, so the default is not to install them - but the
    #: code is still there and still shipped, and leaving it to the default here would have
    #: quietly stopped testing it the moment the default changed. The checks further down
    #: skip themselves when the script has no ambient events, which is exactly how a whole
    #: feature stops being covered without anything going red.
    print('installing twice, to prove it is repeatable...')
    enginesound.install(car, src, quiet, ambient_sounds=True)
    enginesound.install(car, src, quiet, ambient_sounds=True)

    ini = io.open(os.path.join(car, 'extension', 'ext_config.ini'),
                  encoding='utf-8').read()

    fails = fails_reader

    if ini.count('SCRIPT = engine.lua') != 1:
        print('FAIL: %d script blocks after two runs' % ini.count('SCRIPT = engine.lua'))
        fails += 1
    if 'KEEP_ME=1' not in ini:
        print("FAIL: the exporter's own ext_config content was destroyed")
        fails += 1
    if 'acTuner' in ini:
        print('FAIL: a block from the old acTuner name survived the install')
        fails += 1

    print('  ext_config.ini: one block, existing content intact')

    try:
        import lupa
    except ImportError:
        print('\nlupa not installed - skipping the Lua run (pip install lupa)')
        return 1 if fails else 0

    lua_src = io.open(os.path.join(car, 'extension', 'engine.lua'),
                      encoding='utf-8').read()

    L = lupa.LuaRuntime()
    L.execute(STUBS)

    #: The shipped file keeps these local, which is right; the test needs to see them, so
    #: they are promoted HERE ONLY and the installed file stays as it is
    #: The script keeps its state in locals, which is right for the car and useless for a
    #: test - so the few the checks need are promoted to globals on the way in. Nothing else
    #: about the script is altered.
    L.execute(lua_src
              .replace('local RPMS = {', 'RPMS = {')
              .replace('local coast, power = {}, {}', 'coast, power = {}, {}')
              .replace('local wind = ac.AudioEvent', 'wind = ac.AudioEvent')
              .replace('local skid = {}', 'skid = {}')
              .replace('local turbo = ac.AudioEvent', 'turbo = ac.AudioEvent')
              .replace('local bov = ac.AudioEvent', 'bov = ac.AudioEvent')
              .replace('local whine = ac.AudioEvent', 'whine = ac.AudioEvent')
              .replace('local flutter = ac.AudioEvent', 'flutter = ac.AudioEvent'))

    g = L.globals()
    n = len(g.RPMS)
    rpms = [g.RPMS[i] for i in range(1, n + 1)]

    #: TWO PER RPM POINT for the engine, plus the ambient ones - wind, and a skid per wheel.
    #: Counted from what the script actually loaded rather than assumed, so a car built
    #: without the ambient files still passes.
    ambient = len([f for f in g.files.values()
                   if 'wind' in str(f) or 'skid' in str(f)])
    #: The charger's events are neither engine nor ambient, and counting them as engine is
    #: what would break the arithmetic below.
    boost = len([f for f in g.files.values()
                 if any(k in str(f)
                        for k in ('turbo', 'blowoff', 'whine', 'flutter'))])
    print('\n%d rpm points, %d..%d, %d events created (%d ambient, %d charger)'
          % (n, rpms[0], rpms[-1], len(g.files), ambient, boost))

    if len(g.files) - ambient - boost != n * 2:
        print('FAIL: expected %d engine events, got %d'
              % (n * 2, len(g.files) - ambient - boost))
        fails += 1

    #: The test car is turbocharged, so its whistle and its valve must both be there. Zero
    #: here is the failure the whole layer was written to prevent: a muted bank turbo and
    #: nothing put back.
    #: the whistle, the valve, and the stutter that rides the same lift
    if boost != 3:
        print('FAIL: expected the turbo, its blow-off and its flutter, got %d' % boost)
        fails += 1

    #: Wind and four skids, or none at all - five is the only other right answer.
    if ambient not in (0, 5):
        print('FAIL: expected 0 or 5 ambient events, got %d' % ambient)
        fails += 1

    def live_at(rpm, gas, settle=12):
        #: SETTLED, NOT INSTANT. Volumes travel to their target at a limited rate now, so a
        #: single frame after a jump is mid-fade by design - the old test read that as a
        #: failure. What must still hold is that it ARRIVES, so the fade is given long
        #: enough (12 frames at 16 ms against a 60 ms fade) and then checked.
        L.execute('car.rpm = %f; car.gas = %f' % (rpm, gas))
        for _ in range(settle):
            g.script.update(0.016)
        out = []
        for i in range(1, n + 1):
            for arr in (g.coast, g.power):
                if arr[i].volume > 1e-6:
                    out.append((arr[i].volume, arr[i].pitch))
        return out

    print('\n%-7s %-7s %-6s %s' % ('rpm', 'voices', 'sum', 'pitch'))

    for rpm in (0, 250, 500, rpms[0], 1500, 3000, 4500, rpms[-1], 6800, 7700):
        for gas in (0.0, 0.5, 1.0):
            live = live_at(rpm, gas)
            total = sum(v for v, _ in live)
            pitches = [p for _, p in live]
            note = ''

            #: Four is still the settled ceiling - two rpm neighbours by two load states.
            #: Mid-fade there are briefly more, which is what a crossfade IS, but the sweep
            #: below is where that is checked rather than here.
            if len(live) > 4:
                note += '  >4 VOICES'
                fails += 1

            if rpm >= rpms[0]:
                if not live:
                    note += '  SILENT'
                    fails += 1
                elif abs(total - 1.0) > 0.01:
                    note += '  SUM %.3f' % total
                    fails += 1

            if pitches and (min(pitches) < 0.5 or max(pitches) > 2.0):
                note += '  PITCH %.2f' % max(pitches)
                fails += 1

            if gas == 0.5 or note:
                print('%-7d %-7d %-6.3f %s%s'
                      % (rpm, len(live), total,
                         ('%.2f..%.2f' % (min(pitches), max(pitches))) if pitches else '-',
                         note))

    #: THE CHARGER, driven the way boost actually moves.
    #:
    #: Two things have to hold and neither is obvious from reading the script. Off boost it
    #: must be SILENT - a turbo audible at a steady cruise is worse than no turbo at all -
    #: and the valve must fire on a lift WITHOUT firing on anything else. The valve is the
    #: fragile one: it compares the throttle against a follower, and the first version used a
    #: per-frame difference that a real lift never crosses, so it never fired once.
    if boost:
        print('')
        L.execute('car.rpm = 5000; car.gas = 1.0; car.turboBoost = 0')

        for _ in range(40):
            g.script.update(0.016)

        quiet = g.turbo.volume

        #: spool up and hold, which is where it should be loudest
        for step in range(60):
            L.execute('car.turboBoost = %f' % (0.80 * min(1.0, step / 30.0)))
            g.script.update(0.016)

        loud = g.turbo.volume
        opened = g.bov.starts or 0
        print('turbo  off boost %.3f  on boost %.3f' % (quiet, loud))

        if quiet > 0.02:
            print('FAIL: the turbo is audible with no boost (%.3f)' % quiet)
            fails += 1

        #: AUDIBLE, not a particular loudness. This was `< 0.30`, written when the ceiling
        #: happened to be 0.55 - so retuning the layer down to where it belonged failed the
        #: test for being correct. A threshold that pins the current tuning tests nothing
        #: except that nobody has changed it.
        if loud < 0.05 or loud < quiet * 10 + 0.02:
            print('FAIL: the turbo is not audible at full boost (%.3f against %.3f off it)'
                  % (loud, quiet))
            fails += 1

        if opened:
            print('FAIL: the blow-off fired %d times while building boost' % opened)
            fails += 1

        #: now shut the throttle over a third of a second, as a foot does
        for step in range(20):
            L.execute('car.gas = %f' % max(0.0, 1.0 - step / 12.0))
            g.script.update(0.016)

        print('blow-off fired %d time(s) on the lift' % ((g.bov.starts or 0) - opened))

        #: The stutter rides the same lift, so it must go off exactly with it.
        if g.flutter is not None:
            fired = g.flutter.starts or 0
            print('flutter fired %d time(s), at %.3f' % (fired, g.flutter.volume))

            if fired != 1:
                print('FAIL: expected one flutter on the lift, got %d' % fired)
                fails += 1

            if g.flutter.volume <= 0:
                print('FAIL: the flutter fired silently')
                fails += 1
        else:
            print('FAIL: the car surges but no flutter event was created')
            fails += 1

        if (g.bov.starts or 0) - opened != 1:
            print('FAIL: expected exactly one blow-off on a lift, got %d'
                  % ((g.bov.starts or 0) - opened))
            fails += 1

        L.execute('car.gas = 1.0; car.turboBoost = 0')

    #: THE FAST SWEEP, WHICH IS WHERE THE REAL FAULT WAS.
    #:
    #: Revving in neutral moves the rpm further between frames than the samples are spaced,
    #: so the crossfade that looks perfect when stepped slowly can complete inside one frame
    #: and become a hard switch. The old test only ever swept slowly and passed throughout
    #: while the car chopped audibly. This drives it at rates a real engine reaches.
    #: NOTHING UNSUBSTITUTED MAY REACH THE SCRIPT. A leftover __PLACEHOLDER__ is a perfectly
    #: legal Lua global that evaluates to nil, so assigning it succeeds silently and every
    #: other check here still passes - which is exactly what happened with the interior
    #: volume. The generated file shipped with the placeholder intact and nothing complained.
    lua_src = io.open(os.path.join(car, 'extension', 'engine.lua'), encoding='utf-8').read()
    leftovers = [w for w in lua_src.split() if w.startswith('__') and w.endswith('__')]

    if leftovers:
        print('FAIL: unsubstituted placeholders in the script: %s' % ', '.join(sorted(set(leftovers))))
        fails += 1
    else:
        print('  no unsubstituted placeholders in the generated script')

    print('')
    print('%-16s %10s %10s %8s' % ('sweep', 'min sum', 'mean sum', 'max voices'))

    for label, per_frame, gas, start in (('slow rev', 40, 1.0, rpms[0]),
                                         ('hard rev', 300, 1.0, rpms[0]),
                                         ('neutral snap', 700, 1.0, rpms[0]),
                                         ('overrun drop', -500, 0.0, rpms[-1])):
        L.execute('car.rpm = %f; car.gas = %f' % (start, gas))
        for _ in range(12):
            g.script.update(0.016)

        rpm = start
        sums, voices = [], 0

        for _ in range(80):
            rpm += per_frame
            if rpm < rpms[0] or rpm > rpms[-1]:
                break
            L.execute('car.rpm = %f; car.gas = %f' % (rpm, gas))
            g.script.update(0.016)
            live = [arr[i].volume for i in range(1, n + 1)
                    for arr in (g.coast, g.power) if arr[i].volume > 1e-6]
            sums.append(sum(live))
            voices = max(voices, len(live))

        low = min(sums) if sums else 0.0
        mean = (sum(sums) / len(sums)) if sums else 0.0
        bad = ''

        #: A dip is expected while fading; a COLLAPSE is the fault. Half scale is the line -
        #: below that it is audible as a hole rather than as a crossfade.
        if low < 0.5:
            bad = '  DROPOUT'
            fails += 1

        print('%-16s %10.3f %10.3f %8d%s' % (label, low, mean, voices, bad))


    #: A fine sweep, because a gap between two rpm points would be a hole in the sound that
    #: spot checks step straight over
    gaps = []
    rpm = rpms[0]
    while rpm <= 7700:
        if not live_at(rpm, 1.0):
            gaps.append(rpm)
        rpm += 17

    if gaps:
        print('\nFAIL: silent at %d rpm values, first %d' % (len(gaps), gaps[0]))
        fails += 1
    else:
        print('\nswept %d..7700 rpm in 17 rpm steps: never silent' % rpms[0])

    #: BY NAME, NOT BY LITERAL ID. These used to be written as tweaked[0], [1], [2], [3], [4]
    #: against a stub whose ids were invented - and the stub had Transmission at 2, which in
    #: CSP's real enum is GearExt. So the transmission assertion was checking an event the
    #: script never touches and passed no matter what. The stub now carries the real ids and
    #: every check below reads them from it.
    E = g.ac.CarAudioEventID

    if g.tweaked[E['EngineExt']] != 0 or g.tweaked[E['EngineInt']] != 0:
        print('FAIL: the donor bank engine was not muted')
        fails += 1
    else:
        print('donor bank engine muted, inside and out')

    #: THE DONOR'S OTHER TONAL EVENTS. A bank carries a turbo and a limiter as separate
    #: events, and AC drives both from this car's boost and rev limit - so they follow the
    #: throttle convincingly and get mistaken for the engine. Muting the three obvious ones
    #: left them playing, which is why a car sounded worse on track (near the limiter, under
    #: boost) than in a showroom.
    for name in ('Turbo', 'Limiter'):
        if g.tweaked[E[name]] != 0:
            print("FAIL: the donor bank's %s is not muted" % name)
            fails += 1
        else:
            print("donor bank %s muted" % name.lower())

    #: the donor is picked for its rev range, so its gearbox belongs to another car
    if g.tweaked[E['Transmission']] != 0:
        print("FAIL: the donor bank's transmission whine was not muted")
        fails += 1
    else:
        print('donor bank transmission muted')

    #: and the shift sounds are deliberately NOT muted - a clunk from the wrong car beats
    #: silence, so this catches a future change that mutes everything indiscriminately
    if g.tweaked[E['GearExt']] is not None or g.tweaked[E['GearInt']] is not None:
        print('FAIL: shift sounds were muted; only the continuous ones should be')
        fails += 1
    else:
        print('shift sounds left audible')

    # ------------------------------------------------------------ wind and tyre noise
    if g.wind is not None:
        print('\nwind, from speed')

        def wind_at(kmh):
            L.execute('car.speedKmh = %f' % kmh)
            g.script.update(0.016)
            return g.wind.volume

        still, fast = wind_at(0), wind_at(250)
        print('   standing still %.3f, at 250 km/h %.3f' % (still, fast))

        if still > 0.001:
            print('FAIL: wind is audible with the car stopped')
            fails += 1

        if fast < still * 4 or fast < 0.2:
            print('FAIL: wind does not rise with speed')
            fails += 1

    if g.skid is not None:
        print('\ntyre noise, per wheel, from slip')

        def skid_at(nd, wheel=0):
            for i in range(4):
                L.execute('car.wheels[%d].ndSlip = %f' % (i, nd if i == wheel else 0.0))
            g.script.update(0.016)
            return [g.skid[i].volume for i in range(4)]

        gripping = skid_at(0.0)
        edge = skid_at(0.95)
        sliding = skid_at(1.6)

        print('   gripping %.3f   at the limit %.3f   sliding %.3f'
              % (gripping[0], edge[0], sliding[0]))

        if max(gripping) > 0.001:
            print('FAIL: tyres squeal while gripping')
            fails += 1

        #: THE THRESHOLD IS THE POINT. Without it the noise flickers on during every small
        #: correction, which is what made an early demo sound like it was switching on and
        #: off rather than swelling.
        if edge[0] > 0.02:
            print('FAIL: tyres squeal at the edge of grip, before they are sliding')
            fails += 1

        if sliding[0] < 0.2:
            print('FAIL: a sliding tyre is not audible')
            fails += 1

        #: One wheel sliding must not squeal the other three - the whole reason there are
        #: four events rather than one.
        if max(sliding[1:]) > 0.001:
            print('FAIL: one sliding wheel made all four squeal')
            fails += 1
        else:
            print('   one sliding wheel sounds alone')

    print('\n%s' % ('ALL CHECKS PASSED' if not fails else '%d CHECKS FAILED' % fails))
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
