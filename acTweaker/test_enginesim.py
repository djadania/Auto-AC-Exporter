"""Does the car -> export -> recorder chain hold together?

    python test_enginesim.py

Everything here runs against a synthetic tree in a temp folder, so it says the same thing on
any machine and touches neither the real tools nor an installed car.

What it is actually guarding. The staging step rewrites engine-sim's `main.mr`, and that file
may import EXACTLY ONE engine - a second makes main() ambiguous, and the failure mode is not a
crash but auditioning a different car than you think you are. That is worth a test that counts
imports rather than trusting the code that writes them.
"""
import io
import os
import shutil
import sys
import tempfile

import enginesim

FAILED = []


def check(what, got, want):
    ok = got == want
    print('  %-58s %s' % (what, 'ok' if ok else 'FAILED  got %r, want %r' % (got, want)))
    if not ok:
        FAILED.append(what)


def raises(what, fn):
    try:
        fn()
    except enginesim.SimError:
        print('  %-58s ok' % what)
        return
    except Exception as e:                                        # noqa: BLE001
        print('  %-58s FAILED  wrong error: %r' % (what, e))
    else:
        print('  %-58s FAILED  no error raised' % what)
    FAILED.append(what)


def make_tree(root, car_name, engine_name='Test Engine 4.0'):
    """A car folder, its export beside it, and empty tool folders."""
    car = os.path.join(root, 'cars', car_name)
    os.makedirs(car, exist_ok=True)

    export = os.path.join(root, 'export', car_name, 'engine-sim')
    os.makedirs(export, exist_ok=True)
    io.open(os.path.join(export, 'engine.mr'), 'w', encoding='utf-8').write(
        'engine engine(\n    name: "%s",\n    starter_torque: 100 * units.lb_ft\n)\n'
        % engine_name)

    #: THE MARKER FILES MATTER. Detection identifies a tool by the executable inside it, and
    #: a folder without one is not that tool - so a tree missing these is not a lighter test
    #: fixture, it is one that exercises the "not installed" path by accident.
    rec = os.path.join(root, 'recorder')
    os.makedirs(os.path.join(rec, 'es', 'assets'), exist_ok=True)
    os.makedirs(os.path.join(rec, 'engines'), exist_ok=True)
    io.open(os.path.join(rec, enginesim.RECORDER_MARKER), 'wb').write(b'MZ')

    sim = os.path.join(root, 'sim')
    os.makedirs(os.path.join(sim, 'assets'), exist_ok=True)
    os.makedirs(os.path.join(sim, 'bin'), exist_ok=True)
    io.open(os.path.join(sim, enginesim.SIM_MARKER), 'wb').write(b'MZ')

    return car, os.path.join(root, 'export'), rec, sim


def main():
    root = tempfile.mkdtemp(prefix='enginesim-')

    try:
        print('slug is stable and filesystem-safe')
        check('spaces and punctuation collapse',
              enginesim.slug(r'C:\cars\Djadania 24HE - Da Kar (SS)'),
              'djadania_24he_da_kar_ss')
        #: A trailing separator must not change the answer - os.path.normpath in slug is what
        #: makes that true, and a picker that hands back "...\car\" is entirely normal.
        check('a trailing separator changes nothing',
              enginesim.slug(os.path.join('C:', 'cars', 'A B') + os.sep),
              enginesim.slug(os.path.join('C:', 'cars', 'A B')))

        print('\nthe bundled recorder, which now ships with the app')
        check('enginetools/ is a usable library folder',
              enginesim.is_library(enginesim.BUNDLED), True)
        check('and it is what discovery picks with nothing configured',
              enginesim.find_library(), enginesim.BUNDLED)

        #: THE FILES THE GENERATOR CAN ACTUALLY NAME. Shipping the library without one of
        #: these produces a compile error on somebody else's machine and nowhere else - the
        #: choice depends on how muffled the exported car is.
        irs = os.path.join(enginesim.BUNDLED, 'es', 'es', 'sound-library', 'new')
        for wav in ('mild_exhaust.wav', 'mild_exhaust_reverb.wav',
                    'minimal_muffling_01.wav', 'minimal_muffling_02.wav',
                    'minimal_muffling_03.wav'):
            check('  impulse response %s' % wav, os.path.isfile(os.path.join(irs, wav)),
                  True)

        #: MIT requires the notices travel with the files.
        for notice in ('LICENSE-ESRecorder.txt', 'LICENSE-engine-sim.txt'):
            check('  %s ships beside it' % notice,
                  os.path.isfile(os.path.join(enginesim.BUNDLED, notice)), True)

        check('the script library came too',
              os.path.isfile(os.path.join(enginesim.BUNDLED, 'es', 'es', 'engine_sim.mr')),
              True)

        car, exp, rec, sim = make_tree(root, 'Test Car One')

        print('\na tool folder is identified by what is inside it')
        check('a real recorder folder is recognised', enginesim.is_recorder(rec), True)
        check('a real engine-sim folder is recognised', enginesim.is_sim(sim), True)
        check('an empty folder is not the recorder', enginesim.is_recorder(root), False)

        #: THE BUG THIS GUARDS. A configured-but-wrong path used to fall through to a search
        #: of the usual places, so the app silently used a different copy of the tool - and
        #: this very suite proved it by staging a fake engine into the real ESRecorder and
        #: repointing its main.mr. A wrong answer must come back as no answer.
        check('a wrong explicit path does NOT fall back to a search',
              enginesim.find_recorder(os.path.join(root, 'cars')), None)
        check('and neither does a wrong engine-sim path',
              enginesim.find_sim(os.path.join(root, 'cars')), None)

        print('\nreading the engine out of the export')
        mr, name = enginesim.engine_script(car, export_root=exp)
        check('engine name comes from engine.mr', name, 'Test Engine 4.0')

        #: THE INSTALLED CAR IS ENOUGH ON ITS OWN. The exporter writes engine-sim/engine.mr into
        #: the car it installs as well as into the export folder, and this used to read only the
        #: export - so a user with the car installed but not its export was told to re-export it,
        #: and had to keep the whole car on disk twice. Reported 2026-09-17.
        alone = os.path.join(root, 'cars', 'Installed Only')
        os.makedirs(os.path.join(alone, 'engine-sim'))
        io.open(os.path.join(alone, 'engine-sim', 'engine.mr'), 'w', encoding='utf-8').write(
            'engine engine( name: "Lonely Six 3.0" )')

        _mr, alone_name = enginesim.engine_script(alone, export_root=exp)
        check('a car with NO export folder reads its own copy', alone_name, 'Lonely Six 3.0')

        #: and a car carrying both reads its own, which is the copy matching what is installed.
        #: Its own car, because the one above is the fixture the staging checks below depend on.
        twice, _exp2, _r2, _s2 = make_tree(root, 'Both Copies', 'Exported 9.9')
        os.makedirs(os.path.join(twice, 'engine-sim'))
        io.open(os.path.join(twice, 'engine-sim', 'engine.mr'), 'w', encoding='utf-8').write(
            'engine engine( name: "Installed 2.0" )')
        _mr, both = enginesim.engine_script(twice, export_root=exp)
        check("a car carrying both reads the car's own", both, 'Installed 2.0')

        print('\nstaging')
        quiet = lambda *a: None
        #: library=rec TOO, and this is not decoration. stage() writes to three places now,
        #: and the library one defaults to whatever discovery finds - which is the recorder
        #: bundled with the app. Leaving it out staged a fake engine into that bundle and
        #: repointed its main.mr, the SECOND time this suite has done that to a real tool.
        #: The fake folder is not a valid library, so this resolves to nothing instead.
        got = enginesim.stage(car, library=rec, recorder=rec, sim=sim, export_root=exp,
                              log=quiet)
        check('stage returns the engine name', got, 'Test Engine 4.0')

        folder = enginesim.slug(car)
        for label, base in (('recorder', os.path.join(rec, 'es', 'assets')),
                            ('engine-sim', os.path.join(sim, 'assets'))):
            copied = os.path.join(base, 'engines', folder, 'engine.mr')
            check('%s got the script' % label, os.path.isfile(copied), True)

            main_mr = io.open(os.path.join(base, 'main.mr'), encoding='utf-8').read()
            check('%s main.mr imports exactly one engine' % label,
                  main_mr.count('import "engines/'), 1)
            check('%s main.mr imports THIS engine' % label,
                  ('engines/%s/engine.mr' % folder) in main_mr, True)

        print('\nstaging a second car must REPLACE, not accumulate')
        car2, _, _, _ = make_tree(root, 'Test Car Two', 'Other Engine 2.0')
        enginesim.stage(car2, library=rec, recorder=rec, sim=sim, export_root=exp,
                        log=quiet)

        main_mr = io.open(os.path.join(rec, 'es', 'assets', 'main.mr'),
                          encoding='utf-8').read()
        check('still exactly one import after a second staging',
              main_mr.count('import "engines/'), 1)
        check('and it is the second car',
              ('engines/%s/engine.mr' % enginesim.slug(car2)) in main_mr, True)

        print('\nthe bundled recorder must be untouched by any of that')
        staged = os.path.join(enginesim.BUNDLED, 'es', 'assets', 'engines')
        strays = ([d for d in os.listdir(staged) if d.startswith('test_')]
                  if os.path.isdir(staged) else [])
        check('no test engines staged into the shipped bundle', strays, [])

        main_mr = os.path.join(enginesim.BUNDLED, 'es', 'assets', 'main.mr')
        text = io.open(main_mr, encoding='utf-8').read() if os.path.isfile(main_mr) else ''
        check('the bundle main.mr does not import a test car',
              'test_car' in text, False)

        print('\nfinding the recording')
        check('no folder yet means none', enginesim.recording_for('Test Engine 4.0', rec),
              None)

        made = os.path.join(rec, 'engines', 'Test Engine 4.0')
        os.makedirs(made)
        check('an EMPTY folder still counts as none',
              enginesim.recording_for('Test Engine 4.0', rec), None)

        io.open(os.path.join(made, 'x_1000_100.wav'), 'wb').write(b'RIFF')
        check('a folder with samples is found',
              enginesim.recording_for('Test Engine 4.0', rec), made)

        #: two cars whose engines share a name must not share a recording
        a = enginesim.recordings_dir('Qualibomb', os.path.join(root, 'cars', 'Car A'))
        b = enginesim.recordings_dir('Qualibomb', os.path.join(root, 'cars', 'Car B'))
        check('same engine name on two cars gives two recording folders', a != b, True)
        check('an engine name Windows would refuse is made safe',
              enginesim.safe_name('V8: "Twin/Turbo"?'), 'V8_ _Twin_Turbo_')

        print('\nerrors a user can act on')
        missing = os.path.join(root, 'cars', 'Never Exported')
        os.makedirs(missing)
        raises('a car with no export folder', lambda: enginesim.engine_script(missing, exp))

        stale = os.path.join(root, 'cars', 'Old Export')
        os.makedirs(stale)
        os.makedirs(os.path.join(exp, 'Old Export'))
        raises('an export with no engine.mr', lambda: enginesim.engine_script(stale, exp))

        nameless = os.path.join(root, 'cars', 'No Name')
        os.makedirs(nameless)
        os.makedirs(os.path.join(exp, 'No Name', 'engine-sim'))
        io.open(os.path.join(exp, 'No Name', 'engine-sim', 'engine.mr'), 'w').write('engine(')
        raises('an engine.mr with no name in it',
               lambda: enginesim.engine_script(nameless, exp))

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
