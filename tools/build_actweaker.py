"""Package acTweaker as acTweaker.exe, so players do not need Python.

    python tools/build_actweaker.py

Writes build/acTweaker/ - acTweaker.exe and everything it needs, beside it in ONE folder
(PyInstaller one-folder mode, contents directory "."). make_release.py ships that folder as
the zip's acTweaker/ and runs this itself unless told --no-build.

Needs PyInstaller, kept out of the system Python in a build-only environment:

    python -m venv .build-venv
    .build-venv\\Scripts\\python -m pip install pyinstaller

WHY ONE FOLDER WITH EVERYTHING BESIDE THE EXE. acTweaker finds its own files next to its code -
settings.json, the bundled engine recorder (enginetools/), the sound loops (sounds/) - and the
recorder stages engines into enginetools/es/assets/ at run time. With the contents directory
set to ".", the code's own folder IS the exe's folder, so every one of those paths is what it
was when run from source, and the folder stays writable where the installer puts it
(%LOCALAPPDATA%\\acExporter\\acTweaker). A one-FILE exe unpacks to a fresh temp folder each run,
which would lose settings and staged engines every time.

BUILT FROM A CLEAN COPY of acTweaker's git-tracked files, tests left out and main.mr neutral, so
nothing local - settings.json, staged engines, logs, __pycache__ - can end up inside it.

--windowed: no console window. An error at startup still shows, in PyInstaller's own dialog.
"""
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VENV_PY = os.path.join(ROOT, '.build-venv', 'Scripts', 'python.exe')
OUT = os.path.join(ROOT, 'build')
NAME = 'acTweaker'

NEUTRAL_MAIN_MR = ('import "engine_sim.mr"\n\n'
                   '// Nothing staged yet. acTweaker rewrites this file whenever it stages a car,\n'
                   '// importing exactly that one engine - each engine defines its own main node.\n')


def tracked(prefix):
    out = subprocess.run(['git', 'ls-files', '-z', prefix], cwd=ROOT, check=True,
                         capture_output=True).stdout.decode('utf-8')
    return [f for f in out.split('\0') if f]


def shipped(path):
    name = os.path.basename(path)
    return not (name.startswith('test_') or name in ('run_tests.py', 'run tests.bat')
                or '/test_fixtures/' in path)


def build():
    if not os.path.isfile(VENV_PY):
        sys.exit('No build environment. Create it with:\n'
                 '  python -m venv .build-venv\n'
                 '  .build-venv\\Scripts\\python -m pip install pyinstaller')

    stage = tempfile.mkdtemp(prefix='actweaker-stage-')
    try:
        src = os.path.join(stage, NAME)
        for f in tracked('acTweaker/'):
            if not shipped(f):
                continue
            dest = os.path.join(stage, f.replace('/', os.sep))
            os.makedirs(os.path.dirname(dest), exist_ok=True)
            shutil.copyfile(os.path.join(ROOT, f), dest)
        with open(os.path.join(src, 'enginetools', 'es', 'assets', 'main.mr'), 'w',
                  encoding='utf-8', newline='') as f:
            f.write(NEUTRAL_MAIN_MR)

        modules = sorted(f[:-3] for f in os.listdir(src) if f.endswith('.py'))
        args = [VENV_PY, '-m', 'PyInstaller', '--noconfirm', '--clean', '--windowed',
                '--name', NAME, '--contents-directory', '.',
                '--distpath', OUT, '--workpath', os.path.join(stage, 'work'),
                '--specpath', stage,
                '--add-data', '%s%s%s' % (os.path.join(src, 'enginetools'), os.pathsep, 'enginetools'),
                '--add-data', '%s%s%s' % (os.path.join(src, 'sounds'), os.pathsep, 'sounds'),
                '--add-data', '%s%s%s' % (os.path.join(src, 'README.md'), os.pathsep, '.')]
        #: Every module, named: one imported only inside a function, or by a string, would
        #: otherwise be found missing the first time a player clicks the button that needs it.
        for m in modules:
            args += ['--hidden-import', m]
        args.append(os.path.join(src, 'actweaker.py'))

        target = os.path.join(OUT, NAME)
        if os.path.isdir(target):
            shutil.rmtree(target)

        result = subprocess.run(args, cwd=src, capture_output=True, text=True)
        if result.returncode != 0:
            sys.exit(result.stderr[-4000:] + '\nPyInstaller FAILED')
    finally:
        shutil.rmtree(stage, ignore_errors=True)

    exe = os.path.join(OUT, NAME, NAME + '.exe')
    if not os.path.isfile(exe):
        sys.exit('PyInstaller reported success but %s is missing' % exe)

    total = sum(os.path.getsize(os.path.join(d, f))
                for d, _, fs in os.walk(os.path.join(OUT, NAME)) for f in fs)
    print('%s  (%.1f MB folder, %d modules)' % (exe, total / 1e6, len(modules)))
    return os.path.join(OUT, NAME)


if __name__ == '__main__':
    build()
