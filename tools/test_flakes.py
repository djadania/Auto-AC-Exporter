"""Check the metallic flake: the amount comes from Automation, the pattern resembles Kunos'.

    python test_flakes.py

WHY. Reported 2026-09-17: a car whose body is Automation's "LavaMetallic" came out flat and bright
in AC against the deep metallic orange Automation renders. The colour was never wrong - the flake
was not carried at all.

Automation keeps a paint's flake as a scalar (MasterFlake, 0 upwards; 2 is the strongest seen) and
its colour as HSV in linear light. The exporter cannot see paints, only materials, so the join is
the tint: a material arrives wearing the sRGB encoding of its paint's linear colour. Checked here
against the values read out of a real car's dump.

How the flake is carried was read off Kunos' own mx5, whose paint points txDetail at
metal_detail.dds:

    metal_detail.dds   RGB one flat colour, ALPHA loud noise      the pattern, tiled 35x
    the paint diffuse  the livery in RGB, ALPHA smooth            how much flake this colour wants

So the pattern is shared by the whole car and each colour's amount rides in its own swatch's
alpha. These checks hold the exporter to that arrangement, and compare the pattern it generates
against Kunos' on the numbers that describe a sparkle: how bright the specks are and how few.
"""
import io
import os
import re
import struct

import lupa

import matdump

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources', 'acExporter.lua')
CPP = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Kn5Writer.cpp')
MGR = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'ExportManager.cpp')
ASTON = 'D:/SteamLibrary/steamapps/common/assettocorsa/content/cars/aston_martin_v12_2010/skins'
MX5 = ('D:/SteamLibrary/steamapps/common/assettocorsa/content/cars/ks_mazda_mx5_nd/'
       'mazda_mx5_lod_a.kn5')

#: paint name, HSV as Automation stores it, flake, and the tint the DLL must see - every one of
#: these was read out of the PS Auris' own dump
PAINTS = [
    ('LavaMetallic', 3.0, 1.0, 1.0, 2.0, 'FF3F00'),
    ('Sunset', 0.0, 0.98046875, 0.60067749, 0.8, 'CC1C1C'),
    ('Artic', 216.0, 1.0, 0.823974609, 0.67, '009BEA'),
    ('Cinza', 227.0, 0.16015626, 0.21347862, 2.0, '75787F'),
]


def kunos_alpha(path, texture):
    """Alpha statistics of a DXT5 texture inside a kn5, decoded block by block."""
    d = open(path, 'rb').read()
    o = [6]

    def i32():
        v = struct.unpack_from('<i', d, o[0])[0]
        o[0] += 4
        return v

    def st():
        n = i32()
        v = d[o[0]:o[0] + n].decode('utf-8', 'replace')
        o[0] += n
        return v

    ver = i32()
    if ver > 5:
        i32()
    for _ in range(i32()):
        i32()
        name = st()
        n = i32()
        blob = d[o[0]:o[0] + n]
        o[0] += n
        if name != texture:
            continue
        h, w = struct.unpack_from('<II', blob, 12)
        if blob[84:88] != b'DXT5':
            return None
        #: EVERY TEXEL, not just each block's two endpoints. The endpoints are the extremes of
        #: their block by construction, so counting those alone puts the mean half again too
        #: high and the speck count four times over.
        vals, off = [], 128
        for _b in range((w // 4) * (h // 4)):
            a0, a1 = blob[off], blob[off + 1]
            bits = int.from_bytes(blob[off + 2:off + 8], 'little')
            if a0 > a1:
                table = [a0, a1] + [((6 - i) * a0 + (i + 1) * a1) // 7 for i in range(6)]
            else:
                table = ([a0, a1] + [((4 - i) * a0 + (i + 1) * a1) // 5 for i in range(4)]
                         + [0, 255])
            for i in range(16):
                vals.append(table[(bits >> (3 * i)) & 7])
            off += 16
        bright = sum(1 for v in vals if v > 180) / float(len(vals))
        return dict(size=w, mean=sum(vals) / float(len(vals)), bright=bright,
                    low=min(vals), high=max(vals))
    return None


def textures(path, wanted):
    """The named textures' raw bytes, straight out of the kn5."""
    d = open(path, 'rb').read()
    o = [6]

    def i32():
        v = struct.unpack_from('<i', d, o[0])[0]
        o[0] += 4
        return v

    def st():
        n = i32()
        v = d[o[0]:o[0] + n].decode('utf-8', 'replace')
        o[0] += n
        return v

    ver = i32()
    if ver > 5:
        i32()
    out = {}

    for _ in range(i32()):
        i32()
        name = st()
        size = i32()
        blob = d[o[0]:o[0] + size]
        o[0] = o[0] + size                                        # NOT +=: see test_flakes' note
        if name in wanted:
            out[name] = blob

    return out


def mean_alpha(blob):
    """A DDS texture's mean alpha, or None where it carries no alpha at all."""
    h, w = struct.unpack_from('<II', blob, 12)
    four = blob[84:88]

    if four == b'DXT1':
        return None

    vals = []

    if four in (b'DXT5', b'DXT3'):
        blocks = (w // 4) * (h // 4)
        step = max(1, blocks // 4096)                             #: a sample is enough for a mean

        for b in range(0, blocks, step):
            o = 128 + b * 16
            if o + 16 > len(blob):
                break
            if four == b'DXT5':
                a0, a1 = blob[o], blob[o + 1]
                bits = int.from_bytes(blob[o + 2:o + 8], 'little')
                table = [a0, a1] + ([((6 - i) * a0 + (i + 1) * a1) // 7 for i in range(6)]
                                    if a0 > a1
                                    else [((4 - i) * a0 + (i + 1) * a1) // 5 for i in range(4)]
                                    + [0, 255])
                for i in range(16):
                    vals.append(table[(bits >> (3 * i)) & 7])
            else:
                for i in range(8):
                    vals.append((blob[o + i] & 15) * 17)
                    vals.append((blob[o + i] >> 4) * 17)
    else:
        px = blob[128:128 + w * h * 4]
        vals = [px[i + 3] for i in range(0, len(px), 4)]

    return sum(vals) / float(len(vals)) if vals else None


def main():
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    rt.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    rt.execute(io.open(LUA, encoding='utf-8').read())
    g = rt.globals()

    print("each paint reaches the DLL under the tint its materials wear")

    for name, h, s, v, flake, want in PAINTS:
        calc = rt.eval('''function(h, s, v, flake)
          return { CarInfo = { TrimInfo = { PaintParameters = { Paints = {
            one = { [1] = 'p', [2] = { CarBaseColor = { Value = { H = h, S = s, V = v } },
                                       MasterFlake = { Value = flake } } } } } } } }
        end''')(h, s, v, flake)
        out = g.PaintFlakes(calc)
        got = dict((k, out[k]) for k in out) if out else {}
        check(want in got and abs(got[want] - flake) < 1e-4,
              '%-13s HSV(%.0f, %.2f, %.2f) flake %.2f  ->  %s' % (name, h, s, v, flake, want))

    #: a paint with no flake says nothing rather than saying zero
    calc = rt.eval('''function()
      return { CarInfo = { TrimInfo = { PaintParameters = { Paints = {
        flat = { [1] = 'p', [2] = { CarBaseColor = { Value = { H = 0, S = 0, V = 1 } },
                                    MasterFlake = { Value = 0 } } } } } } } }
    end''')()
    out = g.PaintFlakes(calc)
    check(len([k for k in out] if out else []) == 0,
          'a paint with no flake sends nothing, so nothing is matched to it')

    print()
    print('the pattern the exporter generates, against Kunos\' own')

    cpp = io.open(CPP, encoding='utf-8', errors='replace').read()
    body = cpp[cpp.index('void BuildFlakePattern'):]
    body = body[:body.index('\n\t}')]

    bright = re.search(r'roll < (\d+)\)', body)
    dull = re.search(r'roll < (\d+)\)', body[bright.end():])
    spark = re.search(r'\(unsigned char\)\((\d+) \+ \(h >> 8\) % (\d+)\)', body)
    ground = re.search(r'\(unsigned char\)\((\d+) \+ \(h >> 24\) % (\d+)\)', body)
    mid = re.search(r'\(unsigned char\)\((\d+) \+ \(h >> 16\) % (\d+)\)', body)

    check(all([bright, dull, spark, ground, mid]), 'the generator reads as expected')

    if all([bright, dull, spark, ground, mid]):
        pb = int(bright.group(1)) / 1000.0
        pd = int(dull.group(1)) / 1000.0 - pb
        mean = (pb * (int(spark.group(1)) + int(spark.group(2)) / 2.0)
                + pd * (int(mid.group(1)) + int(mid.group(2)) / 2.0)
                + (1 - pb - pd) * (int(ground.group(1)) + int(ground.group(2)) / 2.0))
        print('     ours: %.0f%% specks over %d..%d, mean alpha %.1f'
              % (pb * 100, int(ground.group(1)), int(spark.group(1)) + int(spark.group(2)), mean))

        kunos = kunos_alpha(MX5, 'metal_detail.dds') if os.path.exists(MX5) else None

        if kunos:
            print('     Kunos: %.0f%% specks over %d..%d, mean alpha %.1f  (%d square)'
                  % (kunos['bright'] * 100, kunos['low'], kunos['high'], kunos['mean'],
                     kunos['size']))
            check(abs(mean - kunos['mean']) < 15,
                  'the mean brightness is within 15 counts of theirs')
            check(abs(pb - kunos['bright']) < 0.08,
                  'and about as many texels are a speck (%.0f%% against %.0f%%)'
                  % (pb * 100, kunos['bright'] * 100))
        else:
            print('     (no Assetto Corsa install here, so Kunos\' own could not be compared)')

    print()
    print('how it is written, and who takes it')

    check('BuildDdsMipped(dds, flake, 256, 256)' in cpp,
          'car_paint.dds is generated at 256 square AND mipped, so it settles with distance')
    check('rgba[at + 0] = 127;' in cpp,
          'the pattern itself is colourless - each paint tints its own copy of it')

    swatch = cpp[cpp.index('const bool paintSwatch'):]
    swatch = swatch[:swatch.index(': alpha;')]
    check('transparent' in swatch and '"paint"' in swatch,
          'only opaque paint takes it - everything else keeps alpha as its opacity')
    check('* 0.5f' in swatch and '> 2.0f' in swatch,
          "Automation's scale of 2 is full flake, and anything above it is clamped")

    #: THE PAINT'S SWATCH IS NEUTRAL AND ITS ALPHA IS EMPTY. Both halves matter: the alpha is the
    #: detail map's mask and it masks the detail OUT, so anything but zero hides some of the
    #: flake - 255 hides all of it, which is what shipped twice - and the grey is what multiplies
    #: to no change against a detail map the shader reads at double strength.
    check('(paintSwatch || cabinSwatch) ? (unsigned char)0 : alpha' in cpp,
          'a paint swatch leaves the mask fully open')
    check('paintSwatch ? 127 :' in cpp,
          'and its rgb is neutral grey, because the colour has moved to the detail map')

    detail = cpp[cpp.index('void BuildPaintDetail'):]
    detail = detail[:detail.index('\n\t}')]

    check('rgba[at + 0] = r;' in detail,
          "the detail map carries the paint's own colour, which is what CM writes there too")
    check('mean + ((float)rgba[at + 3] - mean) * amount' in detail,
          'and its alpha is the flake, scaled about its own mean so no-flake still shades alike')

    #: THE ONE THAT SHIPPED SILENTLY. The pattern was written, pointed at, and never read:
    #: isAdditive is the switch that makes the shader look at the detail map's alpha at all.
    check('const float paintAdditive = paintDetail ? 2.0f : 0.0f;' in cpp,
          'paint sets isAdditive = 2, which is what makes the shader read the flake')

    #: ONE DETAIL MAP PER COLOUR, AND THE PAINT SHOP NAMES IT. CM rewrites the texture its entry
    #: names: that used to be the flat swatch, sampled with uvs that wrap the whole car, so CM's
    #: flakes came out centimetres across and the slider had to be turned off. The detail map is
    #: tiled 35 times across a panel, which is where a flake is the size of a flake.
    mgr = io.open(MGR, encoding='utf-8', errors='replace').read()

    check('BuildPaintDetail(detail, 256' in cpp,
          'each paint group gets its own detail map, generated at 256 square')
    check('car_paint_%d.dds' in cpp and 'strcpy_s(name, "car_paint.dds")' in cpp,
          "the biggest group keeps the plain name CM's LOD generator looks for")
    check('"        \\"flakesAvailable\\": true,' in mgr,
          "and the paint shop's flake slider is back on")
    check('groups[i].paintTexture.c_str()' in mgr,
          'with the entry naming that detail map rather than the flat swatch')

    #: AND THE FLEET SAYS THE SAME, read off the stock cars rather than restated here
    cars = os.path.dirname(os.path.dirname(MX5))

    if os.path.isdir(cars):
        from collections import Counter
        seen = Counter()

        for name in sorted(os.listdir(cars)):
            if not name.startswith('ks_'):
                continue
            folder = os.path.join(cars, name)
            models = [f for f in os.listdir(folder) if f.endswith('.kn5')
                      and 'lod' not in f.lower() and 'collider' not in f.lower()]
            if not models:
                continue
            try:
                mats, _tex = matdump.materials(os.path.join(folder, models[0]))

                for m in mats:
                    if ('MultiMap' in m['shader'] and 'paint' in m['name'].lower()
                            and m['props'].get('useDetail', 0) > 0.5):
                        seen[m['props'].get('isAdditive', 0)] += 1
            except Exception:                                     # noqa: BLE001
                continue

        #: THE READER MUST HAVE READ SOMETHING. This block used its own kn5 parser, which
        #: skipped four bytes per texture and threw on every stock car - so `seen` was empty,
        #: the check below never ran, and a test that proved nothing printed nothing.
        check(sum(seen.values()) > 50,
              'the stock fleet could be read at all (%d paint materials)' % sum(seen.values()))

        if seen:
            top = seen.most_common(1)[0]
            print('     the stock fleet writes isAdditive %g on %d of %d such materials'
                  % (top[0], top[1], sum(seen.values())))
            check(top[0] == 2.0, 'and 2 is what they mostly write, which is what we write')

    #: WHAT CONTENT MANAGER ITSELF WRITES, read off a car that ships skins it generated. Each
    #: one records the colour it was asked for beside the texture it produced, so this is the
    #: arrangement from the horse's mouth rather than from a forum: the colour goes into the
    #: detail map's RGB one for one, and the flake into that map's alpha.
    if os.path.isdir(ASTON):
        import json

        pairs = []

        for name in sorted(os.listdir(ASTON)):
            folder = os.path.join(ASTON, name)
            texture = os.path.join(folder, 'metal_detail.dds')
            recipe = os.path.join(folder, 'cm_skin.json')

            if not (os.path.exists(texture) and os.path.exists(recipe)):
                continue
            try:
                body = json.load(io.open(recipe, encoding='utf-8')).get('body', {})
                asked = body.get('color', '')
                blob = io.open(texture, 'rb').read()
            except Exception:                                     # noqa: BLE001
                continue

            if len(asked) != 9 or struct.unpack_from('<I', blob, 84)[0] != 0:
                continue                                          #: only the uncompressed ones

            h, w = struct.unpack_from('<II', blob, 12)
            px = blob[128:128 + w * h * 4]
            want = (int(asked[3:5], 16), int(asked[5:7], 16), int(asked[7:9], 16))
            got = (px[2], px[1], px[0])                           #: stored bgra
            pairs.append((name, asked, want, got))

        if pairs:
            same = sum(1 for _n, _a, want, got in pairs if want == got)
            print('     Content Manager wrote the asked colour into the detail map exactly on '
                  '%d of %d of its own skins' % (same, len(pairs)))
            print('       e.g. %s asked %s, texture holds (%d, %d, %d)'
                  % (pairs[0][0], pairs[0][1], pairs[0][3][0], pairs[0][3][1], pairs[0][3][2]))
            check(same == len(pairs),
                  'which is one for one, and is why our detail map holds the tint unscaled')

    #: WHICH WAY ROUND, read off the stock cars rather than argued. If Kunos filled the alpha
    #: on the materials that use a detail map, the rule above would be backwards.
    if os.path.isdir(cars):
        zero = filled = 0

        for name in sorted(os.listdir(cars)):
            if not name.startswith('ks_'):
                continue
            folder = os.path.join(cars, name)
            models = [f for f in os.listdir(folder) if f.endswith('.kn5')
                      and 'collider' not in f.lower()]
            if not models:
                continue
            path = os.path.join(folder, sorted(models)[0])

            try:
                mats, _tex = matdump.materials(path)
                users = [m for m in mats if 'txDetail' in m['slots'] and 'txDiffuse' in m['slots']
                         and m['props'].get('useDetail', 0) > 0.5]
                if not users:
                    continue
                blobs = textures(path, set(m['slots']['txDiffuse'] for m in users))
            except Exception:                                     # noqa: BLE001
                continue

            for m in users:
                blob = blobs.get(m['slots']['txDiffuse'])
                if blob is None:
                    continue
                try:
                    mean = mean_alpha(blob)
                except Exception:                                 # noqa: BLE001
                    continue
                if mean is None:
                    continue
                if mean < 2:
                    zero += 1
                elif mean > 253:
                    filled += 1

        if zero + filled > 20:
            print('     of the stock detail-using materials, %d leave the diffuse alpha at '
                  'zero and %d fill it' % (zero, filled))
            check(zero > filled * 10,
                  'so an empty mask is the norm, which is what full flake is written as')

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
