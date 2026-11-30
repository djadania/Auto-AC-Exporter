"""Check that each material's surface comes from Automation's own roughness, not its name.

    python test_surface.py

WHY. Asked 2026-10-28 to find what Automation hands over that the exporter does not read, because
interiors still looked off. The SDK puts a scalar beside every texture slot, and matched material
by material against the user's own BeamNG export of the same car, those scalars ARE BeamNG's
roughnessFactor, metallicFactor and normalMapStrength. The exporter used none of them: cabin
surfaces were a class guessed from the material's name, so textured carpet and suede (roughness
1.0) fell to the glossy default row, vinyl and leather shared a row, and every normal map went out
at full strength where Automation draws leather's at 0.4.

This compiles the writer's own surface code - lifted verbatim from Kn5Writer.cpp between its
BEGIN and END markers - and checks it against the Kunos medians it is anchored to, against the
cases Automation hands over that are NOT roughnesses, and then prints what it does to every cabin
material in the newest geometry reports.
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
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import localpaths  # noqa: E402

WRITER = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Kn5Writer.cpp')
MANAGER = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'ExportManager.cpp')
WORK = os.path.join(HERE, 'iconpreview_build')
EXPORTS = localpaths.EXPORTS

#: (label, roughness, metal, specular, roughness textured, should it count as authored)
AUTHORED = [
    ('plastic, MP_Plastic_Inst', 0.4, 0.0, 0.0, False, True),
    ('carpet, CS_Carpet_Inst', 1.0, 0.01, 0.0, False, True),
    ('leather, M_Leather_Inst', 0.85, 0.0, 0.0, False, True),
    ('vinyl, WhiteVinyl', 0.55, 0.0, 0.0, False, True),
    ('chrome: zero with metal 1 is real', 0.0, 1.0, 0.0, False, True),
    ('a warning lamp: zero, no map', 0.0, 0.0, 0.0, False, False),
    ('M_BlackRubber: zero, no map', 0.0, 0.0, 0.0, False, False),
    ('AC_Underbody: all three at 1', 1.0, 1.0, 1.0, False, False),
    ('alcantara: x2 over a roughness map', 2.0, 0.0, 0.0, True, False),
]


def surface_code():
    src = io.open(WRITER, encoding='utf-8-sig').read()
    a = src.index('//==== SURFACE FROM AUTOMATION - BEGIN')
    b = src.index('//==== SURFACE FROM AUTOMATION - END ====')
    return src[a:b]


def run(tools, rough_queries):
    if not os.path.isdir(WORK):
        os.makedirs(WORK)
    queries = '\n'.join(
        '    printf("A %%d\\n", AuthoredRoughness(%rf, %rf, %rf, %s) ? 1 : 0);' % (r, m, s, 'true' if t else 'false')
        for _l, r, m, s, t, _w in AUTHORED)
    curve = '\n'.join('    printf("C %%.4f %%.4f %%.4f\\n", %rf, SurfaceExponent(%rf), DielectricSpecular(%rf));'
                      % (r, r, r) for r in rough_queries)
    harness = r'''#include <cmath>
#include <cstdio>
#include <vector>

namespace {
%s
}

static void Normal(float x, float y, float z, float strength)
{
    std::vector<unsigned char> px(4);
    px[0] = (unsigned char)((x + 1.0f) * 127.5f + 0.5f);
    px[1] = (unsigned char)((y + 1.0f) * 127.5f + 0.5f);
    px[2] = (unsigned char)((z + 1.0f) * 127.5f + 0.5f);
    px[3] = 255;
    ScaleNormalRelief(px, strength);
    printf("N %%f %%f %%f %%f %%d %%d %%d %%d\n", x, y, z, strength, px[0], px[1], px[2], px[3]);
}

int main()
{
%s
%s
    Normal(0.6f, 0.0f, 0.8f, 1.0f);
    Normal(0.6f, 0.0f, 0.8f, 0.4f);
    Normal(-0.48f, 0.6f, 0.64f, 0.2f);
    Normal(0.0f, 0.0f, 1.0f, 0.4f);

    {   /* a single-channel map: value in R, G and B, alpha 255 throughout - asked for by A */
        std::vector<unsigned char> m(16);
        for (int p = 0; p < 4; p++) { m[p*4] = m[p*4+1] = m[p*4+2] = 128; m[p*4+3] = 255; }
        printf("M single %%f\n", ChannelMean(m, 0));
    }
    {   /* a packed map: R 50, G 200, B 100, A 10 - each channel asked for by name */
        std::vector<unsigned char> m(16);
        for (int p = 0; p < 4; p++) { m[p*4] = 50; m[p*4+1] = 200; m[p*4+2] = 100; m[p*4+3] = 10; }
        printf("M packed %%f %%f %%f %%f\n", ChannelMean(m, 1), ChannelMean(m, 2), ChannelMean(m, 3), ChannelMean(m, 0));
    }
    {   /* occlusion: white colour, a map black on the left and white on the right, half depth */
        std::vector<unsigned char> d(8, 255), o(8, 255);
        o[0] = o[1] = o[2] = 0;
        BakeAmbientOcclusion(d, 2, 1, o, 2, 1, 1, 0.5f);
        printf("O pair %%d %%d %%d %%d\n", d[0], d[3], d[4], d[7]);
    }
    {   /* a 1x1 map at 128 over a 4x4 colour - sampled by position, not by index */
        std::vector<unsigned char> d(64, 255), o(4, 128);
        o[3] = 255;
        BakeAmbientOcclusion(d, 4, 4, o, 1, 1, 0, 0.5f);
        int lo = 255, hi = 0;
        for (int p = 0; p < 16; p++) { int v = d[p*4]; lo = v < lo ? v : lo; hi = v > hi ? v : hi; }
        printf("O resample %%d %%d\n", lo, hi);
    }
    return 0;
}
''' % (surface_code(), queries, curve)
    open(os.path.join(WORK, 'surface.cpp'), 'w', encoding='utf-8').write(harness)
    env = dict(os.environ)
    env['INCLUDE'] = tools['include']
    env['LIB'] = tools['lib']
    env['PATH'] = tools['bin'] + os.pathsep + env.get('PATH', '')
    built = subprocess.run([tools['cl'], '/nologo', '/EHsc', '/O2', '/Fe:surface.exe', 'surface.cpp'],
                           cwd=WORK, env=env, capture_output=True, text=True)
    if built.returncode != 0:
        print(built.stdout[-2000:])
        raise SystemExit('the surface code did not compile')
    out = subprocess.run([os.path.join(WORK, 'surface.exe')], cwd=WORK, capture_output=True,
                         text=True, check=True).stdout
    return out.splitlines()


def class_rows():
    """The class table's specular and exponent, read out of the writer."""
    src = io.open(WRITER, encoding='utf-8-sig').read()
    rows = {}
    for name, vals in re.findall(r'\{ "([a-z]+)",\s*\{ ([^}]*) \} \}', src):
        nums = [float(v.strip().rstrip('f')) for v in vals.split(',')]
        if len(nums) == 7:
            rows[name] = nums
    return rows


def main():
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    tools = iconpreview.find_tools()
    if tools is None:
        print('  (no C++ compiler found, so the surface code could not be run)')
        return 0

    #: the newest reports, for the before/after table
    reports = []
    for car in sorted(os.listdir(EXPORTS)) if os.path.isdir(EXPORTS) else []:
        rep = os.path.join(EXPORTS, car, 'geometry_report.txt')
        if os.path.exists(rep) and ' xrough=' in io.open(rep, encoding='utf-8', errors='replace').read():
            reports.append(rep)
    cabin = {}
    for rep in reports:
        for line in io.open(rep, encoding='utf-8', errors='replace'):
            m = re.match(r'\s{4}(\S+)\s+([0-9A-F]{6})\s', line)
            shade = re.search(r'shade:(\S+)', line)
            if not m or not shade or shade.group(1) not in ('plastic', 'fabric', 'leather', 'matte', 'default'):
                continue
            mults = dict(re.findall(r' x([A-Za-z0-9]+)=([-0-9.e]+)', line))
            other = re.search(r'other:(.*?)(?:\s{2}mask:|\s*$)', line)
            textured = bool(other and re.search(r'(^|,)rough(\(|,| |$)', other.group(1)))
            cabin.setdefault(m.group(1), (shade.group(1), float(mults.get('rough', 1)),
                                          float(mults.get('metal', 1)), float(mults.get('spec', 1)), textured))

    queries = sorted(set([0.05, 0.1, 0.2, 0.4, 0.55, 0.85, 1.0] + [v[1] for v in cabin.values() if 0 <= v[1] <= 1]))
    lines = run(tools, queries)
    authored = [int(l.split()[1]) for l in lines if l.startswith('A ')]
    curve = {round(float(l.split()[1]), 4): (float(l.split()[2]), float(l.split()[3]))
             for l in lines if l.startswith('C ')}
    normals = [l.split()[1:] for l in lines if l.startswith('N ')]

    print('the curve runs through the Kunos medians the class rows were measured from')
    for r, exp_want, spec_want, what in ((0.2, 80, None, 'steel / Kunos metal 80'),
                                         (0.4, 40, 0.20, 'plastic / Kunos 40, 0.20'),
                                         (0.85, 20, 0.15, 'leather / Kunos 20, 0.15'),
                                         (1.0, 15, 0.08, 'fabric / Kunos 15, 0.08')):
        e, s = curve[r]
        ok = abs(e - exp_want) <= 1.5 and (spec_want is None or abs(s - spec_want) < 0.005)
        check(ok, 'roughness %.2f -> exponent %4.1f, specular %.2f   (%s)' % (r, e, s, what))
    e, s = curve[0.05]
    check(s == 0.30 and e > 200, 'and anything glossier than 0.1 takes the default row\'s 0.30, sharp (%.0f)' % e)

    print()
    print('what Automation hands over that is NOT a roughness')
    for (label, r, m, s, t, want), got in zip(AUTHORED, authored):
        check(bool(got) == want, '%-40s -> %s' % (label, 'used' if got else 'left to its class'))

    print()
    print('normal map strength - the tilt shortened, the vector kept whole')
    for x, y, z, strength, r, g, b, a in normals:
        x, y, z, strength = float(x), float(y), float(z), float(strength)
        out = [int(r) / 127.5 - 1, int(g) / 127.5 - 1, int(b) / 127.5 - 1]
        length = sum(v * v for v in out) ** 0.5
        tilt_in = (x * x + y * y) ** 0.5
        tilt_out = (out[0] ** 2 + out[1] ** 2) ** 0.5
        want = strength * tilt_in / ((strength * tilt_in) ** 2 + z * z) ** 0.5
        check(abs(length - 1) < 0.02 and abs(tilt_out - want) < 0.02 and int(a) == 255,
              'tilt %.2f at strength %.1f -> %.2f (wanted %.2f), length %.3f'
              % (tilt_in, strength, tilt_out, want, length))

    print()
    print('maps read by the channel Automation names')
    mapped = {l.split()[1]: [float(v) for v in l.split()[2:]] for l in lines if l.startswith('M ')}
    occl = {l.split()[1]: [int(v) for v in l.split()[2:]] for l in lines if l.startswith('O ')}
    check(abs(mapped['single'][0] - 128 / 255.0) < 1e-3,
          'a single-channel map asked for by A (the SDK default) reads its value, %.3f - not the 1.0 of its alpha'
          % mapped['single'][0])
    check([round(v * 255) for v in mapped['packed']] == [50, 200, 100, 10],
          'a packed map gives each channel by name: R %d, G %d, B %d, A %d'
          % tuple(round(v * 255) for v in mapped['packed']))
    check(occl['pair'] == [128, 255, 255, 255],
          'occlusion at half depth: fully occluded white comes out 128, unoccluded stays 255, alpha untouched (%s)'
          % occl['pair'])
    want = round(255 * (1 - 0.5 * (1 - 128 / 255.0)))
    check(occl['resample'][0] == occl['resample'][1] and abs(occl['resample'][0] - want) <= 1,
          'and a map of another size is sampled by position across the whole colour (%d, wanted %d)'
          % (occl['resample'][0], want))

    print()
    print('wired in')
    manager = io.open(MANAGER, encoding='utf-8-sig').read()
    writer = io.open(WRITER, encoding='utf-8-sig').read()
    check('entry.autoRough = rough.Multiplier;' in manager
          and 'entry.roughTextured = rough.GetTextureFinal() != nullptr;' in manager
          and 'entry.normalStrength = material->GetNormalMapData().Multiplier;' in manager,
          'the capture keeps the roughness, whether it is textured, and the normal strength')
    check('entry.normalStrength <= 0.001f' in manager and 'entry.normalTexture = nullptr;' in manager,
          'a normal map Automation switched off (strength 0) is not written at all')
    apply_at = writer.index('AuthoredRoughness(rough, metal, m.autoSpec, m.roughTextured && !roughFromMap)')
    check(writer.index('ShadeValuesFor(shadeClass, shade);') < apply_at < writer.index('const float solidValues[5]'),
          'it overrides the class row right after it is read, before anything writes it out')
    check('!glass && !m.tyre && !m.brakeDisc && !IsTellTaleMaterial(m.name)' in writer,
          'and leaves glass, tyres, discs and the warning lamps to their own handling')
    check('entry.roughTexture = rough.GetTextureFinal();' in manager
          and 'entry.roughChannel = (int)rough.MaskChannel;' in manager
          and 'entry.metalChannel = (int)metal.MaskChannel;' in manager
          and 'entry.aoChannel = (int)ao.MaskChannel;' in manager,
          'the roughness, metallic and occlusion maps are kept, each with its channel')
    check('rough = mean * m.autoRough;' in writer and 'metal = mean * m.autoMetal;' in writer
          and 'm.roughTextured && !roughFromMap' in writer,
          "a mapped roughness or metalness is the map's average times its scalar, and is then used")
    bake = writer.index('BakeAmbientOcclusion(diffuse, diffuseWidth, diffuseHeight')
    check(writer.index('const float keep = lerp > 1.0f') < bake
          < writer.index('Does the alpha carry a shape, or is the map simply opaque?'),
          'occlusion is baked after the grain and the lerp, into the colour that ships')
    check('0.5f * model.materials[i].aoMultiplier' in writer
          and writer.index('diffuseTinted = true;', bake) - bake < 400,
          "at half depth times the map's multiplier, and the pixels are re-encoded, not passed through")
    check('fullStrength && BuildDdsPassthrough(normals[i]' in writer
          and 'fabsf(model.materials[j].normalStrength - model.materials[i].normalStrength) < 1e-4f' in writer,
          'a weakened normal map is decoded rather than passed through, and not shared with a stronger one')

    print()
    print('what it does to the cabin, in the newest reports (%d of them)' % len(reports))
    rows = class_rows()
    moved = 0
    for name in sorted(cabin, key=lambda n: (cabin[n][0], n)):
        shade, r, m, s, t = cabin[name]
        row = rows.get(shade)
        if row is None:
            continue
        idx = [a[0] for a in AUTHORED]
        used = (not t and 0 <= r <= 1 and not (r == 1 and m == 1 and s == 1) and not (r <= 0 and m < 0.99))
        if t:
            print('     %-30s %-8s x%-5s roughness from its MAP, read at export - see the report line' % (name[:30], shade, r))
            continue
        if not used:
            print('     %-30s %-8s r%-5s left at its class   spec %.2f exp %.0f' % (name[:30], shade, r, row[2], row[3]))
            continue
        e, sp = curve.get(round(r, 4), (None, None))
        if e is None:
            continue
        spec_after = row[2] if m >= 0.5 else sp
        print('     %-30s %-8s r%-5s spec %.2f -> %.2f   exp %3.0f -> %3.0f' % (name[:30], shade, r, row[2], spec_after, row[3], e))
        moved += 1
    check(moved > 0 or not reports, '%d cabin materials now take their surface from Automation' % moved)

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
