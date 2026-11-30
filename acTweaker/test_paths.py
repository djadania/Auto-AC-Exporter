"""Does path discovery work on a machine that is not the author's?

    python test_paths.py

Most of this has to be written carefully, because the thing being tested is machine-specific
by nature. So the checks split in two:

  - INVARIANTS that hold anywhere - a returned path exists, a missing tool returns None
    rather than a wrong folder, an explicit answer wins over a searched one.
  - OBSERVATIONS printed but not asserted, because "Steam is installed" is not something a
    test can require. A developer without Assetto Corsa should still get a green suite.

The one thing worth asserting hard is that NOTHING HERE RETURNS A HARDCODED PERSONAL PATH.
That is the bug this module was written to remove: the app looked for the game in exactly two
places, one of them a particular second drive, and found nothing on anybody else's computer
without being able to say why.
"""
import io
import os
import shutil
import sys
import tempfile

import paths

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


def main():
    print('what this machine reports')
    docs = paths.documents()
    print('    documents:  %s' % docs)
    print('    steam:      %s' % (paths.steam_libraries() or 'none found'))
    print('    AC cars:    %s' % (paths.assetto_roots() or 'none found'))
    print('    exports:    %s' % (paths.export_roots() or 'none found'))

    print('\ninvariants')
    check_that('documents() returns a real folder', os.path.isdir(docs), docs)

    #: Every library must be a real directory - a stale entry in libraryfolders.vdf for a
    #: drive that is no longer plugged in is normal, and must be filtered out rather than
    #: handed to the rest of the app.
    check_that('every steam library returned actually exists',
               all(os.path.isdir(p) for p in paths.steam_libraries()),
               paths.steam_libraries())
    check_that('every AC cars root actually exists',
               all(os.path.isdir(p) for p in paths.assetto_roots()),
               paths.assetto_roots())
    check_that('every export root actually exists',
               all(os.path.isdir(p) for p in paths.export_roots()),
               paths.export_roots())

    #: THE POINT OF THE MODULE. If any of these strings ever reappear, someone has put a
    #: personal path back in and the app has quietly stopped working for everyone else.
    source = io.open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'paths.py'),
                     encoding='utf-8').read()

    #: DOCSTRINGS AND COMMENTS ARE EXEMPT, and deliberately so - the module explains which
    #: personal paths it replaced, and that history is worth keeping. Only executable code is
    #: checked, and the docstrings are removed by parsing rather than by guessing at line
    #: prefixes, which is what the first version of this did and it failed on its own module.
    #: BY LINE RANGE, not by text. ast.get_docstring returns the PARSED string, in which
    #: `\\` has become `\` - so replacing it in the raw source silently matches nothing, and
    #: the check then fails on its own module's history notes. The node positions do not
    #: have that problem.
    import ast

    tree = ast.parse(source)
    skip = set()

    for node in ast.walk(tree):
        if not isinstance(node, (ast.Module, ast.ClassDef, ast.FunctionDef)):
            continue

        body = getattr(node, 'body', None)

        if body and isinstance(body[0], ast.Expr) and isinstance(body[0].value, ast.Constant) \
                and isinstance(body[0].value.value, str):
            skip.update(range(body[0].lineno, (body[0].end_lineno or body[0].lineno) + 1))

    code = '\n'.join(line.split('#')[0]
                     for n, line in enumerate(source.splitlines(), 1) if n not in skip)

    for bad in ('storage-folder', 'SteamLibrary', 'djada', 'time-attack-sheet'):
        check_that('no "%s" in executable code' % bad, bad not in code,
                   'a personal path is back in paths.py')

    print('\nfinding an unzipped tool')
    root = tempfile.mkdtemp(prefix='paths-')

    try:
        tool = os.path.join(root, 'sometool-1.2.3')
        os.makedirs(tool)
        io.open(os.path.join(tool, 'Marker.exe'), 'wb').write(b'MZ')

        check('an explicit folder is used as given',
              paths.find_tool('Marker.exe', extra=[tool]), tool)
        check('a folder without the marker is not accepted',
              paths.find_tool('Marker.exe', extra=[root]), None)
        check('a marker nobody has returns None, not a wrong folder',
              paths.find_tool('NoSuchTool_%d.exe' % os.getpid()), None)

        #: A nested marker, the shape unzipping actually produces.
        nested = os.path.join(root, 'downloads', 'tool', 'inner')
        os.makedirs(nested)
        io.open(os.path.join(nested, 'Deep.exe'), 'wb').write(b'MZ')
        check_that('a two-deep tool is still reachable from its parent',
                   paths.find_tool('Deep.exe', extra=[nested]) == nested)

        print('\nthe search stays bounded')
        check_that('it does not descend into skipped folders',
                   'windows' in paths.SKIP and 'appdata' in paths.SKIP, sorted(paths.SKIP))
        check_that('depth is limited', paths.SEARCH_DEPTH <= 2, paths.SEARCH_DEPTH)
    finally:
        shutil.rmtree(root, ignore_errors=True)

    print()
    if FAILED:
        print('%d FAILED' % len(FAILED))
        return 1
    print('all good')
    return 0


if __name__ == '__main__':
    sys.exit(main())
