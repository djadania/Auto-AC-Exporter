"""Check the digital dash script: it runs, it reads only real fields, and it draws in real colours.

    python test_dash.py

WHY. extension/dash.lua is a CSP scriptable display built from a raw string in
ExportManager.cpp, and a display script that throws draws NOTHING - the panel goes black and
looks exactly like the feature never worked. That has happened: a token left in the script as a
bare line took every dash down with a syntax error for several exports running. Nothing but a
test can see into it before the game does.

So this rebuilds the script the way the exporter does (tools/dashpreview.py holds the machinery,
shared so the test and the picture can never disagree about what the script is), and:

  * runs one frame of it, for a combustion car and an electric one;
  * requires every car field it reads to be documented in CSP's own SDK, and every drawing call
    to exist there - the names are the part that rots;
  * requires every colour the canvas draws to be a REAL colour, nothing above 1. The dash used
    to draw its lit parts at 2 and more; a display target that clamps turns that amber into
    yellow. The glow belongs to the material's emissive, which the script sets once;
  * checks the canvas takes the ARTWORK'S shape where the screen has artwork, and that the grid
    sits where the artwork has it.
"""
import io
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import dashpreview                                                # noqa: E402

CPP = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'ExportManager.cpp')
SDK = ('D:/SteamLibrary/steamapps/common/assettocorsa/extension/internal/lua-sdk/'
       'ac_car_scriptable_display/lib.lua')


def main():
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    raw = dashpreview.template()

    print('the script, as the exporter builds it')

    #: every token the script carries is one the exporter fills, or the script ships broken
    tokens = sorted(set(re.findall(r'@[A-Z]+@', raw)))
    cpp = io.open(CPP, encoding='utf-8-sig').read()
    filler = cpp[cpp.index('void AuExpManager::WriteDashScreen()'):]
    filler = filler[filler.index(')LUA";'):filler.index('WriteExportFile(L"extension/dash.lua"')]

    unfilled = [t for t in tokens if '"%s"' % t not in filler]
    check(not unfilled, 'every token in it (%s) is one the exporter fills%s'
          % (', '.join(tokens), '' if not unfilled else ': UNFILLED %s' % ', '.join(unfilled)))

    for electric in (False, True):
        script = dashpreview.fill(raw, 1024, 512, electric)
        kind = 'an electric car' if electric else 'a combustion car'

        try:
            calls = dashpreview.run(script, dashpreview.SCENES[1][1])
            texts = [c[1] for c in calls if c[0] == 'text']
            check(len(texts) >= 15, 'one frame runs for %s and draws %d readouts'
                  % (kind, len(texts)))
        except Exception as problem:                              # noqa: BLE001
            check(False, 'it throws for %s: %s' % (kind, problem))
            continue

        if electric:
            check('BATT' in texts and 'FUEL' not in texts,
                  'and the electric one shows charge, not litres of fuel it does not have')
        else:
            check('FUEL' in texts and '176' in texts and '5' in texts,
                  'and it shows the fuel, the speed and the gear it was given')

        emissive = [c for c in calls if c[0] == 'emissive']
        check(len(emissive) == 1, '%s: the screen is told to glow, once' % kind)

    print()
    print("against CSP's own SDK")

    fields = set(re.findall(r"field\('([A-Za-z]+)'", raw)) | set(re.findall(r'\bcar\.([A-Za-z]+)', raw))
    wheel = set(re.findall(r'\bw\.([A-Za-z]+)', raw))
    calls = set(re.findall(r'\b(ui\.[A-Za-z]+)\(', raw)) | set(re.findall(r'\b(display\.[A-Za-z]+)\(', raw))

    if os.path.exists(SDK):
        sdk = io.open(SDK, encoding='utf-8', errors='replace').read()
        documented = set(re.findall(r'---@field ([A-Za-z_][A-Za-z_0-9]*)', sdk))
        functions = set(re.findall(r'^function ((?:ui|display)\.[A-Za-z]+)\(', sdk, re.M))

        missing = sorted(f for f in fields | wheel if f not in documented)
        check(not missing, 'every car and wheel field it reads is documented (%d of them)%s'
              % (len(fields | wheel), '' if not missing else ': MISSING %s' % ', '.join(missing)))

        absent = sorted(f for f in calls if f not in functions)
        check(not absent, 'every drawing call it makes exists (%s)%s'
              % (', '.join(sorted(calls)), '' if not absent else ': MISSING %s' % ', '.join(absent)))
    else:
        print('  (no Assetto Corsa install here, so the names could not be confirmed)')

    print()
    print('colours, and where things sit')

    #: REAL COLOURS ONLY. Every rgbm literal in the script, every channel at 1 or under.
    literals = re.findall(r'rgbm\(\s*([0-9.]+),\s*([0-9.]+),\s*([0-9.]+)', raw)
    hot = [l for l in literals if max(float(v) for v in l) > 1.0]
    check(literals and not hot,
          'all %d colours it draws are real colours, none above 1%s'
          % (len(literals), '' if not hot else ': ABOVE 1 %s' % hot))

    glow = re.search(r'local GLOW = ([0-9.]+)', raw)
    check(glow is not None and 1.0 <= float(glow.group(1)) <= 3.0,
          'and the glow is the screen emissive, at %s - Kunos light theirs at 2 to 3'
          % (glow.group(1) if glow else '?'))

    measure = cpp[cpp.index('void AuExpManager::MeasureDashScreen'):]
    measure = measure[:measure.index('\n}\n')]
    check('artwork->GetWidth()' in measure and 'artwork->GetHeight()' in measure,
          "the canvas takes the artwork's shape where the screen carries artwork")

    #: WHERE THE ARTWORK HAS ITS GRID, measured off the 2048x1024 texture the standard dash
    #: ships: outer frame 0.095-0.913 by 0.309-0.938, columns at 0.337 and 0.667, row at 0.681
    grid = ["outline(0.095, 0.309, 0.913, 0.938", "line(0.337, 0.309, 0.337, 0.938",
            "line(0.667, 0.309, 0.667, 0.938", "line(0.095, 0.681, 0.913, 0.681"]
    check(all(g in raw for g in grid), 'the grid sits where the artwork has it')

    check('lowerMaterial.find("abscreen")' in measure and 'm_ScreenH = 512;' in measure,
          'and the standard dash gets its own 2:1 space even when Automation sends no picture')

    #: THE SPLIT PIECES. Automation's standard dash can be built from pieces, and each one frames
    #: its own cell of the same layout through its uvs - which is the whole reason one canvas can
    #: serve them. Measured on every installed export that has pieces: each piece's uv tile has
    #: to land on one cell of the grid, or it would show a fragment of two.
    print()
    print('split pieces, on the installed exports')

    cells = {
        'lap and tyres': (0.095, 0.309, 0.337, 0.681), 'gear': (0.337, 0.309, 0.667, 0.681),
        'readouts': (0.667, 0.309, 0.913, 0.681), 'boost': (0.095, 0.681, 0.337, 0.938),
        'speed': (0.337, 0.681, 0.667, 0.938), 'bars': (0.667, 0.681, 0.913, 0.938),
        'rev bar': (0.095, 0.0, 0.913, 0.309),
    }

    import test_mirrorring as kn5                                 # the kn5 reader it carries

    cars = 'D:/SteamLibrary/steamapps/common/assettocorsa/content/cars'
    pieces = []

    if os.path.isdir(cars):
        for car in sorted(os.listdir(cars)):
            folder = os.path.join(cars, car)
            if not os.path.exists(os.path.join(folder, 'geometry_report.txt')):
                continue
            try:
                found = islands(os.path.join(folder, 'model.kn5'))
            except Exception:                                     # noqa: BLE001
                continue
            for name, rect in found:
                if rect[2] - rect[0] < 0.9 or rect[3] - rect[1] < 0.9:
                    pieces.append((car, name, rect))

    if not pieces:
        print('  (no export here is built from split pieces)')
    else:
        for car, name, rect in pieces:
            area = (rect[2] - rect[0]) * (rect[3] - rect[1])
            best, share = None, 0.0
            for cell, (x0, y0, x1, y1) in cells.items():
                ox = max(0.0, min(rect[2], x1) - max(rect[0], x0))
                oy = max(0.0, min(rect[3], y1) - max(rect[1], y0))
                if area > 0 and ox * oy / area > share:
                    best, share = cell, ox * oy / area
            check(share >= 0.70, '%s: a piece at u %.2f-%.2f v %.2f-%.2f frames the %s cell (%.0f%%)'
                  % (car[:32], rect[0], rect[2], rect[1], rect[3], best, share * 100))

    print()
    print('a car with more than one panel')

    cpp = io.open(CPP, encoding='utf-8-sig').read()

    #: the copy-number rule, compiled out of the exporter and run - a numbered copy is the same
    #: material, so `abscreen_race_57` must not be treated as a second dash
    import iconpreview                                            # noqa: E402
    tools = iconpreview.find_tools()

    if tools is None:
        print('  (no MSVC compiler here, so the material rule could not be run)')
    else:
        body = cpp[cpp.index('std::string AuExpManager::ScreenMaterialBase('):]
        body = body[:body.index('\n}\n') + 3].replace('AuExpManager::', '')
        names = ['abscreen_race', 'abscreen_race_57', 'ABScreen_Race', 'screen_2_11', 'Screen']
        want = ['abscreen_race', 'abscreen_race', 'abscreen_race', 'screen_2', 'screen']
        got = run_cpp(tools, body, names)
        for name, wanted, answer in zip(names, want, got):
            check(answer == wanted, '%-18s -> %-14s (wanted %s)' % (name, answer, wanted))

    panels = cpp[cpp.index('//EVERY PIECE OF THE SAME DASH'):]
    panels = panels[:panels.index('WriteDashScreen();')]
    check('m_ScreenPanels = joined;' in panels and 'm_ScreenMesh = m_ScreenPanels[0];' in panels,
          'the panels are grouped by material, and the biggest is still the one measured against')
    check(panels.count('m_ScreenMeshes.push_back') == 1,
          'every screen mesh on the car is listed for the glow, whichever panel it belongs to')

    ini = cpp[cpp.index('//ONE BLOCK PER PANEL'):]
    ini = ini[:ini.index('//RAIN DOES NOT FALL INSIDE THE CAR')]
    check('for (size_t p = 0; p < m_ScreenPanels.size(); p++)' in ini
          and ini.count('SCRIPTABLE_DISPLAY_...') == 1,
          'and each one is written its own scriptable display, all on the one script')

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


def run_cpp(tools, body, names):
    """Compile one function out of the exporter and ask it about each name."""
    import subprocess
    work = os.path.join(HERE, 'iconpreview_build')
    if not os.path.isdir(work):
        os.makedirs(work)
    calls = '\n'.join('    printf("%%s\\n", ScreenMaterialBase("%s").c_str());' % n for n in names)
    src = ('#include <cstdio>\n#include <cctype>\n#include <string>\n\n%s\nint main()\n{\n%s\n'
           '    return 0;\n}\n' % (body, calls))
    open(os.path.join(work, 'base.cpp'), 'w', encoding='utf-8').write(src)
    env = dict(os.environ)
    env['INCLUDE'] = tools['include']
    env['LIB'] = tools['lib']
    env['PATH'] = tools['bin'] + os.pathsep + env.get('PATH', '')
    built = subprocess.run([tools['cl'], '/nologo', '/EHsc', '/Fe:base.exe', 'base.cpp'],
                           cwd=work, env=env, capture_output=True, text=True)
    if built.returncode != 0:
        print(built.stdout[-1500:])
        raise SystemExit('the material rule did not compile')
    out = subprocess.run([os.path.join(work, 'base.exe')], cwd=work, capture_output=True, text=True)
    return out.stdout.split()


def islands(path):
    """Every connected piece of every `abscreen` mesh in a kn5, as its uv rectangle."""
    import struct
    import test_mirrorring as kn5

    r = kn5.Reader(open(path, 'rb').read())
    r.take(6)
    ver = r.i32()
    if ver > 5:
        r.i32()
    for _ in range(r.i32()):
        r.i32()
        r.s()
        r.take(r.i32())
    mats = []
    for _ in range(r.i32()):
        name = r.s()
        r.s()
        r.take(2)
        if ver > 4:
            r.i32()
        for _ in range(r.i32()):
            r.s()
            r.f32()
            r.take(36)
        for _ in range(r.i32()):
            r.s()
            r.i32()
            r.s()
        mats.append(name)
    out = []

    def node():
        t = r.i32()
        name = r.s()
        n = r.i32()
        r.take(1)
        if t == 1:
            r.take(64)
        elif t in (2, 3):
            r.take(3)
            if t == 3:
                for _ in range(r.i32()):
                    r.s()
                    r.take(64)
            vc = r.i32()
            stride = 44 if t == 2 else 76
            blob = r.take(vc * stride)
            ic = r.i32()
            idx = struct.unpack_from('<%dH' % ic, r.take(ic * 2))
            mid = r.i32()
            r.take(29 if t == 2 else 12)
            if mid < len(mats) and 'abscreen' in mats[mid].lower() and not name.endswith('_BACK'):
                uv = [struct.unpack_from('<2f', blob, k * stride + 24) for k in range(vc)]
                parent = list(range(vc))

                def root(a):
                    while parent[a] != a:
                        parent[a] = parent[parent[a]]
                        a = parent[a]
                    return a

                for k in range(0, ic - 2, 3):
                    a = root(idx[k])
                    parent[root(idx[k + 1])] = a
                    parent[root(idx[k + 2])] = a
                groups = {}
                for k in range(vc):
                    groups.setdefault(root(k), []).append(k)
                for members in groups.values():
                    us = [uv[k][0] for k in members]
                    vs = [uv[k][1] for k in members]
                    out.append((name, (min(us), min(vs), max(us), max(vs))))
        for _ in range(n):
            node()

    node()
    return out


if __name__ == '__main__':
    raise SystemExit(main())
