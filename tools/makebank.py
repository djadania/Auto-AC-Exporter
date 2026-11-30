"""Build a silent Assetto Corsa sound bank that owes nothing to anybody.

    python makebank.py <output dir>

WHY A SILENT BANK. AC will not run a car without a sound bank - a car with none crashes it -
so the exporter has been copying one out of the user's own Assetto Corsa and renaming it. That
works and is not redistributable: on the Da Kar the donated bank is the Lamborghini Countach's,
37 MB of Kunos audio in every exported car.

Nothing in it is needed. CSP can play loose files for 15 of the 16 events a car uses, which is
already how the engine works, so the bank only has to EXIST and satisfy the loader. This builds
one that does exactly that and no more.

HOW. Kunos ship the FMOD project their own cars are built from, in <AC>/sdk/audio/, with every
event wired to the right parameters and buses. Three things are done to a copy of it:

  1. Every audio asset is replaced with silence of the same format, so the events survive and
     the recordings do not. See silentassets.py.
  2. The assets are TRUNCATED, because an AC bank is fixed-bitrate - its size follows total
     audio duration, not content, so ten minutes of silence costs the same 33 MB that ten
     minutes of engine does. At 0.2 seconds each the bank is 1.4 MB.
  3. The car bank and its events are given FRESH GUIDS. Built as-is, the bank declares the
     same GUIDs as the stock tatuusfa1, and two banks claiming one GUID in a session is a
     collision waiting for the race where somebody brings the Tatuus. The donor approach has
     this bug today with the Countach; there is no reason to inherit it.

The project itself is never modified - everything happens in a copy.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import uuid

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import silentassets                                               # noqa: E402

#: Where FMOD Studio 1.08 usually lands. AC's runtime is 1.08.12 and FMOD is backwards
#: compatible only, so a newer Studio builds banks the game cannot load.
STUDIO_GUESSES = [
    r'C:\Program Files\FMOD SoundSystem\FMOD Studio 1.08.18\fmodstudio.exe',
    r'C:\Program Files\FMOD SoundSystem\FMOD Studio 1.08.12\fmodstudio.exe',
    r'C:\Program Files (x86)\FMOD SoundSystem\FMOD Studio 1.08.18\fmodstudio.exe',
]

#: The bank we build, and the events that belong to a car. Everything else in the project -
#: buses, VCAs, the common bank - keeps the game's GUIDs, because our bank refers to them.
BANK = 'tatuusfa1'

SILENCE_SECONDS = 0.2

GUID = re.compile(r'\{[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-'
                  r'[0-9a-fA-F]{4}-[0-9a-fA-F]{12}\}')


def find_studio(explicit=None):
    if explicit and os.path.isfile(explicit):
        return explicit

    for p in STUDIO_GUESSES:
        if os.path.isfile(p):
            return p

    return None


def find_sdk(explicit=None):
    if explicit and os.path.isdir(explicit):
        return explicit

    #: Wherever Assetto Corsa is - the SDK ships inside the game.
    sys.path.insert(0, os.path.join(HERE, '..', 'acTweaker'))
    import paths

    for cars in paths.assetto_roots():
        sdk = os.path.join(os.path.dirname(os.path.dirname(cars)), 'sdk', 'audio',
                           'ac_fmod_sdk_1_9')

        if os.path.isdir(sdk):
            return sdk

    return None


def build_once(studio, project, log):
    """Run FMOD Studio headless. Returns the Build folder."""
    work = os.path.dirname(project)

    for junk in ('.cache', 'Build'):
        shutil.rmtree(os.path.join(work, junk), ignore_errors=True)

    done = subprocess.run([studio, '-build', '-banks', BANK, '-export-guids',
                           '-ignore-warnings', project],
                          capture_output=True, text=True)

    if done.returncode != 0 or 'Build completed successfully' not in (done.stdout or ''):
        log((done.stdout or '')[-600:])
        raise SystemExit('FMOD Studio could not build the project (exit %d)'
                         % done.returncode)

    return os.path.join(work, 'Build')


def guids_of(build, prefix):
    """The exported name -> GUID map, for paths starting with `prefix`."""
    out = {}
    path = os.path.join(build, 'GUIDs.txt')

    for line in open(path, encoding='utf-8', errors='replace'):
        line = line.strip()

        if ' ' not in line:
            continue

        guid, name = line.split(' ', 1)

        if name.startswith(prefix):
            out[name] = guid

    return out


def rewrite_guids(work, wanted, log):
    """Give `wanted` GUIDs fresh values, consistently, across the whole project.

    A GUID is a unique token, so replacing it everywhere it appears as text is exactly right
    - references, file names and all. Doing it by hand in Studio would mean recreating every
    event.
    """
    swap = dict((old, '{%s}' % uuid.uuid4()) for old in wanted)
    touched = 0

    for base, dirs, files in os.walk(os.path.join(work, 'Metadata')):
        for name in files:
            full = os.path.join(base, name)

            try:
                text = open(full, encoding='utf-8').read()
            except (UnicodeDecodeError, OSError):
                continue

            new = GUID.sub(lambda m: swap.get(m.group(0), m.group(0)), text)

            if new != text:
                open(full, 'w', encoding='utf-8', newline='').write(new)
                touched += 1

            #: The file is named after the object it defines.
            stem, ext = os.path.splitext(name)

            if stem in swap:
                os.rename(full, os.path.join(base, swap[stem] + ext))

    log('  %d new GUIDs, %d project files rewritten' % (len(swap), touched))
    return swap


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out', help='where to put the built bank and its GUID list')
    ap.add_argument('--studio', default=None)
    ap.add_argument('--sdk', default=None)
    ap.add_argument('--seconds', type=float, default=SILENCE_SECONDS)
    ap.add_argument('--keep-guids', action='store_true',
                    help='do not regenerate GUIDs (collides with the stock tatuusfa1)')
    args = ap.parse_args()

    studio = find_studio(args.studio)

    if not studio:
        raise SystemExit('FMOD Studio 1.08 not found. AC runs FMOD 1.08.12 and a newer '
                         'Studio builds banks it cannot load.')

    sdk = find_sdk(args.sdk)

    if not sdk:
        raise SystemExit('Cannot find <AC>/sdk/audio/ac_fmod_sdk_1_9 - it ships with the '
                         'game.')

    print('FMOD Studio: %s' % studio)
    print('Kunos project: %s' % sdk)

    work = os.path.join(os.path.abspath(args.out), '_project')
    shutil.rmtree(work, ignore_errors=True)
    shutil.copytree(sdk, work)
    project = os.path.join(work, 'ac_fmod_sdk_1_9.fspro')

    print('\nsilencing assets')
    assets = os.path.join(work, 'Assets')
    quiet = os.path.join(os.path.abspath(args.out), '_silent')
    shutil.rmtree(quiet, ignore_errors=True)
    made = 0
    seconds = 0.0

    for base, dirs, files in os.walk(assets):
        for name in files:
            full = os.path.join(base, name)
            target = os.path.join(quiet, os.path.relpath(full, assets))

            if name.lower().endswith('.wav'):
                seconds += silentassets.silent_like(full, target, args.seconds)
                made += 1
            else:
                folder = os.path.dirname(target)
                if folder and not os.path.isdir(folder):
                    os.makedirs(folder, exist_ok=True)
                shutil.copyfile(full, target)

    shutil.rmtree(assets)
    shutil.move(quiet, assets)
    print('  %d files silenced, %.1f seconds of audio total' % (made, seconds))

    if not args.keep_guids:
        print('\nmaking the bank unique')
        first = build_once(studio, project, print)
        wanted = set(guids_of(first, 'event:/cars/%s/' % BANK).values())
        wanted.add(guids_of(first, 'bank:/%s' % BANK)['bank:/%s' % BANK])
        rewrite_guids(work, wanted, print)

    print('\nbuilding')
    build = build_once(studio, project, print)

    out = os.path.abspath(args.out)
    bank = os.path.join(build, 'Desktop', BANK + '.bank')
    shutil.copyfile(bank, os.path.join(out, 'silent.bank'))
    shutil.copyfile(os.path.join(build, 'GUIDs.txt'), os.path.join(out, 'GUIDs.txt'))

    size = os.path.getsize(bank)
    print('  silent.bank  %.2f MB' % (size / 1048576.0))
    print('  GUIDs.txt    %d entries'
          % sum(1 for _ in open(os.path.join(out, 'GUIDs.txt'), encoding='utf-8',
                                errors='replace')))
    print('\n-> %s' % out)
    return 0


if __name__ == '__main__':
    sys.exit(main())
