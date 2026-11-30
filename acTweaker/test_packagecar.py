"""Does the archive install as a car?

    python test_packagecar.py

Against a synthetic car in a temp folder, so it says the same thing anywhere and touches
nothing installed.

The check that matters most is the SHAPE. Content Manager installs a car by extracting an
archive whose top level is the car folder; an archive of loose files lands as a heap of
directories at the root of content/cars and installs nothing at all. That failure produces a
perfectly valid zip, so nothing but a test notices it.
"""
import io
import os
import shutil
import sys
import tempfile
import zipfile

import packagecar

FAILED = []


def check(what, got, want):
    ok = got == want
    print('  %-58s %s' % (what, 'ok' if ok else 'FAILED  got %r, want %r' % (got, want)))
    if not ok:
        FAILED.append(what)


def check_that(what, ok, detail=''):
    print('  %-58s %s' % (what, 'ok' if ok else 'FAILED  %s' % detail))
    if not ok:
        FAILED.append(what)


def make_car(root, name, with_bank=True, with_junk=True):
    car = os.path.join(root, name)
    os.makedirs(os.path.join(car, 'data'))
    os.makedirs(os.path.join(car, 'sfx'))
    os.makedirs(os.path.join(car, 'skins', 'Red'))

    io.open(os.path.join(car, 'data', 'engine.ini'), 'w').write('[HEADER]\nVERSION=1\n')
    io.open(os.path.join(car, 'skins', 'Red', 'skin.dds'), 'wb').write(b'DDS ' + b'\0' * 200)
    io.open(os.path.join(car, 'model.kn5'), 'wb').write(b'sc6969' + b'\0' * 500)

    if with_bank:
        io.open(os.path.join(car, 'sfx', name + '.bank'), 'wb').write(b'RIFF' + b'\0' * 100)
        io.open(os.path.join(car, 'sfx', 'GUIDs.txt'), 'w').write('{x} bank:/%s\n' % name)

    if with_junk:
        io.open(os.path.join(car, 'desktop.ini'), 'w').write('[.ShellClassInfo]')
        os.makedirs(os.path.join(car, '__pycache__'))
        io.open(os.path.join(car, '__pycache__', 'x.pyc'), 'wb').write(b'\0')

    return car


def check_default_folder():
    """No output folder given: an INSTALLED car's zip must not land among the installed cars.

    The Package tab passes nothing when its folder box is empty, which it is on first use, and
    the default used to be the car's parent - content/cars for any car picked out of AC."""
    fails = 0
    root = tempfile.mkdtemp()
    downloads = os.path.join(root, 'Downloads')
    os.makedirs(downloads)

    original = packagecar.downloads_folder
    packagecar.downloads_folder = lambda: downloads
    quiet = lambda *_: None                                     # noqa: E731

    try:
        cars = os.path.join(root, 'assettocorsa', 'content', 'cars')
        installed = make_car(cars, 'installed_car', with_bank=False)
        made = packagecar.package(installed, None, quiet)
        ok = os.path.dirname(made) == downloads and not any(
            n.endswith('.zip') for n in os.listdir(cars))
        fails += not ok
        print('  %-4s an installed car with no folder given goes to Downloads, not content/cars'
              % ('ok' if ok else 'FAIL'))

        exports = os.path.join(root, 'Assetto Corsa Export')
        exported = make_car(exports, 'exported_car', with_bank=False)
        made = packagecar.package(exported, None, quiet)
        ok = os.path.dirname(made) == exports
        fails += not ok
        print('  %-4s a car anywhere else still goes beside itself, as before'
              % ('ok' if ok else 'FAIL'))
    finally:
        packagecar.downloads_folder = original
        shutil.rmtree(root, ignore_errors=True)

    return fails


def main():
    root = tempfile.mkdtemp(prefix='package-')
    quiet = lambda *a: None

    try:
        name = 'Djadania Test Car'
        car = make_car(root, name)
        out = os.path.join(root, 'out')

        made = packagecar.package(car, out, quiet)

        print('the archive')
        check('it is named after the car', os.path.basename(made), name + '.zip')

        with zipfile.ZipFile(made) as z:
            names = z.namelist()
            tops = {n.split('/')[0] for n in names}

            #: THE ONE THAT MATTERS - see the module note.
            check('everything sits under one folder named for the car', tops, {name})
            check_that('paths use forward slashes',
                       not any(chr(92) in n for n in names),
                       [n for n in names if chr(92) in n][:2])
            check_that('the model came along', '%s/model.kn5' % name in names, names[:4])
            check_that('so did the skin',
                       '%s/skins/Red/skin.dds' % name in names, names[:6])

            print('\njunk is left behind')
            check_that('no desktop.ini', not any('desktop.ini' in n for n in names))
            check_that('no __pycache__', not any('__pycache__' in n for n in names))

            print('\nthe readme')
            readme = z.read('%s/README.txt' % name).decode('utf-8')
            check_that('it names the car', name in readme)
            check_that('it says Content Manager can install it',
                       'Content Manager' in readme)
            check_that('it says CSP is needed', 'Custom Shaders Patch' in readme)
            check_that('it warns about the bank', 'NOT FOR REDISTRIBUTION' in readme,
                       readme[-200:])

        print('\na car with no bank gets no warning it does not deserve')
        plain = make_car(root, 'No Bank Car', with_bank=False)
        made2 = packagecar.package(plain, out, quiet)

        with zipfile.ZipFile(made2) as z:
            readme = z.read('No Bank Car/README.txt').decode('utf-8')
            check_that('no redistribution warning',
                       'NOT FOR REDISTRIBUTION' not in readme)
            check_that('still explains how to install it', 'Content Manager' in readme)

        print('\nrefusals')
        try:
            packagecar.package(os.path.join(root, 'out'), out, quiet)
            print('  %-58s FAILED  no error' % 'a folder that is not a car')
            FAILED.append('not a car')
        except packagecar.PackageError:
            print('  %-58s ok' % 'a folder that is not a car')

        print()
        print('where the zip goes when no folder is given')
        if check_default_folder():
            FAILED.append('default folder')

        print()
        if FAILED:
            print('%d FAILED' % len(FAILED))
            return 1
        print('all good')
        return 0
    finally:
        shutil.rmtree(root, ignore_errors=True)


if __name__ == '__main__':
    sys.exit(main())
