"""Check the cabin's grain: drawn to Kunos' statistics, tileable, and routed onto the cabin.

    python test_cabingrain.py

WHY. Reported 2026-09-21, on a tester's bus and then the 1000R showcar: interior materials look
much worse in AC than in Automation. On the 1000R, 83% of the cabin was a flat swatch on
ksPerPixel / ksPerPixelAT - MI_Plastic_Matte, MI_Plastic_Matte_Black, MP_Plastic_Inst,
M_Alcantara - where Kunos put cabins on ksPerPixelMultiMap with a small grain texture tiled
through the detail slot: PlasticDetail.dds, alcnt.dds, leather.dds.

The exporter now draws three grains of its own (BuildCabinGrain) and puts the flat cabin
materials on MultiMap with them. This holds the pieces:

  * the grains, compiled out of Kn5Writer.cpp and drawn, carry the specular alpha of Kunos' textures decoded from the
    installed cars, with their colour near white and only faintly textured;
  * each one tiles: the step across its wrapped edge is no bigger than a step inside it;
  * the routing: flat plastic, fabric and leather go to MultiMap with their grain, an empty
    swatch alpha, detail on, not additive, and their own gloss off Kunos' cabin medians; a tyre,
    a textured material and a warning lamp do not.
"""
import io
import os
import re
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import iconpreview                                                # noqa: E402
from test_carbonweave import decode, stats                        # noqa: E402

SRC = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Kn5Writer.cpp')
WORK = os.path.join(HERE, 'iconpreview_build')
CARS = 'D:/SteamLibrary/steamapps/common/assettocorsa/content/cars/'

#: kind, Kunos texture, where to find it, and the figures as measured if it is not installed
KINDS = [
    (1, 'plastic', 'PlasticDetail.dds', 'ks_abarth_595ss/abarth_595ss.kn5', ([92, 92, 92], [57, 99, 144])),
    (2, 'fabric', 'alcnt.dds', 'ks_lamborghini_huracan_gt3/lamborghini_huracan_gt3.kn5',
     ([126, 167, 196], [123, 179, 218])),
    (3, 'leather', 'leather.dds', 'ks_abarth_595ss/abarth_595ss.kn5', ([48, 60, 78], [18, 44, 76])),
]


def grain_code(src):
    start = src.index("\t//THE CABIN'S GRAIN - a detail map")
    end = src.index('\n\t}\n', src.index('void BuildCabinGrain(')) + 4
    return src[start:end]


def draw(tools, src):
    if not os.path.isdir(WORK):
        os.makedirs(WORK)
    harness = '''#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {
%s
}

int main()
{
    FILE* f = fopen("grain.bin", "wb");
    if (f == NULL) return 1;
    for (int kind = 1; kind <= 3; kind++)
    {
        std::vector<unsigned char> px;
        BuildCabinGrain(px, 256, kind);
        fwrite(px.data(), 1, px.size(), f);
    }
    fclose(f);
    return 0;
}
''' % grain_code(src)
    open(os.path.join(WORK, 'grain.cpp'), 'w', encoding='utf-8').write(harness)
    env = dict(os.environ)
    env['INCLUDE'] = tools['include']
    env['LIB'] = tools['lib']
    env['PATH'] = tools['bin'] + os.pathsep + env.get('PATH', '')
    built = subprocess.run([tools['cl'], '/nologo', '/EHsc', '/O2', '/Fe:grain.exe', 'grain.cpp'],
                           cwd=WORK, env=env, capture_output=True, text=True)
    if built.returncode != 0:
        print(built.stdout[-2000:])
        raise SystemExit('the grain code did not compile')
    subprocess.run([os.path.join(WORK, 'grain.exe')], cwd=WORK, check=True)
    data = open(os.path.join(WORK, 'grain.bin'), 'rb').read()
    size = 256 * 256 * 4
    return [data[k * size:(k + 1) * size] for k in range(3)]


def kunos_texture(kn5, wanted):
    path = CARS + kn5
    if not os.path.exists(path):
        return None
    d = open(path, 'rb').read()
    o = 6
    ver = struct.unpack_from('<i', d, o)[0]
    o += 4
    if ver > 5:
        o += 4
    count = struct.unpack_from('<i', d, o)[0]
    o += 4
    for _ in range(count):
        o += 4
        n = struct.unpack_from('<i', d, o)[0]
        o += 4
        name = d[o:o + n].decode('utf-8', 'replace')
        o += n
        size = struct.unpack_from('<i', d, o)[0]
        o += 4
        if name == wanted:
            try:
                return decode(d[o:o + size])
            except Exception:                                     # noqa: BLE001
                return None
        o += size
    return None


def seam(px, n=256):
    """The mean step across the wrapped edge, and the largest across any line inside, both ways."""
    def lum(x, y):
        return px[((y % n) * n + (x % n)) * 4]

    def step(x):
        return sum(abs(lum(x, y) - lum(x + 1, y)) + abs(lum(y, x) - lum(y, x + 1)) for y in range(n)) / (2.0 * n)
    return step(n - 1), max(step(x) for x in range(n - 1))


def main():
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    src = io.open(SRC, encoding='utf-8-sig').read()

    print('the grains')
    tools = iconpreview.find_tools()
    if tools is None:
        print('  (no MSVC compiler here, so the grains could not be drawn)')
    else:
        ours = draw(tools, src)
        for (kind, label, texture, kn5, measured), px in zip(KINDS, ours):
            kunos = kunos_texture(kn5, texture)
            if kunos is not None:
                target_c, target_a = stats(kunos[2])
                where = 'decoded from %s' % kn5.split('/')[0]
            else:
                target_c, target_a = measured
                where = 'as measured (not installed here)'
            c, a = stats(px)
            print("     %-7s Kunos' %s %s: colour %.0f / %.0f / %.0f, alpha %d / %d / %d"
                  % (label, texture, where, target_c[0], target_c[1], target_c[2],
                     target_a[0], target_a[1], target_a[2]))
            print('     %-7s ours:  colour %.0f / %.0f / %.0f, alpha %d / %d / %d'
                  % ('', c[0], c[1], c[2], a[0], a[1], a[2]))
            #: isAdditive 0 multiplies the detail straight through, so white is neutral: at a median
            #: of 127 the 1000R's near-white alcantara came out mid grey
            check(c[1] >= 240 and c[2] <= 255,
                  '%s: the colour sits near white, so the cabin keeps its tint (median %.0f)' % (label, c[1]))
            check(c[0] / 255.0 >= 0.88,
                  '%s: and darkens by no more than 12%% even in its creases - not speckled stone' % label)
            check(all(abs(a[k] - target_a[k]) <= 16 for k in range(3)),
                  "%s: the specular alpha is Kunos' within 16 at p10, p50 and p90" % label)
            edge, inside = seam(px)
            check(edge <= inside,
                  '%s: it tiles - %.1f across the wrapped edge, no more than the %.1f inside'
                  % (label, edge, inside))

    print()
    print('the routing')
    shade = src[src.index('const char* ShadeClassOf('):]
    shade = shade[:shade.index('\n\t}\n')]
    cabin = shade[shade.index("THE CABIN'S OWN THREE SURFACES"):shade.index('return "plastic";')]
    check('m.diffuseTexture == nullptr' in cabin and '!m.tyre' in cabin
          and '!IsTellTaleMaterial(mn)' in cabin and 'lower.find("tyre")' in cabin,
          'only a flat tint is cabin - not a textured material, a tyre or a warning lamp')

    def kind(name):
        low = name.lower()
        fabric = cabin[cabin.index('"alcantara"') - 20:cabin.index('return "fabric"')]
        if any(k in low for k in re.findall(r'lower\.find\("([a-z]+)"\)', fabric)):
            return 'fabric'
        if 'leather' in low or 'vinyl' in low:
            return 'leather'
        if any(k in low for k in ('plastic', 'rubber', 'matte')):
            return 'plastic'
        return None

    for name, want in (('MI_Plastic_Matte', 'plastic'), ('MP_Plastic_Inst_48', 'plastic'),
                       ('M_Alcantara_Inst1', 'fabric'), ('CS_Carpet_Inst', 'fabric'),
                       ('CS_suede_Inst', 'fabric'), ('MI_Leather_01_Black', 'leather'),
                       ('BlackVinyl', 'leather'), ('M_BlackRubber', 'plastic')):
        check(kind(name) == want, '%s is %s' % (name, want))
    check(shade.index('IsFibrePaint(m)') < shade.index("THE CABIN'S OWN THREE SURFACES")
          and shade.index('if (isMetal)') < shade.index("THE CABIN'S OWN THREE SURFACES"),
          'carbon paint and metal are claimed before the cabin can be')

    check('|| CabinGrainOf(m) != 0;' in src, 'the cabin goes on the MultiMap shader')
    check('(paintSwatch || cabinSwatch) ? (unsigned char)0 : alpha' in src,
          'its swatch keeps its colour with an empty alpha, the mask that lets the grain through')
    check('(paintDetail || cabinDetail) ? 1.0f : 0.0f' in src
          and '(paintDetail || cabinDetail) ? detailRepeat[i] : 20.0f' in src
          and 'const float paintAdditive = paintDetail ? 2.0f : 0.0f;' in src,
          'detail on, tiled at its measured rate, and not additive')
    check('"ac_maps_cabin.dds", 84, 255, 85' in src and '? "ac_maps_cabin.dds"' in src,
          "its txMaps is the median of Kunos' cabin maps")
    check('+ cabinGrainCount;' in src and 'out.String(CABIN_GRAIN_NAMES[k]);' in src,
          'each grain the car uses is counted and written')

    rows = dict((n, [float(x.strip().rstrip('f')) for x in v.split(',')]) for n, v in
                re.findall(r'\{ "(plastic|fabric|leather)",\s*\{([^}]*)\}', src))
    for name, spec, exp in (('plastic', 0.20, 40), ('fabric', 0.08, 15), ('leather', 0.15, 20)):
        r = rows.get(name)
        check(r is not None and abs(r[2] - spec) < 1e-4 and abs(r[3] - exp) < 1e-4,
              "%s's gloss is Kunos' cabin median: specular %.2f, exponent %d" % (name, spec, exp))

    repeat = re.search(r'CABIN_GRAIN_REPEAT\[4\] = \{ 0\.0f, ([0-9.]+)f, ([0-9.]+)f, ([0-9.]+)f \}', src)
    check(repeat is not None and float(repeat.group(1)) > float(repeat.group(2)) > float(repeat.group(3)),
          'plastic tiles finest and leather coarsest, in the order Kunos tile theirs')

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
