"""Wiring between an exported car, engine-sim and ESRecorder.

WHAT THIS REPLACES. Getting sound onto a car meant, by hand: find the car's `engine-sim/
engine.mr`, copy it into ESRecorder's assets under some folder name, edit `main.mr` to import
that one and not the last one, launch the recorder from the right working directory, record,
then find whichever folder it wrote and point the installer at it. Six manual steps, and two
of them - importing the wrong engine, and recording against a stale copy because the recorder
compiles at launch - produced sound that was subtly wrong rather than obviously broken.

THE WHOLE CHAIN IS DERIVABLE from the car you already picked, which is why it can be two
buttons instead:

    AC car folder  ->  export folder      the two share a name
                   ->  engine-sim/engine.mr
                   ->  `name:` inside it  which is what ESRecorder names its recording

So nothing needs typing, and the recording that comes back can be matched to the car that
asked for it rather than assumed to be the newest one on disk.

ONLY ONE ENGINE MAY BE IMPORTED by main.mr - each defines its own `main` node, so a second
makes main() ambiguous. `stage` rewrites that file rather than appending to it.
"""
import io
import os
import re
import shutil
import subprocess

import paths

#: NOTHING IS HARDCODED HERE ANY MORE. These used to be one developer's folder layout -
#: `Documents/storage-folder/esrecorder-0.1.1` - which no other machine has, so the app found
#: nothing on anybody else's computer and could not say why. paths.py asks Windows and Steam
#: where things are, and searches for unzipped tools by the file that identifies them.


#: A folder is only the tool if it contains the thing that makes it that tool. Checked
#: rather than assumed, because "the folder exists" is true of any wrong folder a browse
#: dialog can land on, and the failure then arrives much later as a confusing missing file.
RECORDER_MARKER = 'ESRecorder.exe'
SIM_MARKER = os.path.join('bin', 'engine-sim-app.exe')

#: WHAT RECORDING ACTUALLY NEEDS, which is not either program. ESRecorder is a window over
#: this library, and acTweaker calls it directly - so the library is bundled in enginetools/
#: and the two programs became optional. See enginetools/README.md.
LIBRARY_MARKER = os.path.join('es', 'esrecord-lib.dll')

BUNDLED = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'enginetools')

#: Both are MIT. Shown when one is missing, so the answer is in the app rather than in
#: somebody's memory of a conversation.
RECORDER_URL = 'https://github.com/DDev247/EngineSimRecorder'
SIM_URL = 'https://github.com/ange-yaghi/engine-sim'


class SimError(Exception):
    """Something the user can act on, phrased for the status line."""


def first_existing(candidates):
    #: NOT named `paths` - that is the module imported above, and shadowing it here would
    #: make the next person to add a paths.something() call inside this function very
    #: confused for a while.
    for p in candidates:
        if p and os.path.isdir(p):
            return p
    return None


def is_recorder(path):
    return bool(path) and os.path.isfile(os.path.join(path, RECORDER_MARKER))


def is_sim(path):
    return bool(path) and os.path.isfile(os.path.join(path, SIM_MARKER))


def is_library(path):
    return bool(path) and os.path.isfile(os.path.join(path, LIBRARY_MARKER))


def find_library(explicit=None):
    """Where the recording library is: what was configured, ours, or a full install.

    OURS FIRST, deliberately. A user with ESRecorder installed has a second copy of this
    library, and it may be a different version to the script tree we ship beside it - so the
    bundled pair is preferred and their install is only a fallback for someone who deleted
    enginetools/.
    """
    if explicit:
        return explicit if is_library(explicit) else None

    if is_library(BUNDLED):
        return BUNDLED

    return find_recorder()


#: Discovery walks a few folders, so the answer is kept rather than repeated - the panel asks
#: for it every time it refreshes. Cleared by rescan() when the user has just installed
#: something and wants another look.
_found = {}


def rescan():
    """Forget where the tools were, and look again."""
    _found.clear()


def _discover(key, marker, hint):
    if key not in _found:
        _found[key] = paths.find_tool(marker, hint)

    return _found[key]


def _resolve(explicit, guesses, valid):
    """A configured path, or the usual place - but never one instead of the other.

    AN EXPLICIT PATH THAT DOES NOT VALIDATE IS AN ANSWER, not a reason to go looking. The
    first version searched on regardless, so pointing at a wrong folder quietly used a
    different copy of the tool somewhere else on the machine. It was the test suite that
    demonstrated it: its synthetic tool folders failed validation, the search then found the
    REAL ESRecorder, and a test staged a fake engine into it and repointed main.mr. A user
    who then recorded would have recorded the wrong engine with nothing looking wrong.
    """
    if explicit:
        return explicit if valid(explicit) else None

    for p in guesses:
        if valid(p):
            return p

    return None


def find_recorder(explicit=None):
    """ESRecorder's folder: what was configured, else wherever it was found."""
    if explicit:
        return explicit if is_recorder(explicit) else None

    return _discover('recorder', RECORDER_MARKER, 'esrecord')


def find_sim(explicit=None):
    """engine-sim's folder, by the same rule."""
    if explicit:
        return explicit if is_sim(explicit) else None

    return _discover('sim', SIM_MARKER, 'engine-sim')


def find_export_root(explicit=None):
    """Where Automation writes its exports - the real Documents folder, not the home one."""
    return _resolve(explicit, paths.export_roots(), os.path.isdir)


def tools_report(library=None, recorder=None, sim=None, export_root=None,
                 cars_root=None):
    """What is set up and what is not, as rows a panel can render.

    Each row is (name, path or None, what to do about it). Deliberately returns the good
    rows too: "engine-sim: found here" is worth showing, because the usual confusion is not
    that a tool is missing but that a DIFFERENT copy of it is being used than expected.
    """
    rows = []
    found = find_library(library)
    rows.append(('Engine recorder', found,
                 'The library that records an engine. Ships with acTweaker in enginetools/, '
                 'so this should never be missing - if it is, that folder has been deleted '
                 'or a full ESRecorder install can stand in for it.'))

    found = find_recorder(recorder)
    rows.append(('ESRecorder app', found,
                 'Optional. Only needed to record an unusual set of rpm points by hand. '
                 'MIT, from %s.' % RECORDER_URL))

    found = find_sim(sim)
    rows.append(('engine-sim', found,
                 'Optional. Lets you hear an engine before committing to a recording. '
                 'MIT, from %s.' % SIM_URL))

    found = find_export_root(export_root)
    rows.append(('Automation exports', found,
                 'Where the Automation exporter writes cars. Normally the "Assetto Corsa '
                 'Export" folder inside Documents. Optional: the engine is read from the '
                 'installed car itself, and this is only a fallback for cars exported before '
                 'the exporter put engine-sim beside the model.'))

    #: THE ONE MOST LIKELY TO BE WRONG on a machine that is not this one, and until now the
    #: only one with no way to fix it in the app - the car picker just said "No Assetto Corsa
    #: install found" and stopped there.
    found = find_cars_root(cars_root)
    rows.append(('Assetto Corsa cars', found,
                 'The content\\cars folder of your Assetto Corsa install. Found through '
                 'Steam automatically, including libraries on other drives; set it here if '
                 'the game was installed outside Steam.'))

    return rows


def is_cars_root(path):
    return bool(path) and os.path.isdir(path)


def find_cars_root(explicit=None):
    """The AC cars folder - whatever was configured, else whatever Steam reports."""
    if explicit:
        return explicit if is_cars_root(explicit) else None

    return first_existing(paths.assetto_roots())


#: Neither PROGRAM is needed any more - the recording library is bundled and called
#: directly, so these two are conveniences. Their absence is worth showing and not worth
#: blocking on.
OPTIONAL = ('engine-sim', 'ESRecorder app')


def missing_required(rows):
    """The rows that actually stop the job, as opposed to the optional one."""
    return [r for r in rows if r[1] is None and r[0] not in OPTIONAL]


def slug(car):
    """A folder name engine-sim will accept, derived from the car's own.

    Stable rather than unique-per-run: staging the same car twice must land on the same
    folder, or the assets directory fills with near-duplicates and it stops being obvious
    which one main.mr is importing.
    """
    name = os.path.basename(os.path.normpath(car)).lower()
    name = re.sub(r'[^a-z0-9]+', '_', name).strip('_')
    return name or 'car'


def find_export(car, export_root=None):
    """The export folder that produced this car, which shares its name."""
    root = find_export_root(export_root)

    if not root:
        raise SimError('Cannot find the Assetto Corsa Export folder. Use Locate tools to '
                       'point at it.')

    want = os.path.basename(os.path.normpath(car))
    path = os.path.join(root, want)

    if not os.path.isdir(path):
        raise SimError('No export folder called "%s" in %s. Re-export the car from '
                       'Automation.' % (want, root))

    return path


def engine_script(car, export_root=None):
    """The car's generated engine-sim script, and the engine name inside it.

    THE INSTALLED CAR IS ASKED FIRST, because it holds the same file. The exporter writes
    engine-sim/engine.mr into the car it installs as well as into the export folder, and this
    only ever read the export - so a car that had been installed and then tidied away, or one
    somebody else exported and shared, was refused with "re-export the car from Automation"
    while the script it wanted sat in the car it had been pointed at. Reported 2026-09-17:
    there is no reason to keep the whole car on the machine twice.

    The export folder remains the fallback, for a car exported before the exporter began
    putting the script beside the model.
    """
    here = os.path.join(car, 'engine-sim', 'engine.mr')
    mr = here

    if not os.path.isfile(mr):
        mr = os.path.join(find_export(car, export_root), 'engine-sim', 'engine.mr')

    if not os.path.isfile(mr):
        raise SimError('That car has no engine-sim/engine.mr, in the car or in its export '
                       'folder. It was exported before the exporter generated one - '
                       're-export it.')

    text = io.open(mr, encoding='utf-8', errors='replace').read()
    m = re.search(r'name:\s*"([^"]+)"', text)

    if not m:
        raise SimError('engine.mr has no engine name in it, so the recording it produces '
                       'could not be matched back to this car.')

    return mr, m.group(1)


def stage(car, library=None, recorder=None, sim=None, export_root=None,
          log=print):
    """Put this car's engine in front of both tools, ready to record.

    Returns the engine name, which is what ESRecorder will call the recording.
    """
    mr, name = engine_script(car, export_root)
    folder = slug(car)
    staged = 0

    #: THE BUNDLED LIBRARY FIRST, since that is what actually records. The other two are
    #: staged as well when present, so the manual route and the audition both show the same
    #: car - deduplicated by folder, because the library often IS a full ESRecorder install
    #: for anyone who deleted enginetools/.
    targets, seen = [], set()

    for root, label, assets in (
            (find_library(library), 'engine recorder', os.path.join('es', 'assets')),
            (find_recorder(recorder), 'ESRecorder', os.path.join('es', 'assets')),
            (find_sim(sim), 'engine-sim', 'assets')):
        key = os.path.normcase(os.path.abspath(root)) if root else None

        if key and key in seen:
            continue

        if key:
            seen.add(key)

        targets.append((root, label, assets))

    for root, label, assets in targets:
        if not root:
            log('%s not found, skipped' % label)
            continue

        base = os.path.join(root, assets)

        if not os.path.isdir(base):
            log('%s has no %s folder, skipped' % (label, assets))
            continue

        dest = os.path.join(base, 'engines', folder)

        if not os.path.isdir(dest):
            os.makedirs(dest)

        shutil.copyfile(mr, os.path.join(dest, 'engine.mr'))

        #: REWRITTEN, not appended to - see the module note about main() being ambiguous.
        io.open(os.path.join(base, 'main.mr'), 'w', encoding='utf-8', newline='').write(
            'import "engine_sim.mr"\n\n'
            '// Written by acTweaker for: %s\n'
            '// ONLY ONE ENGINE MAY BE IMPORTED - each defines its own main node.\n'
            'import "engines/%s/engine.mr"\n\n'
            'main()\n' % (os.path.basename(os.path.normpath(car)), folder))

        log('%s: staged as engines/%s' % (label, folder))
        staged += 1

    if not staged:
        raise SimError('Found neither ESRecorder nor engine-sim. Use Locate tools to point '
                       'at them - both are free downloads, and the panel says where from.')

    log('engine is "%s" - that is what the recording will be called' % name)
    return name


def launch_recorder(recorder=None, log=print):
    """Start ESRecorder, from its own folder so it finds its assets."""
    root = find_recorder(recorder)

    if not root:
        raise SimError('ESRecorder not found. Use Locate tools to point at the folder '
                       'holding %s - it is a free MIT download from %s'
                       % (RECORDER_MARKER, RECORDER_URL))

    exe = os.path.join(root, RECORDER_MARKER)

    #: cwd matters: the recorder resolves its assets relative to where it starts.
    subprocess.Popen([exe], cwd=root, close_fds=True)
    log('ESRecorder launched. It compiles the engine AT STARTUP, so a copy that was already '
        'open would still be running the previous one.')


#: NOT IN THE REPOSITORY. A recorded set is around 6 MB per car and is an intermediate - the
#: samples that matter end up inside the car itself. Writing them next to the bundled library
#: would put them under acTweaker/enginetools/, which is source.
WORK = os.path.join(os.environ.get('LOCALAPPDATA') or os.path.expanduser('~'),
                    'acTweaker', 'recordings')


#: Characters Windows will not have in a file or folder name. An Automation engine can be called
#: anything, and its name becomes both a folder here and the prefix of every sample.
_UNSAFE = re.compile(r'[\\/:*?"<>|]+')


def safe_name(text):
    """`text` with anything Windows refuses in a file name replaced."""
    return _UNSAFE.sub('_', text or '').strip(' .') or 'engine'


def recordings_dir(name, car=None):
    """Where a headless recording of this engine goes.

    ONE FOLDER PER CAR, not per engine name. Engine names are not unique - the staged library
    holds two "Qualibomb" and two "Twincharged" - so keying on the name alone let one car's
    recording overwrite another's, and Install could hand a car somebody else's engine. The car
    folder keeps them apart; the engine name stays in it so the folder is still recognisable.
    """
    folder = safe_name(name)

    if car:
        folder = '%s (%s)' % (safe_name(os.path.basename(os.path.normpath(car))), folder)

    return os.path.join(WORK, folder)


def _has_samples(path):
    if not path or not os.path.isdir(path):
        return False

    return any(f.lower().endswith('.wav') for f in os.listdir(path))


def recording_for(name, recorder=None, car=None):
    """Samples for this engine, from either route.

    Ours first, then a full ESRecorder install - so somebody who recorded by hand in the app
    can still press Install and have it found without typing a path. Pass the car: our own
    recordings are kept per car (see recordings_dir).
    """
    ours = recordings_dir(name, car)

    if _has_samples(ours):
        return ours

    root = find_recorder(recorder)

    if root:
        theirs = os.path.join(root, 'engines', name)

        if _has_samples(theirs):
            return theirs

    return None
