"""Check the Android Auto canvas against the rule CSP itself enforces.

    python test_infoscreen.py

WHY. CSP's Android Auto refuses a display whose size it does not like, and draws the refusal ON
the screen instead of the head unit. Reported 2026-09-17 on the PS Auris: "Display is too large:
1024x1024". The exporter had been writing 1024 wide by whatever the panel's shape asked for, which
on a square screen is 1024 tall.

The rule is not documented anywhere, but it is readable: CSP ships the script, and its
checkCompatibility() in extension/lua/cars/android_auto/system.lua says

    at least 640 x 320, at most 1280 x 800, and never narrower than 4:3

So this test does two things:

  * reads those four numbers out of CSP's own script and out of ExportManager.cpp, and requires
    them to agree - if CSP ever changes them, the exporter is wrong and this says so;
  * walks panel shapes from a tall slot to a letterbox and checks the canvas the exporter would
    write passes CSP's test for every one of them.

Both halves skip cleanly where Assetto Corsa is not installed.
"""
import io
import os
import re

HERE = os.path.dirname(os.path.abspath(__file__))
CPP = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'ExportManager.cpp')

SYSTEM_LUA = ('D:/SteamLibrary/steamapps/common/assettocorsa/extension/lua/cars/'
              'android_auto/system.lua')


def canvas_for(aspect, max_w, max_h, min_w, min_h, min_aspect):
    """The exporter's sizing, in the same order it applies the bounds."""
    if not aspect > min_aspect:
        aspect = min_aspect

    w = float(max_w)
    h = w / aspect

    if h > max_h:
        h = float(max_h)
        w = h * aspect

    if w < min_w:
        w = float(min_w)
        h = w / aspect

    if h < min_h:
        h = float(min_h)

    w = int(w + 0.5) & ~1
    h = int(h + 0.5) & ~1
    w, h = min(w, max_w), min(h, max_h)

    #: rounding the width down can leave it a fraction under 4:3, which CSP refuses - the height
    #: gives way, being the axis with room to spare
    widest = (w * 3 // 4) & ~1
    return w, min(h, widest)


def main():
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    cpp = io.open(CPP, encoding='utf-8', errors='replace').read()
    body = cpp[cpp.index('void AuExpManager::SetupInfotainment'):]
    body = body[:body.index('\nvoid AuExpManager::', 10)]

    ours = dict(
        max_w=float(re.search(r'canvasW = ([\d.]+)f', body).group(1)),
        max_h=float(re.search(r'canvasH = ([\d.]+)f;', body).group(1)),
        min_w=float(re.search(r'if \(canvasW < ([\d.]+)f\)', body).group(1)),
        min_h=float(re.search(r'if \(canvasH < ([\d.]+)f\)', body).group(1)),
        min_aspect=4.0 / 3.0,
    )
    print("what the exporter believes: %d x %d at most, %d x %d at least, never under 4:3"
          % (ours['max_w'], ours['max_h'], ours['min_w'], ours['min_h']))

    if os.path.exists(SYSTEM_LUA):
        lua = io.open(SYSTEM_LUA, encoding='utf-8', errors='replace').read()
        small = re.search(r'size\.y < (\d+) or size\.x < (\d+)', lua)
        large = re.search(r'size\.y > (\d+) or size\.x > (\d+)', lua)
        narrow = re.search(r'size\.x < size\.y \* (\d+)/(\d+)', lua)

        check(bool(small and large and narrow), "CSP's own checkCompatibility was found and read")

        if small and large and narrow:
            csp = dict(min_h=float(small.group(1)), min_w=float(small.group(2)),
                       max_h=float(large.group(1)), max_w=float(large.group(2)),
                       min_aspect=float(narrow.group(1)) / float(narrow.group(2)))
            print("what CSP enforces:          %d x %d at most, %d x %d at least, never under %.2f"
                  % (csp['max_w'], csp['max_h'], csp['min_w'], csp['min_h'], csp['min_aspect']))

            for key in ('max_w', 'max_h', 'min_w', 'min_h'):
                check(ours[key] == csp[key],
                      '%-6s agrees: ours %d, CSP %d' % (key, ours[key], csp[key]))

            check(abs(ours['min_aspect'] - csp['min_aspect']) < 1e-6,
                  'the narrowest allowed shape agrees: %.3f' % csp['min_aspect'])
    else:
        print('  (no Assetto Corsa install here, so CSP\'s own rule could not be read)')

    print()
    print('every panel shape, from a tall slot to a letterbox, gives a canvas CSP accepts')

    for label, aspect in (('a square tablet', 1.0), ('taller than wide', 0.6),
                          ('the reported Auris panel', 135.0 / 135.0), ('4:3 exactly', 4.0 / 3.0),
                          ('16:9 widescreen', 16.0 / 9.0), ('a wide strip', 4.0),
                          ('absurdly wide', 20.0)):
        w, h = canvas_for(aspect, **ours)
        ok = (640 <= w <= 1280 and 320 <= h <= 800 and w >= h * 4.0 / 3.0 - 1e-6)
        check(ok, '%-24s aspect %5.2f -> canvas %4d x %3d' % (label, aspect, w, h))

    #: THE ONE THAT WAS SHIPPING. 1024x1024 is what the car was refused for, and the sizing must
    #: not be able to produce it again from any shape.
    shapes = [canvas_for(a / 20.0, **ours) for a in range(4, 400)]
    check((1024, 1024) not in shapes,
          'no panel shape can produce the 1024x1024 that was refused')
    check(all(w <= 1280 and h <= 800 for w, h in shapes),
          'and none of the %d shapes tried exceeds the ceiling' % len(shapes))

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
