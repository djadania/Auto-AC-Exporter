"""Check that acTweaker's settings survive a settings.json it cannot read.

    python test_settings.py

WHY. load_settings turned every failure into {} - a missing file, which is a first run, and a
BROKEN one alike. So one bad character in settings.json, from a hand edit or a sync conflict,
started the app on defaults, and the first save wrote over the only copy of every configured path.

It now moves an unreadable file aside to settings.json.broken before starting from defaults. The
check that matters is the last one: after the app has saved over a broken file, the original
content must still exist SOMEWHERE on disk. Run against the code before the fix, it does not.
"""
import importlib.util
import io
import json
import os
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import actweaker                                                # noqa: E402

BROKEN = '{\n  "cars_root": "D:/SteamLibrary/steamapps/common/assettocorsa/content/cars",\n  "sort": "recent",,\n}'


def module_with_settings_at(module, path):
    module.SETTINGS = path
    return module


def run(module, label):
    fails = 0
    work = tempfile.mkdtemp()
    path = os.path.join(work, 'settings.json')
    module_with_settings_at(module, path)

    def check(ok, text):
        nonlocal fails
        fails += not ok
        print('  %-4s %s' % ('ok' if ok else 'FAIL', text))

    print(label)

    #: a first run
    check(module.load_settings() == {} and not os.path.exists(path + '.broken'),
          'no file: defaults, and nothing is created or moved')

    #: an ordinary file
    io.open(path, 'w', encoding='utf-8').write(json.dumps({'sort': 'recent', 'car': 'x'}))
    check(module.load_settings() == {'sort': 'recent', 'car': 'x'}, 'a good file reads back')

    #: THE CASE: a file with one stray comma, then the app saves as it would after any click
    io.open(path, 'w', encoding='utf-8').write(BROKEN)
    loaded = module.load_settings()
    check(loaded == {}, 'a broken file gives defaults')
    module.save_settings({'sort': 'name'})

    survivors = [p for p in (path, path + '.broken') if os.path.exists(p)
                 and 'D:/SteamLibrary' in io.open(p, encoding='utf-8').read()]
    check(bool(survivors),
          'after a save, the broken file\'s content still exists on disk%s'
          % (' (in %s)' % os.path.basename(survivors[0]) if survivors else ' - it is GONE'))
    check(os.path.exists(path) and json.load(io.open(path, encoding='utf-8')) == {'sort': 'name'},
          'and the new settings were saved normally')

    #: valid JSON that is not an object is not settings either
    io.open(path, 'w', encoding='utf-8').write('["not", "a", "dict"]')
    check(module.load_settings() == {}, 'a JSON list gives defaults rather than a crash later')

    shutil.rmtree(work, ignore_errors=True)
    return fails


def original_module():
    """actweaker.py as last committed, imported under another name so both can be compared."""
    import subprocess
    source = subprocess.check_output(['git', '-C', os.path.dirname(HERE), 'show',
                                      'HEAD:acTweaker/actweaker.py'])
    temp = tempfile.mkdtemp()
    target = os.path.join(temp, 'actweaker_original.py')
    open(target, 'wb').write(source)
    spec = importlib.util.spec_from_file_location('actweaker_original', target)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def main():
    fails = run(actweaker, 'the current code')

    #: Demonstrated, not asserted: the committed code is expected to fail the survival check,
    #: and saying so here is what shows the check can fail at all.
    if '--compare' in sys.argv:
        print()
        run(original_module(), 'the code before the fix, for comparison')

    print('\n%s' % ('all checks passed' if fails == 0 else 'FAILED %d check(s)' % fails))
    return 1 if fails else 0


if __name__ == '__main__':
    raise SystemExit(main())
