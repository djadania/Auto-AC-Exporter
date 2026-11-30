"""Check Automation's carbon PAINT: recognised, routed through the paint path, woven at real scale.

    python test_fibrepaint.py

WHY. Reported 2026-09-21: the carbon on a tester's Z-Performance was "completely broken" - flat
grey, with jagged seams. It was not a carbon material at all. The builder had painted twenty square
metres of the car - diffuser, lip, vents, wing - with a CARBON PAINT, which Automation hands over as
a material called M_AramidFibre: the fibre colour as its tint, the base as its second tint, and no
picture, because Automation projects the weave in WORLD space in the paint shader. The exporter
did not recognise it, wrote a flat swatch, and three of its four materials were stamped - whole-car
uvs, where a centimetre weave cannot live.

So a fibre paint now goes through the paint path - it is clear coated, so paint's gloss is right -
with the carbon twill in its detail map, tiled per material from how many uv units a metre of that
material actually spans. This holds the pieces:

  * the name rule catches M_AramidFibre and leaves the carbon MATERIAL (MI_CarbonFiber) alone;
  * it is routed to paint, gets the twill as its detail, never shares a detail map with a plain
    colour, never takes car_paint.dds, and never goes in the paint shop;
  * on the real Z-Performance, the tiling each fibre material would be given puts the weave at
    87.5 repeats per metre, whatever its uvs - 0.05 units a metre on a stamped panel, 113 on the
    one that is not.
"""
import io
import math
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import test_mirrorring as kn5                                     # noqa: E402

WRITER = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Kn5Writer.cpp')
MANAGER = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'ExportManager.cpp')
ZPERF = ('D:/SteamLibrary/steamapps/common/assettocorsa/content/cars/'
         'Djadania PS Z-Line (27) Zperformance (Minilift)/model.kn5')


def main():
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    w = io.open(WRITER, encoding='utf-8-sig').read()
    m = io.open(MANAGER, encoding='utf-8-sig').read()

    print('the rule')

    rule = w[w.index('bool IsFibrePaint('):]
    rule = rule[:rule.index('\n\t}\n')]
    names = re.findall(r'lower\.find\("([a-z]+)"\)', rule)

    def fibre(name):
        return any(n in name.lower() for n in names)

    check(fibre('M_AramidFibre') and fibre('M_AramidFibre_52'),
          'M_AramidFibre and its numbered copies are carbon paint')
    check(not fibre('MI_CarbonFiber_CP') and not fibre('MI_CarbonFiber'),
          'the carbon MATERIAL is not - it keeps its own weave path')
    check('m.diffuseTexture == nullptr' in rule, 'and only while it carries no picture of its own')

    print()
    print('where it goes')

    shade = w[w.index('const char* ShadeClassOf('):]
    check(shade.index('IsFibrePaint(m)') < shade.index('m.isPaint || m.isBodyPaint'),
          'it is classed as paint before anything else can claim it')
    check('BuildFibreDetail(detail, 256' in w and 'BuildCarbonWeave(rgba, size, r, g, b, true)' in w,
          'its detail map is the carbon twill, in its own colour, with its specular in the alpha')
    check('IsFibrePaint(model.materials[i]) != IsFibrePaint(model.materials[j])' in w,
          'it never shares a detail map with a plain paint of the same tint')
    check('IsFibrePaint(model.materials[paintDetailOwner[k]])' in w,
          "and never takes car_paint.dds, which CM's LOD generator reads as the car's paint")
    check('m.diffuseTexture != nullptr || m.fibre' in m,
          "it is kept out of CM's paint shop, whose entry would replace the weave")
    check('(paintDetail || cabinDetail) ? detailRepeat[i] : 20.0f' in w, 'and it tiles at its own measured rate')

    repeat = float(re.search(r'double repeat = ([0-9.]+) / density;', w).group(1))
    print('     the weave is tiled to %.1f repeats per metre' % repeat)

    print()
    print('on the real Z-Performance')

    if not os.path.exists(ZPERF):
        print('  (the Z-Performance is not installed here)')
    else:
        #: every fibre mesh's written uv density, as the writer measures it
        r = kn5.Reader(open(ZPERF, 'rb').read())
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
        per = {}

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
                mat = mats[mid] if mid < len(mats) else ''
                if fibre(mat) and not name.endswith('_BACK'):
                    p = [struct.unpack_from('<3f', blob, k * stride) for k in range(vc)]
                    u = [struct.unpack_from('<2f', blob, k * stride + 24) for k in range(vc)]
                    a_sum, d_sum = per.get(mat, (0.0, 0.0))
                    for q in range(0, ic - 2, 3):
                        a, b, c = idx[q:q + 3]
                        e1 = [p[b][k] - p[a][k] for k in range(3)]
                        e2 = [p[c][k] - p[a][k] for k in range(3)]
                        cr = [e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2],
                              e1[0] * e2[1] - e1[1] * e2[0]]
                        metres = 0.5 * math.sqrt(sum(x * x for x in cr))
                        units = 0.5 * abs((u[b][0] - u[a][0]) * (u[c][1] - u[a][1])
                                          - (u[c][0] - u[a][0]) * (u[b][1] - u[a][1]))
                        if metres > 1e-10:
                            a_sum += metres
                            d_sum += math.sqrt(units / metres) * metres
                    per[mat] = (a_sum, d_sum)
            for _ in range(n):
                node()

        node()

        check(len(per) >= 2, '%d carbon paint materials found on it' % len(per))
        worst = 0.0
        for mat in sorted(per):
            area, weighted = per[mat]
            density = weighted / area
            mult = min(5000.0, max(0.5, repeat / density)) if density > 1e-4 else 35.0
            achieved = mult * density
            worst = max(worst, abs(achieved - repeat) / repeat if density > 1e-4 else 0.0)
            print('     %-20s %6.2f m2   %8.3f uv/m -> detail x%-8.1f = %.1f repeats/m'
                  % (mat, area, density, mult, achieved))
        check(worst < 0.01, 'every one of them lands the weave at %.1f repeats per metre' % repeat)

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
