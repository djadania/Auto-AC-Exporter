"""Wrap a finished car into an archive Content Manager can install.

WHY THIS AND NOT A DIRECT INSTALL. The car in content/cars is the working copy - exported,
then had its sound built, then driven and adjusted. What somebody else needs is that same
folder as one file they can drop on Content Manager, which installs a car by extracting an
archive whose top level is the car folder. So this is a copy step, not a build step, and the
only real work is deciding what does not belong.

IT CHECKS BEFORE IT WRAPS. A car missing its script block is silent and looks fine on disk,
which is exactly the state one was found in earlier - 40 samples, a script, and nothing in
ext_config.ini to run it. Packaging that produces an archive that is wrong for everybody who
installs it, so the same verification the sound job runs at the end runs here too, as a
warning rather than a refusal: a car with no generated sound at all is a perfectly reasonable
thing to package.

WHAT IT WILL TELL YOU ABOUT. The sound bank in sfx/ is copied from the machine's own Assetto
Corsa install at export time - on the Da Kar it is the Countach's. That is fine locally and
is NOT yours to redistribute, so the archive gets a plain warning rather than a quiet pass.
Until the exporter stops shipping one, an archive of a car is for personal use.
"""
import io
import os
import zipfile

#: Windows and editors leave these lying around; none of them belong in a car.
JUNK_NAMES = {'desktop.ini', 'thumbs.db', '.ds_store'}
JUNK_DIRS = {'__pycache__', '.git', '.vs'}

#: Written into the archive so whoever opens it knows what they have.
README = """%(car)s
%(rule)s

An Assetto Corsa car exported from Automation.

TO INSTALL: drop this zip on Content Manager, or extract the folder inside it into
    <Assetto Corsa>/content/cars/

REQUIRES Custom Shaders Patch. The engine sound is played by a CSP script from loose files in
extension/engine/ rather than from an FMOD bank, so without CSP the car will run but the
engine will be silent.
%(bank)s"""

BANK_WARNING = """
NOT FOR REDISTRIBUTION
----------------------
sfx/%(bank)s was copied from the Assetto Corsa installation that exported this car, and is
Kunos content. It is what provides tyres, wind, gear shifts and the rest, so the car needs it
to sound right - but it is not the exporter's to give away. Keep this archive to yourself
until the exporter ships a sound bank of its own.
"""


class PackageError(Exception):
    """Something the user can act on, phrased for the status line."""


def _wanted(root, names):
    for name in names:
        if name.lower() in JUNK_NAMES:
            continue

        yield name


def contents(car):
    """Every file that belongs in the archive, relative to the car folder."""
    found = []

    for base, dirs, files in os.walk(car):
        dirs[:] = [d for d in dirs if d.lower() not in JUNK_DIRS]

        for name in _wanted(base, files):
            full = os.path.join(base, name)
            found.append((full, os.path.relpath(full, car)))

    return sorted(found, key=lambda pair: pair[1].lower())


def find_bank(car):
    sfx = os.path.join(car, 'sfx')

    if not os.path.isdir(sfx):
        return None

    for name in os.listdir(sfx):
        if name.lower().endswith('.bank'):
            return name

    return None


def downloads_folder():
    """The user's Downloads, or their home folder on a machine without one. A function so the
    tests can point it somewhere harmless."""
    downloads = os.path.join(os.path.expanduser('~'), 'Downloads')
    return downloads if os.path.isdir(downloads) else os.path.expanduser('~')


def default_out_dir(car):
    """Where the zip goes when nobody said.

    NOT BESIDE AN INSTALLED CAR. The obvious default, the car's own parent folder, is
    content/cars for every car picked out of Assetto Corsa - which is where the app's car picker
    looks first - so the first package of a car dropped its zip in among every installed car.
    The Package tab passes nothing when its folder box is empty, which it is on first use.

    A car directly inside content/cars goes to Downloads instead. Anywhere else - the exporter's
    own output folder, say - the parent is still the natural place and nothing changes.
    """
    parent = os.path.dirname(os.path.abspath(car))

    if (os.path.basename(parent).lower() == 'cars'
            and os.path.basename(os.path.dirname(parent)).lower() == 'content'):
        return downloads_folder()

    return parent


def package(car, out_dir=None, log=print):
    """Write <car>.zip, and say what went into it."""
    car = os.path.abspath(car)

    if not os.path.isdir(os.path.join(car, 'data')):
        raise PackageError('%s does not look like an AC car folder - it has no data folder.'
                           % car)

    name = os.path.basename(car)
    out_dir = os.path.abspath(out_dir or default_out_dir(car))

    if not os.path.isdir(out_dir):
        os.makedirs(out_dir)

    target = os.path.join(out_dir, name + '.zip')
    files = contents(car)

    if not files:
        raise PackageError('There is nothing in %s to package.' % car)

    raw = sum(os.path.getsize(f) for f, _ in files)
    bank = find_bank(car)

    #: A WARNING, NOT A REFUSAL. A car with no generated sound is a fine thing to package;
    #: a car with samples and a script but no block in ext_config.ini is silent for everyone
    #: who installs it, and that state has happened here before and looked fine on disk.
    if os.path.isfile(os.path.join(car, 'extension', 'engine.lua')):
        try:
            import enginesound
            enginesound.verify(car, log)
        except Exception as problem:                              # noqa: BLE001
            log('WARNING: %s' % problem)

    note = README % {
        'car': name,
        'rule': '=' * len(name),
        'bank': (BANK_WARNING % {'bank': bank}) if bank else '',
    }

    #: THE FOLDER GOES IN THE ARCHIVE, not its contents. Content Manager installs a car by
    #: extracting the top-level folder into content/cars, so an archive of loose files lands
    #: as a heap of directories at the root and installs nothing.
    with zipfile.ZipFile(target, 'w', zipfile.ZIP_DEFLATED, allowZip64=True) as z:
        for full, rel in files:
            z.write(full, os.path.join(name, rel))

        z.writestr(os.path.join(name, 'README.txt'), note.replace('\n', '\r\n'))

    size = os.path.getsize(target)
    log('%d files, %.1f MB -> %.1f MB (%.0f%%)'
        % (len(files), raw / 1048576.0, size / 1048576.0, 100.0 * size / max(raw, 1)))
    log('written to %s' % target)

    if bank:
        log('')
        log('CONTAINS %s, which came from this machine\'s Assetto Corsa and is Kunos '
            'content. Fine to keep, not to hand out - the archive says so too.' % bank)

    return target
