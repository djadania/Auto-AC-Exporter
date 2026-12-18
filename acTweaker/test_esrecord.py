"""Checks on the headless recorder.

    python test_esrecord.py

Two halves. The first needs nothing installed and always runs - the rpm sweep is arithmetic,
and a missing library has to produce a sentence rather than a stack trace. The second actually
records, and SKIPS rather than fails when ESRecorder is not on this machine, because the
library is a separate MIT download and a developer without it should still get a green suite.

The sweep is worth testing on its own because it decides what the car ends up sounding like:
the installer crossfades between neighbouring samples by pitching one to the other's rpm, so
what matters is the RATIO between them, and a sweep that drifts toward linear is one that
sounds worst exactly where engines spend their time.
"""
import os
import shutil
import sys
import tempfile

import esrecord

FAILED = []
SKIPPED = []


def check(what, got, want):
    ok = got == want
    print('  %-58s %s' % (what, 'ok' if ok else 'FAILED  got %r, want %r' % (got, want)))
    if not ok:
        FAILED.append(what)


def check_that(what, ok, detail=''):
    print('  %-58s %s' % (what, 'ok' if ok else 'FAILED  %s' % detail))
    if not ok:
        FAILED.append(what)


def raises(what, fn):
    try:
        fn()
    except esrecord.RecordError:
        print('  %-58s ok' % what)
        return
    except Exception as e:                                        # noqa: BLE001
        print('  %-58s FAILED  wrong error: %r' % (what, e))
    else:
        print('  %-58s FAILED  no error raised' % what)
    FAILED.append(what)


def check_sweep():
    print('the rpm sweep')

    points = esrecord.sweep_points(8000)
    rpms = sorted({rpm for rpm, _ in points})

    check('twenty rpm points', len(rpms), 20)
    check('two throttles each', len(points), 2 * len(rpms))
    check('throttles are idle and full',
          sorted({t for _, t in points}), [0, 100])
    check_that('the top point is the redline', abs(rpms[-1] - 8000) <= 10, rpms[-1])
    check_that('the bottom is well under it', rpms[0] < 8000 * 0.2, rpms[0])

    #: GEOMETRIC, not linear. Every neighbouring pair should share roughly one ratio - that
    #: ratio is the worst pitch stretch the installer will have to apply anywhere.
    ratios = [rpms[i + 1] / float(rpms[i]) for i in range(len(rpms) - 1)]
    spread = max(ratios) / min(ratios)
    check_that('spacing is geometric, so the stretch is even everywhere',
               spread < 1.10, 'ratios span %.3f to %.3f' % (min(ratios), max(ratios)))
    check_that('worst stretch stays modest', max(ratios) < 1.30,
               'worst is %.2fx' % max(ratios))

    #: A low-revving engine must not collapse into duplicate points once rounded.
    low = sorted({rpm for rpm, _ in esrecord.sweep_points(4000)})
    check_that('a 4000 rpm engine still gets distinct points',
               len(low) == len(set(low)) and len(low) >= 18, len(low))

    raises('a nonsense redline is refused', lambda: esrecord.sweep_points(0))


def check_missing_library():
    print('\nwithout the library')
    empty = tempfile.mkdtemp(prefix='esrecord-')

    try:
        raises('a folder with no dll gives a sentence, not a crash',
               lambda: esrecord.Recorder(empty))
    finally:
        shutil.rmtree(empty, ignore_errors=True)


#: THE TEST BRINGS ITS OWN ENGINE. It used to compile whatever main.mr had staged last on this
#: machine - the 180STR for weeks - and failed the day main.mr went out neutral for a release.
#: test_fixtures/engine.mr is a real export's script (the Lyft, 2026-11-29); it is staged under
#: its own folder and main.mr is put back exactly as it was afterwards.
FIXTURE = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'test_fixtures', 'engine.mr')
FIXTURE_FOLDER = '_actweaker_test'


def stage_fixture(root):
    assets = os.path.join(root, 'es', 'assets')
    main_mr = os.path.join(assets, 'main.mr')
    before = open(main_mr, 'rb').read() if os.path.isfile(main_mr) else None
    dest = os.path.join(assets, 'engines', FIXTURE_FOLDER)
    os.makedirs(dest, exist_ok=True)
    shutil.copyfile(FIXTURE, os.path.join(dest, 'engine.mr'))
    with open(main_mr, 'w', encoding='utf-8', newline='') as f:
        f.write('import "engine_sim.mr"\nimport "engines/%s/engine.mr"\n\nmain()\n' % FIXTURE_FOLDER)

    def restore():
        if before is None:
            os.remove(main_mr)
        else:
            open(main_mr, 'wb').write(before)
        shutil.rmtree(dest, ignore_errors=True)

    return restore


def check_recording(root):
    print('\nrecording, against the real library')
    out = tempfile.mkdtemp(prefix='esrecord-out-')
    restore = stage_fixture(root)

    try:
        with esrecord.Recorder(root) as rec:
            check_that('the library reports a version', rec.version() > 0, rec.version())

            info = rec.load()
            check_that('an engine name came back', bool(info['name']), info)
            check_that('the redline is plausible',
                       1000 <= info['redline'] <= 20000, info['redline'])

            got = rec.record(os.path.join(out, 'one_2000_100.wav'), 2000, 100, length=1)
            check_that('a sample lands on disk', os.path.isfile(got['path']), got)
            check_that('and it made positive torque at full throttle',
                       got['torque'] > 0, got['torque'])

            #: THE PATH LIMIT IS A FIXED 256-BYTE FIELD. A path past it is recorded in a
            #: temporary folder and moved; one that cannot exist at all must be refused with
            #: our error rather than silently truncated into a file written somewhere else.
            raises('an impossible output path is refused',
                   lambda: rec.record(os.path.join(out, 'x' * 300 + '.wav'), 2000, 100))

            #: ACCENTED LETTERS (GitHub issue #1). The library reads paths in the Windows
            #: code page; sent as UTF-8, a car folder with a "ç" in it failed every sample.
            accented = os.path.join(out, 'BaguetteDePain Française', 'V6_800_0.wav')
            got = rec.record(accented, 800, 0, length=1)
            check_that('a folder with an accented letter records', os.path.isfile(accented), got)

            #: And letters no code page here holds go by way of a temporary folder.
            foreign = os.path.join(out, '日本 Ж', 'V6_800_0.wav')
            got = rec.record(foreign, 800, 0, length=1)
            check_that('a folder outside the code page records too', os.path.isfile(foreign), got)
            check('native_path keeps the code page, not UTF-8',
                  esrecord.native_path('Française'), 'Française'.encode('mbcs'))
            check('and refuses what the code page cannot say',
                  esrecord.native_path('日本'), None)

            #: THE GUARD. A generated engine can compile, load, record and install without
            #: ever having fired - it is being motored, and the noise of that is plausible
            #: enough to drive around with. Two engines have reached a car that way.
            print('\n  the running check')
            measured = rec.check_runs(info['redline'], log=lambda *a: None)
            check_that('a running engine is allowed through',
                       max(t for _, t, _ in measured) > 0,
                       measured)

            #: And the refusal, forced rather than waiting for a broken engine to turn up.
            real = rec.record

            def motoring(path, rpm, throttle, **kw):
                got = real(path, rpm, throttle, **kw)
                got['torque'] = -abs(got['torque']) - 5.0
                return got

            rec.record = motoring
            try:
                raises('an engine making no torque is refused',
                       lambda: rec.check_runs(info['redline'], log=lambda *a: None))
            finally:
                rec.record = real

            #: The set must come back complete. This is the one that would have caught a
            #: worker dying quietly and returning eleven samples out of twelve.
            points = [(1200, 0), (1200, 100), (1800, 0), (1800, 100)]
            done = rec.record_set(points, out, 'Set', workers=2, length=1,
                                  log=lambda *a: None)
            check('every requested sample came back', len(done), len(points))

            on_disk = len([f for f in os.listdir(out) if f.startswith('Set_')])
            check('and every one is on disk', on_disk, len(points))
            check_that('named the way ESRecorder names them',
                       os.path.isfile(os.path.join(out, 'Set_1800_100.wav')),
                       sorted(os.listdir(out)))
    finally:
        shutil.rmtree(out, ignore_errors=True)
        restore()


def main():
    check_sweep()
    check_missing_library()

    #: enginesim knows where the tools are; importing it here keeps this file runnable even
    #: if that module is being worked on.
    try:
        import enginesim
        #: find_LIBRARY, not find_recorder. The app records with the bundled library now, and
        #: this was still resolving to a full ESRecorder install if one happened to be on the
        #: machine - so the test loaded whatever engine that install had staged rather than
        #: the bundle's. It reported an engine making no torque and looked like a real
        #: failure of the recorder.
        root = enginesim.find_library(None)
    except Exception:                                             # noqa: BLE001
        root = None

    if root and os.path.isfile(os.path.join(root, 'es', 'esrecord-lib.dll')):
        check_recording(root)
    else:
        SKIPPED.append('recording')
        print('\nrecording, against the real library')
        print('  skipped - ESRecorder is not installed on this machine')

    print()
    if FAILED:
        print('%d FAILED' % len(FAILED))
        return 1

    print('all good%s' % (' (%d skipped)' % len(SKIPPED) if SKIPPED else ''))
    return 0


if __name__ == '__main__':
    sys.exit(main())
