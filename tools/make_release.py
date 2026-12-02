"""Build the release zip - the exact set of files a player downloads, and nothing else.

    python tools/make_release.py [--no-build]

Writes dist/acExporter-<version>.zip, the version being acExporter/Version.h's - set it with
tools/set_version.py first. It refuses to package while the places carrying the version
disagree. By default it rebuilds both plugin DLLs and acTweaker.exe first, so the zip can never
carry a build older than the source beside it; --no-build skips that and instead REFUSES to
package a build older than the newest source file. Either way the packaged acTweaker.exe is run
with --selftest on a copy of itself, and must load the bundled recorder and compile a real
engine, before anything is zipped.

WHY A FIXED LIST. The tester pack of 2026-09-19 was zipped by hand, and the repo holds a lot that
must never reach a player: the offline test suite, the design notes, Camshaft's SDK and example
plugin, archived experiments, acTweaker's own settings and the cars it has staged. So the zip is
built from git's TRACKED files under three folders, minus the test files - an untracked file
lying in the working tree can never slip in, and a new tracked file shows up in the listing this
prints, where it can be looked at.

What goes where:

    plugin/acExporter_x64.dll, plugin/acExporter_x86.dll
                        Automation loads one of them; the SDK asks for both.
    acTweaker/          the companion tool as acTweaker.exe, with Python inside it
                        (tools/build_actweaker.py) - players need no Python of their own
    acApps/             the two CSP Lua apps
    Install.bat, Uninstall.bat, install.ps1
                        double-click to install; finds both games through Steam
    LICENSE.txt         the exporter's own licence, GPL-3.0
    LICENSES/           every third-party licence the download is bound by
    + any files in docs/release/ (the README / install notes), copied to the top level

The player-facing text is NOT written here: put it in docs/release/ in your own words.
"""
import argparse
import fnmatch
import hashlib
import io
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import set_version  # noqa: E402
import build_actweaker  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MSBUILD = 'C:/Program Files (x86)/Microsoft Visual Studio/18/BuildTools/MSBuild/Current/Bin/MSBuild.exe'
BUILDS = os.path.join(ROOT, 'acExporter', 'Builds', 'Release')
DLLS = (('acExporter_x64.dll', 'x64'), ('acExporter_x86.dll', 'Win32'))

#: Sources shipped as they are. acTweaker is NOT among them any more: it ships as the packaged
#: build in build/acTweaker/, which build_actweaker.py makes from the same tracked sources.
SHIPPED = ('acApps/',)

#: Tracked, but for development only.
LEFT_OUT = ()
FROZEN = os.path.join(ROOT, 'build', 'acTweaker')
FIXTURE = os.path.join(ROOT, 'acTweaker', 'test_fixtures', 'engine.mr')

#: Written fresh rather than copied: the tracked copy is rewritten every time acTweaker stages a
#: car on this machine, so whatever it holds at release time is whichever car was last recorded.
NEUTRAL_MAIN_MR = ('import "engine_sim.mr"\n\n'
                   '// Nothing staged yet. acTweaker rewrites this file whenever it stages a car,\n'
                   '// importing exactly that one engine - each engine defines its own main node.\n')
MAIN_MR = 'acTweaker/enginetools/es/assets/main.mr'

LICENCES = (
    #: THE EXPORTER'S OWN, at the top of the zip where a player sees it. GPL-3.0, chosen
    #: 2026-11-30: Camshaft's SDK is CC BY-SA 4.0, and GPLv3 is a licence Creative Commons
    #: lists as compatible with BY-SA 4.0 adaptations.
    ('LICENSE', 'LICENSE.txt'),
    ('acExporter/acExporter/License.txt', 'LICENSES/Camshaft-SDK-CC-BY-SA-4.0.txt'),
    ('acTweaker/enginetools/LICENSE-engine-sim.txt', 'LICENSES/engine-sim-MIT.txt'),
    ('acTweaker/enginetools/LICENSE-ESRecorder.txt', 'LICENSES/ESRecorder-MIT.txt'),
    ('acTweaker/sounds/NOTICE.txt', 'LICENSES/sounds-CC0.txt'),
)

#: The Python runtime inside acTweaker.exe, and the libraries its Windows build carries
#: (OpenSSL, libffi, Tcl/Tk, bzip2 and the rest): Python's own LICENSE.txt covers them all.
#: Taken from the installation the build environment was made from.
PYTHON_LICENCE = 'LICENSES/Python-PSF.txt'

#: Things that must never be in a player's download, checked on the finished zip.
#: Not '*test_*': engine-sim's own impulse responses are called test_engine_*.wav, and
#: sound-library/impulse_responses.mr loads them, so leaving them out breaks every compile.
NEVER = ('acTweaker/test_*', '*run_tests*', '*run tests*', '*.bak*', '*.kn5', '*.pdb', '*__pycache__*', '*settings.json',
         '*/assets/engines/*', '*error_log*', 'tools/*', 'docs/*', '*ExporterSDK*',
         '*csvExporter*', 'archive/*', '*.bank')


def tracked(prefix):
    out = subprocess.run(['git', 'ls-files', '-z', prefix], cwd=ROOT, check=True,
                         capture_output=True).stdout.decode('utf-8')
    return [f for f in out.split('\0') if f]


def newest_source():
    files = tracked('acExporter/acExporter/') + tracked('acExporter/Include/')
    return max(os.path.getmtime(os.path.join(ROOT, f)) for f in files)


def build():
    for name, platform in DLLS:
        print('building %s ...' % name)
        result = subprocess.run([MSBUILD, 'acExporter.sln', '-p:Configuration=Release',
                                 '-p:Platform=' + platform, '-p:PlatformToolset=v145',
                                 '-v:minimal', '-nologo'],
                                cwd=os.path.join(ROOT, 'acExporter'), capture_output=True, text=True)
        if result.returncode != 0:
            sys.exit(result.stdout[-3000:] + '\nBUILD FAILED for ' + platform)


def python_licence():
    cfg = os.path.join(ROOT, '.build-venv', 'pyvenv.cfg')
    home = None
    for line in open(cfg, encoding='utf-8'):
        key, _, value = line.partition('=')
        if key.strip() == 'home':
            home = value.strip()
    path = os.path.join(home or '', 'LICENSE.txt')
    if not os.path.isfile(path):
        sys.exit('No LICENSE.txt beside the Python the build environment uses (%s)' % home)
    return path


def newest_tweaker_source():
    files = [f for f in tracked('acTweaker/') if not os.path.basename(f).startswith('test_')]
    return max(os.path.getmtime(os.path.join(ROOT, f)) for f in files)


def selftest_frozen():
    """Run the packaged exe's own check on a COPY, so the build folder stays exactly as built."""
    work = tempfile.mkdtemp(prefix='actweaker-selftest-')
    try:
        copy = os.path.join(work, 'acTweaker')
        shutil.copytree(FROZEN, copy)
        report = os.path.join(work, 'report.txt')
        subprocess.run([os.path.join(copy, 'acTweaker.exe'), '--selftest', report, FIXTURE],
                       cwd=copy, timeout=300)
        text = open(report, encoding='utf-8').read() if os.path.isfile(report) else '(no report)'
        if not text.rstrip().endswith('\nOK') or 'frozen True' not in text:
            sys.exit('acTweaker.exe failed its self-test:\n' + text)
        print('acTweaker.exe self-test: ' + ' | '.join(l for l in text.splitlines()
                                                         if l.startswith(('compiled', 'recorder'))))
    finally:
        shutil.rmtree(work, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--no-build', action='store_true')
    args = ap.parse_args()
    version = set_version.current()
    print('packaging %s' % version)

    if not args.no_build:
        build()
        build_actweaker.build()

    source_time = newest_source()

    for name, _ in DLLS:
        path = os.path.join(BUILDS, name)
        if not os.path.isfile(path):
            sys.exit('%s is missing - build it, or run without --no-build.' % path)
        if os.path.getmtime(path) < source_time:
            sys.exit('%s is OLDER than the source - rebuild it, or run without --no-build.' % name)

    exe = os.path.join(FROZEN, 'acTweaker.exe')
    if not os.path.isfile(exe):
        sys.exit('%s is missing - run tools/build_actweaker.py, or run without --no-build.' % exe)
    if os.path.getmtime(exe) < newest_tweaker_source():
        sys.exit('acTweaker.exe is OLDER than acTweaker\'s source - rebuild it, or run without --no-build.')

    selftest_frozen()

    entries = []  # (archive name, source path or None, bytes or None)

    for name, _ in DLLS:
        entries.append(('plugin/' + name, os.path.join(BUILDS, name), None))

    for prefix in SHIPPED:
        for f in tracked(prefix):
            if any(fnmatch.fnmatch(f, pat) for pat in LEFT_OUT):
                continue
            if f == MAIN_MR:
                entries.append((f, None, NEUTRAL_MAIN_MR.encode('utf-8')))
            else:
                entries.append((f, os.path.join(ROOT, f), None))

    for folder, _, files in os.walk(FROZEN):
        for f in sorted(files):
            path = os.path.join(folder, f)
            arc = 'acTweaker/' + os.path.relpath(path, FROZEN).replace(os.sep, '/')
            entries.append((arc, path, None))

    entries.append((PYTHON_LICENCE, python_licence(), None))

    #: THE INSTALLER, at the top where a player sees it first: Install.bat finds Automation and
    #: Assetto Corsa through Steam and puts every piece in its place (installer/install.ps1).
    for name in ('Install.bat', 'Uninstall.bat', 'install.ps1'):
        entries.append((name, os.path.join(ROOT, 'installer', name), None))

    for src, dest in LICENCES:
        entries.append((dest, os.path.join(ROOT, src), None))

    notes = os.path.join(ROOT, 'docs', 'release')
    if os.path.isdir(notes) and os.listdir(notes):
        for f in sorted(os.listdir(notes)):
            entries.append((f, os.path.join(notes, f), None))
    else:
        print('NOTE: docs/release/ is empty - the zip has no README or install notes yet.')

    bad = [a for a, _, _ in entries for pat in NEVER if fnmatch.fnmatch(a, pat)]
    if bad:
        sys.exit('refusing to package: ' + ', '.join(sorted(set(bad))))

    names = [a for a, _, _ in entries]
    if len(names) != len(set(names)):
        sys.exit('two files would land on the same path in the zip')

    dist = os.path.join(ROOT, 'dist')
    os.makedirs(dist, exist_ok=True)
    out = os.path.join(dist, 'acExporter-%s.zip' % version)

    with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as z:
        for arc, src, data in entries:
            if data is not None:
                z.writestr(arc, data)
            else:
                z.write(src, arc)

    total = 0
    for arc, src, data in entries:
        size = len(data) if data is not None else os.path.getsize(src)
        total += size
        print('  %9d  %s' % (size, arc))
    print('%d files, %.1f MB unpacked, %.1f MB zipped -> %s'
          % (len(entries), total / 1e6, os.path.getsize(out) / 1e6, out))

    #: FOR acTweaker's UPDATER, which installs nothing it cannot verify against this file.
    #: Attach BOTH to the GitHub release; without the .sha256 the updater sends players to the
    #: releases page instead.
    digest = hashlib.sha256(open(out, 'rb').read()).hexdigest()
    with open(out + '.sha256', 'w', encoding='ascii', newline='\n') as f:
        f.write('%s  %s\n' % (digest, os.path.basename(out)))
    print('sha256 %s -> %s' % (digest, out + '.sha256'))
    print('ATTACH BOTH to the GitHub release: %s and %s'
          % (os.path.basename(out), os.path.basename(out) + '.sha256'))


if __name__ == '__main__':
    main()
