"""Check the rain block: the section is CSP's, the keys are CSP's, and the filter finds the cabin.

    python test_rain.py

WHY. Reported 2026-09-17 with a photograph: driving in rain, the wet paint look reaches parts of
the cabin it has no business on. CSP decides what is sheltered by baking a rain occlusion map from
the car - ours bakes fine, 1.1 MB for that car against 267 KB for Kunos' mx5 - but an Automation
interior is fixtures sitting in an open shell rather than a sealed cabin, so parts of it read as
open sky.

CSP takes an answer per car: [RAIN_FX_OCCLUSION_ADJUSTMENT_...] with a MESHES or MATERIALS filter
and a WETNESS bound, which is what its own configs for the Kunos cars use on their windscreens.

Nothing here can drive the game, so what is checked is that we are speaking CSP's language and
pointing at our own cabin:

  * the section name and every key we write appear in CSP's binary;
  * the same section appears in CSP's own car configs, so the shape is one it really parses;
  * the filter names COCKPIT_HR, and the writer really does put the interior under that node -
    if either side ever renames it, the block would quietly stop matching anything.
"""
import io
import os
import re

HERE = os.path.dirname(os.path.abspath(__file__))
CPP = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'ExportManager.cpp')
WRITER = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Kn5Writer.cpp')

AC = 'D:/SteamLibrary/steamapps/common/assettocorsa'
CSP_BINARY = os.path.join(AC, 'dwrite.dll')
CSP_CARS = os.path.join(AC, 'extension', 'config', 'cars', 'loaded')


def main():
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    cpp = io.open(CPP, encoding='utf-8', errors='replace').read()

    #: the block as the exporter writes it
    block = re.search(r'ini \+= "(\[RAIN_FX[^"]*)"\s*\n\s*"([^"]*)";', cpp)
    check(block is not None, 'the exporter writes a rain block')

    if not block:
        print('\nFAILED 1 check(s)')
        return 1

    text = (block.group(1) + block.group(2)).replace('\\r\\n', '\n')
    print()
    for line in text.strip().split('\n'):
        print('     %s' % line)
    print()

    section = re.match(r'\[([A-Z_]+)', text).group(1)
    keys = dict(re.findall(r'^([A-Z_]+)=(\S*)$', text, re.M))

    check(section.startswith('RAIN_FX_OCCLUSION_ADJUSTMENT'),
          'it is the occlusion adjustment section, not something invented')
    check('MESHES' in keys and 'WETNESS_MAX' in keys,
          'it names the meshes and bounds their wetness')
    check(keys.get('WETNESS_MAX') == '0', 'and the bound is zero - the cabin stays dry')

    print()
    print("against CSP's own vocabulary")

    if os.path.exists(CSP_BINARY):
        blob = io.open(CSP_BINARY, 'rb').read().decode('latin-1', 'ignore')
        check('RAIN_FX_OCCLUSION_ADJUSTMENT' in blob,
              'CSP knows RAIN_FX_OCCLUSION_ADJUSTMENT')

        for key in sorted(keys):
            check(key in blob, 'CSP knows %s' % key)
    else:
        print('  (no Assetto Corsa install here, so the keys could not be confirmed)')

    if os.path.isdir(CSP_CARS):
        users = []
        for name in os.listdir(CSP_CARS):
            if not name.endswith('.ini'):
                continue
            body = io.open(os.path.join(CSP_CARS, name), encoding='utf-8',
                           errors='replace').read()
            if 'RAIN_FX_OCCLUSION_ADJUSTMENT' in body:
                users.append(name)

        check(bool(users),
              "CSP's own car configs use the same section (%s)"
              % ', '.join(sorted(users)[:3]))
    else:
        print('  (no CSP car configs here, so the shape could not be compared)')

    print()
    print('and the filter points at our own cabin')

    node = re.search(r'MESHES=parent:(\w+)', text)
    check(node is not None, 'the filter selects meshes by their parent node')

    if node:
        writer = io.open(WRITER, encoding='utf-8', errors='replace').read()
        #: the node the writer emits the interior under, and the word it sorts meshes by
        check(('out.String("%s")' % node.group(1)) in writer
              or ('"%s"' % node.group(1)) in writer,
              '%s is a node the writer really emits' % node.group(1))

        cockpit = writer[writer.index('//COCKPIT_HR, holding the interior.'):]
        cockpit = cockpit[:cockpit.index('WriteTurningDummy')] if 'WriteTurningDummy' in cockpit \
            else cockpit[:4000]
        check('find("INTERIOR")' in cockpit,
              'and it fills that node with the meshes named INTERIOR, which is what gets kept dry')

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
