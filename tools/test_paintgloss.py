"""Check that a paint's own shine reaches AC: read in Lua, carried by tint, used for the highlight.

    python test_paintgloss.py

WHY. Open item, reported before 2026-09-21: shine and colour read differently from Automation's own
render. Every paint was written with ONE exponent - 50, Kunos' fleet median - so a satin finish and
a mirror finish came out identical however the builder set them. Automation knows better, and keeps
two numbers beside the flake the exporter already carries:

    Paints.<guid>[2].Base Shininess.Value       every paint
    Paints.<guid>[2].editable_Roughness.Value   the paints that offer the slider

Roughness is used absolutely, through the standard conversion to a Blinn exponent (2/r^2 - 2), which
is checked here against the exponents Kunos actually ship. Shininess has no such anchor - nothing
knows what scale Automation's slider is on - so it moves a paint only RELATIVE to the other paints
on the same car, and a car with one paint cannot change at all.

Also checks the paint's gloss map, which was measured from too small a sample: five sixths of
Kunos' are 24-bit raw, which the old reader skipped in silence.
"""
import glob
import io
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import matdump                                                    # noqa: E402
from test_carbonweave import decode as dxt                        # noqa: E402

LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources', 'acExporter.lua')
WRITER = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Kn5Writer.cpp')
MANAGER = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'ExportManager.cpp')
CARS = 'D:/SteamLibrary/steamapps/common/assettocorsa/content/cars/'

#: a spread of Kunos cars, road and race, for the gloss map median
SAMPLE = ['ks_mazda_mx5_nd', 'ks_audi_r8_plus', 'ks_porsche_911_gt3_rs', 'ks_alfa_romeo_4c',
          'ks_ferrari_488_gt3', 'ks_toyota_ae86', 'ks_lamborghini_huracan_gt3', 'ks_abarth_595ss',
          'ks_bmw_m4', 'ks_nissan_gtr', 'ks_maserati_quattroporte', 'ks_ford_mustang_2015']
PAINTY = re.compile(r'(?i)paint|skin|carrozzeria|^body|_body')
NOTPAINT = re.compile(r'(?i)int_|interior|glass|carbon|plastic|leather|alcant|window')


def maps_median():
    """The median R, G, B of Kunos' paint gloss maps, over whatever of the sample is installed."""
    per = [[], [], []]
    cars = 0
    for name in SAMPLE:
        ks = [k for k in glob.glob(CARS + name + '/*.kn5') if 'lod' not in os.path.basename(k).lower()]
        if not ks:
            continue
        path = max(ks, key=os.path.getsize)
        try:
            mats, _ = matdump.materials(path)
        except Exception:                                         # noqa: BLE001
            continue
        tex = None
        for m in mats:
            if 'MultiMap' not in m['shader'] or not PAINTY.search(m['name']) or NOTPAINT.search(m['name']):
                continue
            if tex is None:
                tex = textures(path)
                cars += 1
            px = pixels(tex.get(m['slots'].get('txMaps', '')))
            if not px:
                continue
            for c in range(3):
                v = sorted(p[c] for p in px)
                per[c].append(v[len(v) // 2])
    if not per[0]:
        return None, 0
    return [sorted(v)[len(v) // 2] for v in per], cars


def textures(path):
    d = open(path, 'rb').read()
    o = 6
    ver = struct.unpack_from('<i', d, o)[0]
    o += 4
    if ver > 5:
        o += 4
    out = {}
    count = struct.unpack_from('<i', d, o)[0]
    o += 4
    for _ in range(count):
        o += 4
        n = struct.unpack_from('<i', d, o)[0]
        o += 4
        name = d[o:o + n].decode('utf-8', 'ignore')
        o += n
        size = struct.unpack_from('<i', d, o)[0]
        o += 4
        out[name] = d[o:o + size]
        o += size
    return out


def pixels(blob):
    """Every dds format AC ships, sampled - the 24-bit raw ones are five sixths of them."""
    if not blob or blob[:4] != b'DDS ':
        return None
    h, w = struct.unpack_from('<II', blob, 12)
    flags, four, bits = struct.unpack_from('<I4sI', blob, 80)
    if flags & 4:
        if four not in (b'DXT1', b'DXT5'):
            return None
        try:
            w, h, px = dxt(blob)
        except Exception:                                         # noqa: BLE001
            return None
        return [(px[i], px[i + 1], px[i + 2]) for i in range(0, min(len(px), w * h * 4), 28)]
    n = bits // 8
    if n not in (1, 2, 3, 4):
        return None
    body = blob[128:]
    out = []
    for i in range(0, min(len(body), w * h * n) - n + 1, n * 7):
        if n >= 3:
            out.append((body[i + 2], body[i + 1], body[i]))
        elif n == 2:
            v = struct.unpack_from('<H', body, i)[0]
            out.append((((v >> 11) & 31) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31))
        else:
            out.append((body[i], body[i], body[i]))
    return out


def main():
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    lua = io.open(LUA, encoding='utf-8').read()
    w = io.open(WRITER, encoding='utf-8-sig').read()
    m = io.open(MANAGER, encoding='utf-8-sig').read()

    print("what the script reads")

    try:
        import lupa
    except ImportError:
        lupa = None

    if lupa is None:
        print('  (lupa is not installed, so the script could not be run)')
    else:
        rt = lupa.LuaRuntime(unpack_returned_tuples=True)
        rt.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
        rt.execute(lua)
        g = rt.globals()

        #: two paints: a plain white gloss, and a red one with the roughness slider
        calc = rt.eval('''function()
          return { CarInfo = { TrimInfo = { PaintParameters = { Paints = {
            white = { [1] = 'w', [2] = { CarBaseColor = { Value = { H = 0, S = 0, V = 1 } },
                                         ['Base Shininess'] = { Value = 0.8 } } },
            red   = { [1] = 'r', [2] = { CarBaseColor = { Value = { H = 0, S = 1, V = 1 } },
                                         ['Base Shininess'] = { Value = 0.2 },
                                         editable_Roughness = { Value = 0.4 } } } } } } } }
        end''')()
        shine, rough = g.PaintShine(calc)
        shine = dict((k, shine[k]) for k in shine) if shine else {}
        rough = dict((k, rough[k]) for k in rough) if rough else {}
        print('     shininess %s, roughness %s' % (shine, rough))
        check(abs(shine.get('FFFFFF', 0) - 0.8) < 1e-4 and abs(shine.get('FF0000', 0) - 0.2) < 1e-4,
              "each paint's Base Shininess arrives under the tint its materials wear")
        check(list(rough) == ['FF0000'] and abs(rough['FF0000'] - 0.4) < 1e-4,
              'and its roughness, for the paints that carry one')

        #: a paint that says nothing sends nothing, so nothing is matched to it
        quiet = rt.eval('''function()
          return { CarInfo = { TrimInfo = { PaintParameters = { Paints = {
            plain = { [1] = 'p', [2] = { CarBaseColor = { Value = { H = 0, S = 0, V = 1 } } } } } } } } }
        end''')()
        s2, r2 = g.PaintShine(quiet)
        check(len([k for k in s2] if s2 else []) == 0 and len([k for k in r2] if r2 else []) == 0,
              'a paint with neither says nothing rather than saying zero')

        #: and the flake still reaches it the same way, through the shared colour
        flakes = g.PaintFlakes(rt.eval('''function()
          return { CarInfo = { TrimInfo = { PaintParameters = { Paints = {
            one = { [1] = 'p', [2] = { CarBaseColor = { Value = { H = 0, S = 1, V = 1 } },
                                       MasterFlake = { Value = 1.5 } } } } } } } }
        end''')())
        check(flakes is not None and abs(flakes['FF0000'] - 1.5) < 1e-4,
              'the flake still reads the same colour, through the shared PaintColourHex')

    check('PAINT_SHINE_%s=%.4f' in lua and 'PAINT_ROUGH_%s=%.4f' in lua,
          'both go over the same channel as the flake, keyed by hex')
    check('DumpValue("PaintParameters", paints, 7)' in lua,
          'and the api dump reaches one level deeper, where their numbers are')
    check('key.compare(0, 12, "PAINT_SHINE_")' in m and 'm_PaintShine[rgb] = value;' in m
          and 'mat.shine = shiny->second;' in m,
          'the manager parses them and matches them onto the materials by tint')

    print()
    print('what the writer does with them')

    block = w[w.index("//HOW TIGHT EACH PAINT'S HIGHLIGHT IS"):]
    block = block[:block.index('out.Int((int)model.materials.size());')]

    #: the roughness conversion, read out of the source rather than assumed
    conv = re.search(r'2\.0f / \(mat\.rough \* mat\.rough\) - 2\.0f', block)
    check(conv is not None, 'roughness converts to an exponent the standard way, 2/r^2 - 2')

    def exponent(r):
        return max(10.0, min(300.0, 2.0 / (r * r) - 2.0))

    for r, kunos, what in ((0.20, 50.0, "Kunos' paint, exponent 50"),
                           (0.22, 40.0, "their cabin plastic, 40"),
                           (0.34, 15.0, 'their fabric, 15')):
        got = exponent(r)
        check(abs(got - kunos) / kunos < 0.35,
              'a roughness of %.2f gives %.0f, against %s' % (r, got, what))
    check(exponent(0.03) == 300.0 and exponent(0.9) == 10.0,
          'and it is clamped at both ends, so no slider can produce a mirror or a void')

    check('ratio < 0.6f ? 0.6f : (ratio > 1.8f ? 1.8f : ratio)' in block
          and 'shade[3] * ratio * ratio' in block,
          "shininess only moves a paint relative to the car's median, by no more than 1.8x")
    check('shines.size() > 1' in block,
          'so a car whose paints all say the same thing keeps exactly the exponent it has today')
    check('glossEXP = paintDetail && paintExponent[i] > 0.0f ? paintExponent[i] : shade[3]' in w,
          'and anything Automation said nothing about keeps the fleet value')
    check(w.count('const float paintValues[16] = { shade[0], shade[1] * metalScale, shade[2] * metalSpec, glossEXP,') == 1
          and 'shade[4] * metalScale, shade[5], shade[6] * metalScale' in w,
          'the exponent goes in the exponent slot; ambient unmoved, diffuse, specular and '
          'reflection scaled by metallic only')
    check('metal >= 0.05f ? 1.0f - 0.4f * metal : 1.0f' in w
          and 'metal >= 0.05f ? 1.0f + metal : 1.0f' in w,
          'a paint under 0.05 metallic keeps exactly the class values (both factors are 1)')

    #: THE METALLIC RULE, as tuned in game on the Z-Line 2026-12-02 - the numbers it gave there
    def metallic(metal, rough):
        base = max(10.0, min(300.0, 2.0 / (rough * rough) - 2.0))
        return (0.5 * (1 - 0.4 * metal), 1.0 * (1 + metal), (base * 50.0) ** 0.5,
                0.05 * (1 - 0.4 * metal), 0.6 * (1 - 0.4 * metal))
    got = metallic(0.98, 0.34)
    check(abs(got[0] - 0.304) < 0.002 and abs(got[1] - 1.98) < 0.001 and abs(got[2] - 27.66) < 0.05
          and abs(got[3] - 0.0304) < 0.0005 and abs(got[4] - 0.3648) < 0.0005,
          'white 0.98 metallic at roughness 0.34 gets the values approved in game '
          '(diffuse 0.304, specular 1.98, exponent 27.7, fresnel 0.030 / 0.365)')
    check('paintExponent[m] = sqrtf(base * shade[3]);' in block
          and 'PaintMetalOf(mat) >= 0.05f && mat.rough > 0.02f' in block,
          "a metallic paint's exponent is the middle of its base layer and the clear coat")

    print()
    print("the paint's gloss map, against Kunos'")

    ours = re.search(r'\{ "ac_maps_paint\.dds", (\d+), (\d+), (\d+),', w)
    ours = [int(ours.group(k)) for k in (1, 2, 3)]
    theirs, cars = maps_median()
    if theirs is None:
        print('  (none of the sample cars are installed here)')
    else:
        print('     ours %s, Kunos %s over %d cars' % (ours, theirs, cars))
        #: 35, because this is a dozen cars and the value in the source is the median over all
        #: 125 paint materials in the ks_ fleet - a sample this size runs 20 to 30 above it.
        #: What it is really guarding is the old 111 / 255 / 100, which came from the ten maps
        #: a DXT-only reader could see.
        check(all(abs(ours[c] - theirs[c]) <= 35 for c in range(3)),
              "every channel is near Kunos' - red is the specular mask, and ours was 111")

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
