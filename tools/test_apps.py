"""Check the in-game CSP apps in acApps/ without launching Assetto Corsa.

    python test_apps.py

WHY THESE LIVE HERE AT ALL. Both apps sat only in the AC install for a fortnight - unversioned,
unbacked-up, and one bad edit from gone. They are in the repo now, and this is what stops them
rotting there: a CSP app fails at the moment you open its window in game, which is a slow way to
find a typo.

WHAT IT CANNOT DO. There is no CSP here, so nothing is executed - `ac`, `ui` and `render` do not
exist outside the game. It compiles the files and checks the things that are true on disk.

ONE TRAP WORTH KNOWING: this runs whatever Lua lupa was built against, and CSP runs LuaJIT.
Lua 5.4 and newer make for-loop control variables CONST, LuaJIT does not - so `for line in ...
do line = line:gsub(...)` compiles in game and is refused here. That is a difference in the
checker, not a bug in the app, and the one place it came up was rewritten to satisfy both rather
than have this file report a fault that does not exist.
"""
import io
import os
import re

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
APPS = os.path.join(HERE, os.pardir, 'acApps')

#: A description that claims one of these while the script writes files is the bug that sat in
#: ISSUES as item 39 for a week: the flames app said "Read-only - it changes nothing" while
#: saving flames.ini on every press of its own Save button.
READ_ONLY_CLAIMS = ('read-only', 'read only', 'changes nothing', 'proof of concept')

WRITE_CALLS = ('io.save', 'io.createDir', 'os.remove')


def manifest(path):
    """AC's ini, flat enough that a real parser would be more code than it saves."""
    out, section = {}, None
    for line in io.open(path, encoding='utf-8', errors='replace'):
        line = line.split(';')[0].strip()
        if line.startswith('['):
            section = line.strip('[]').upper()
        elif '=' in line and section:
            key, value = line.split('=', 1)
            out[(section, key.strip().upper())] = value.strip()
    return out


def main():
    if not os.path.isdir(APPS):
        print('FAIL: no acApps/ folder')
        return 1

    rt = lupa.LuaRuntime()
    compiles = rt.eval('function(src, name) local f, e = load(src, name) return f ~= nil, e end')

    bad = 0
    apps = sorted(d for d in os.listdir(APPS) if os.path.isdir(os.path.join(APPS, d)))

    if not apps:
        print('FAIL: acApps/ has no apps in it')
        return 1

    for app in apps:
        folder = os.path.join(APPS, app)
        print('########## %s' % app)

        #: CSP finds the script by folder name, so <app>/<app>.lua is not a convention here,
        #: it is the loader's rule. A renamed folder silently stops loading.
        script = os.path.join(folder, app + '.lua')
        mpath = os.path.join(folder, 'manifest.ini')

        for needed in (script, mpath):
            if not os.path.isfile(needed):
                print('FAIL  missing %s' % os.path.basename(needed))
                bad += 1

        if not (os.path.isfile(script) and os.path.isfile(mpath)):
            continue

        source = io.open(script, encoding='utf-8').read()
        ok, err = compiles(source, app)

        if not ok:
            print('FAIL  does not compile: %s' % err)
            bad += 1
        else:
            print('ok    compiles')

        m = manifest(mpath)

        #: The window's entry point has to exist, or the app opens to an error in game.
        entry = m.get(('WINDOW_...', 'FUNCTION_MAIN'))

        if entry is None:
            print('FAIL  manifest names no FUNCTION_MAIN')
            bad += 1
        elif not re.search(r'function\s+script\.%s\s*\(' % re.escape(entry), source):
            print('FAIL  manifest calls %s, which the script does not define' % entry)
            bad += 1
        else:
            print('ok    %s is defined' % entry)

        #: WHAT IT SAYS IT DOES vs WHAT IT DOES. Item 39.
        description = m.get(('ABOUT', 'DESCRIPTION'), '').lower()
        writes = [c for c in WRITE_CALLS if c in source]
        claimed = [c for c in READ_ONLY_CLAIMS if c in description]

        if writes and claimed:
            print('FAIL  description claims "%s" but the script calls %s'
                  % (claimed[0], ', '.join(writes)))
            bad += 1
        elif writes:
            print('ok    described as something that writes, and it writes (%s)'
                  % ', '.join(writes))
        else:
            print('ok    writes nothing, and claims nothing')

        #: A name and a version, because both show in CSP's app list and an app with neither
        #: is indistinguishable from a broken one.
        for key in ('NAME', 'VERSION'):
            if not m.get(('ABOUT', key)):
                print('FAIL  manifest has no %s' % key)
                bad += 1

        #: Both apps edit a file in the car folder. Writing one without keeping the original
        #: is how someone loses a hand-posed driver, so the pose editor must back up. The
        #: flames editor writes a text file that can be rebuilt by re-exporting, so it is
        #: only required to say what it touched.
        if 'driver_base_pos' in source and '.bak' not in source:
            print('FAIL  rewrites the pose file without keeping a backup')
            bad += 1

        print()

    print('%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
