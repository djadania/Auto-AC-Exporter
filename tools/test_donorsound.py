"""Where a sound donor's IDs are found - checked against a real Assetto Corsa install.

    python tools/test_donorsound.py

Reported 2026-12-01: players got no engine sound unless acTweaker made one. The exporter copied
a donor's bank and looked its event IDs up ONLY in AC's global content/sfx/GUIDs.txt, which lists
Kunos cars alone. Without the right Kunos DLC the search fell through to any installed car, often
a mod, whose IDs live in its OWN sfx/GUIDs.txt (frequently under another car's name) - so the map
came out with no engine events and the engine was silent.

This lifts DonorGuidSource (and its two helpers) out of ExportManager.cpp, compiles it with MSVC,
and runs it over the real install:

  - every Kunos car on the exporter's shortlists that is installed must resolve from the global
    map, under its own folder name;
  - mod cars with their own map must resolve from it, and every GUID listed under the prefix
    found must be present in that car's bank - otherwise the re-pointed map would point nowhere;
  - the source must use the check in all four places a donor is chosen, and skip cars this
    exporter wrote.

Also prints how many installed mods the OLD lookup would have left silent.
Skips (and passes) without Visual Studio's compiler or without an AC install.
"""
import glob
import os
import re
import subprocess
import sys
import tempfile
import uuid

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCE = os.path.join(ROOT, 'acExporter', 'acExporter', 'ExportManager.cpp')
VCVARS = glob.glob(r'C:\Program Files*\Microsoft Visual Studio\*\*\VC\Auxiliary\Build\vcvars64.bat')

SHORTLIST = ['ks_toyota_ae86', 'ks_mazda_mx5_cup', 'abarth500', 'ks_toyota_gt86', 'ks_audi_sport_quattro',
             'ks_audi_r8_plus', 'bmw_m3_e30', 'ks_porsche_911_carrera_rsr', 'ferrari_458',
             'ks_mercedes_amg_gt3', 'ks_lamborghini_huracan_gt3', 'ks_lamborghini_countach',
             'ks_maserati_250f_12cyl', 'ks_alfa_mito_qv', 'bmw_1m', 'ks_nissan_gtr',
             'ks_porsche_935_78_moby_dick', 'ks_porsche_918_spyder']

DRIVER = r'''
#include <windows.h>
#include <string>
#include <fstream>
#include <iterator>
#include <vector>
#include <cstdio>
#include <objbase.h>
%s
int wmain(int argc, wchar_t** argv) {
    const std::wstring root = argv[1];
    const std::string global = ReadWholeFile(root + L"\\content\\sfx\\GUIDs.txt");
    for (int i = 2; i < argc; i++) {
        std::string text, prefix;
        bool own = false;
        const bool ok = DonorGuidSource(root, argv[i], global, &text, prefix, own);
        printf("%%d\t%%d\t%%s\n", ok ? 1 : 0, own ? 1 : 0, prefix.c_str());
    }
    return 0;
}
'''


def extract(src, signature):
    start = src.find(signature)
    if start < 0:
        raise SystemExit('FAIL: %s not found in ExportManager.cpp' % signature)
    line = src.rfind('\n', 0, start) + 1
    brace = src.find('{', src.find(')', start))
    depth = 0
    i = brace
    while i < len(src):
        ch = src[i]
        if ch in '"\'':
            # skip a string or character literal, escapes included
            j = i + 1
            while j < len(src) and src[j] != ch:
                j += 2 if src[j] == '\\' else 1
            i = j + 1
            continue
        if src.startswith('//', i):
            i = src.find('\n', i)
            continue
        if ch == '{':
            depth += 1
        elif ch == '}':
            depth -= 1
            if depth == 0:
                return src[line:i + 1]
        i += 1
    raise SystemExit('FAIL: unbalanced braces after ' + signature)


def find_ac():
    try:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import localpaths  # noqa: F401
    except Exception:
        pass
    for c in [r'D:\SteamLibrary\steamapps\common\assettocorsa',
              r'C:\Program Files (x86)\Steam\steamapps\common\assettocorsa']:
        if os.path.isfile(os.path.join(c, 'content', 'sfx', 'GUIDs.txt')):
            return c
    return None


def main():
    src = open(SOURCE, encoding='utf-8-sig').read()
    fails = []

    body = src[src.find('bool AuExpManager::CopyDonorSound()'):]
    body = body[:body.find('\nbool AuExpManager::', 10)]
    if body.count('resolvable(roots[r]') != 4:
        fails.append('CopyDonorSound checks resolvable() in %d places, want 4' % body.count('resolvable(roots[r]'))
    if 'geometry_report.txt' not in body:
        fails.append('the fallback search does not skip cars this exporter wrote')
    if 'globalOf(acRoot), &source, eventKey, ownMap' not in body:
        fails.append('the map is not built from DonorGuidSource')

    # AC lowercases the car's folder name before asking for an event; public CSP and vanilla AC
    # then match exactly, so every event needs a lowercase line too (2026-12-01: silent engines
    # for every player not on a CSP preview build).
    if '" event:/cars/" + carLower + "/" + event' not in body:
        fails.append('CopyDonorSound does not write the events in lowercase as well')
    # The bank is copied byte for byte with the donor's own GUIDs. Swapping them for fresh ones
    # (up to 0.2.1) loaded but played nothing on public CSP and plain AC - FMOD_ERR_EVENT_NOTFOUND.
    if 'ReplaceGuidBytes(' in body or 'CoCreateGuid(' in body:
        fails.append('CopyDonorSound rewrites GUIDs inside the copied bank again')
    if 'IsOldRenamedBank(' not in body:
        fails.append('CopyDonorSound no longer replaces banks an older exporter gave fresh GUIDs')
    silent = src[src.find('bool AuExpManager::WriteSilentSound()'):]
    silent = silent[:silent.find('\nbool AuExpManager::', 10)]
    if '" event:/cars/" + carLower + "/"' not in silent:
        fails.append('WriteSilentSound does not write the events in lowercase as well')

    ac = find_ac()
    if not VCVARS or not ac:
        for f in fails:
            print('FAIL ' + f)
        print('test_donorsound: %s (compile/install part SKIPPED)' % ('FAILED' if fails else 'OK'))
        return 1 if fails else 0

    work = tempfile.mkdtemp(prefix='donor-')
    code = '\n\n'.join(extract(src, s) for s in
                       ['static bool ParseGuidText', 'static std::string WideToUtf8',
                        'static std::string ReadWholeFile', 'static bool EngineGuidInBank',
                        'static bool DonorGuidSource'])
    cpp = os.path.join(work, 'donor.cpp')
    open(cpp, 'w', encoding='utf-8').write(DRIVER % code)
    exe = os.path.join(work, 'donor.exe')
    subprocess.run('call "%s" >nul 2>&1 && cl /nologo /O2 /EHsc /utf-8 /Fe"%s" ole32.lib /Fo"%s\\\\" "%s" >"%s\\cl.log" 2>&1'
                   % (VCVARS[0], exe, work, cpp, work), shell=True, cwd=work)
    if not os.path.isfile(exe):
        raise SystemExit('FAIL: did not compile:\n' + open(os.path.join(work, 'cl.log'), errors='replace').read()[-3000:])

    cars_dir = os.path.join(ac, 'content', 'cars')
    cars = sorted(c for c in os.listdir(cars_dir)
                  if os.path.isfile(os.path.join(cars_dir, c, 'sfx', c + '.bank'))
                  and not os.path.isfile(os.path.join(cars_dir, c, 'geometry_report.txt')))

    results = {}
    for i in range(0, len(cars), 60):
        chunk = cars[i:i + 60]
        out = subprocess.run([exe, ac] + chunk, capture_output=True, text=True, encoding='utf-8').stdout.splitlines()
        for car, line in zip(chunk, out):
            ok, own, prefix = line.split('\t')
            results[car] = (ok == '1', own == '1', prefix)

    global_text = open(os.path.join(ac, 'content', 'sfx', 'GUIDs.txt'), encoding='utf-8', errors='replace').read()

    for car in SHORTLIST:
        if car not in results:
            continue
        ok, own, prefix = results[car]
        if not ok or own or prefix != 'event:/cars/%s/' % car:
            fails.append('%s: resolved=%s own=%s prefix=%s, want the global map under its own name' % (car, ok, own, prefix))

    checked = silent_before = unresolved = 0
    for car, (ok, own, prefix) in results.items():
        old_events = (' event:/cars/%s/' % car) in global_text
        if not old_events:
            silent_before += 1
        if not ok:
            unresolved += 1
            continue
        if not own:
            continue
        bank = open(os.path.join(cars_dir, car, 'sfx', car + '.bank'), 'rb').read()
        engine = [l.split(' ', 1)[0] for l in open(os.path.join(cars_dir, car, 'sfx', 'GUIDs.txt'),
                                                 encoding='utf-8', errors='replace')
                  if (' ' + prefix + 'engine_ext') in l]
        checked += 1
        if not engine or not any(uuid.UUID(g.strip('{}')).bytes_le in bank for g in engine):
            fails.append('%s: chosen map %s has an engine_ext the bank does not hold' % (car, prefix))

    print('  %d donor-capable cars: %d resolve (%d from their own map, engine GUID found in the bank), '
          '%d have no engine the bank holds and are now skipped' % (
              len(results), len(results) - unresolved, checked, unresolved))
    print('  the OLD lookup found no events for %d of them - each one a silent engine if picked' % silent_before)

    for f in fails[:15]:
        print('FAIL ' + f)
    print('test_donorsound: %s' % ('FAILED' if fails else 'OK'))
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
