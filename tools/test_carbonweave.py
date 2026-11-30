"""Check the drawn carbon weave against Kunos' own: as dark, as peaked, whatever Automation's tint.

    python test_carbonweave.py          # also writes carbonweave.png: ours beside Kunos'

WHY. Reported 2026-09-21 with a shot of a steering wheel: standard carbon "can still look quite
unnatural" - a light grey basket weave. The twill was drawn at the brightness of Automation's
tint, 464648 or 6C6C70, which Automation renders near black through its clear coat. Measured
against Kunos' MAT_Carbon.dds it was two to three and a half times too bright, and too even.

This lifts BuildCarbonWeave out of Kn5Writer.cpp verbatim, compiles it (tools/iconpreview.py finds
the compiler), draws the weave at both of Automation's carbon tints, and holds the result to Kunos'
weave decoded from the installed abarth:

  * the median brightness near Kunos' own;
  * the crowns standing out the way Kunos' do - p90 well above the median, not a flat bundle;
  * the SAME brightness at either tint, since the tint now decides only the hue;
  * and, for the carbon paint's detail map, a specular alpha peaked like Kunos'.
"""
import os
import struct
import subprocess
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import iconpreview                                                # noqa: E402

SRC = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Kn5Writer.cpp')
WORK = os.path.join(HERE, 'iconpreview_build')
ABARTH = ('D:/SteamLibrary/steamapps/common/assettocorsa/content/cars/ks_abarth500_assetto_corse/'
          'abarth500_assetto_corse.kn5')

TINTS = [('464648', 0x46, 0x46, 0x48, 0), ('6C6C70', 0x6C, 0x6C, 0x70, 0),
         ('363636 as a paint detail', 0x36, 0x36, 0x36, 1)]


def weave_code():
    src = open(SRC, encoding='utf-8-sig').read()
    start = src.index('\tstatic const float WEAVE_MEDIAN')
    end = src.index('\n\t}\n', src.index('void BuildCarbonWeave(')) + 4
    return src[start:end]


def draw(tools):
    if not os.path.isdir(WORK):
        os.makedirs(WORK)
    calls = '\n'.join('    { std::vector<unsigned char> px; BuildCarbonWeave(px, 256, %d, %d, %d, %s); '
                      'fwrite(px.data(), 1, px.size(), f); }' % (r, g, b, 'true' if spec else 'false')
                      for _n, r, g, b, spec in TINTS)
    harness = '''#include <cmath>
#include <cstdio>
#include <vector>

namespace {
%s
}

int main()
{
    FILE* f = fopen("weave.bin", "wb");
    if (f == NULL) return 1;
%s
    fclose(f);
    return 0;
}
''' % (weave_code(), calls)
    open(os.path.join(WORK, 'weave.cpp'), 'w', encoding='utf-8').write(harness)
    env = dict(os.environ)
    env['INCLUDE'] = tools['include']
    env['LIB'] = tools['lib']
    env['PATH'] = tools['bin'] + os.pathsep + env.get('PATH', '')
    built = subprocess.run([tools['cl'], '/nologo', '/EHsc', '/O2', '/Fe:weave.exe', 'weave.cpp'],
                           cwd=WORK, env=env, capture_output=True, text=True)
    if built.returncode != 0:
        print(built.stdout[-2000:])
        raise SystemExit('the weave code did not compile')
    subprocess.run([os.path.join(WORK, 'weave.exe')], cwd=WORK, check=True)
    data = open(os.path.join(WORK, 'weave.bin'), 'rb').read()
    size = 256 * 256 * 4
    return [data[k * size:(k + 1) * size] for k in range(len(TINTS))]


def kunos_weave():
    """MAT_Carbon.dds out of the abarth, decoded to RGBA."""
    if not os.path.exists(ABARTH):
        return None
    d = open(ABARTH, 'rb').read()
    o = [6]

    def i32():
        v = struct.unpack_from('<i', d, o[0])[0]
        o[0] = o[0] + 4
        return v

    def st():
        n = i32()
        v = d[o[0]:o[0] + n].decode('utf-8', 'replace')
        o[0] = o[0] + n
        return v

    ver = i32()
    if ver > 5:
        i32()
    for _ in range(i32()):
        i32()
        name = st()
        size = i32()
        blob = d[o[0]:o[0] + size]
        o[0] = o[0] + size
        if name == 'MAT_Carbon.dds':
            return decode(blob)
    return None


def decode(blob):
    h, w = struct.unpack_from('<II', blob, 12)
    four = blob[84:88]
    px = bytearray(w * h * 4)
    if four not in (b'DXT1', b'DXT5'):
        return w, h, blob[128:128 + w * h * 4]
    step = 8 if four == b'DXT1' else 16
    off = 128
    for by in range(h // 4):
        for bx in range(w // 4):
            alpha = [255] * 16
            base = off
            if four == b'DXT5':
                a0, a1 = blob[off], blob[off + 1]
                bits = int.from_bytes(blob[off + 2:off + 8], 'little')
                table = [a0, a1] + ([((6 - i) * a0 + (i + 1) * a1) // 7 for i in range(6)] if a0 > a1
                                    else [((4 - i) * a0 + (i + 1) * a1) // 5 for i in range(4)] + [0, 255])
                alpha = [table[(bits >> (3 * i)) & 7] for i in range(16)]
                base = off + 8
            c0, c1 = struct.unpack_from('<HH', blob, base)
            idx = struct.unpack_from('<I', blob, base + 4)[0]

            def rgb(c):
                return (((c >> 11) & 31) * 255 // 31, ((c >> 5) & 63) * 255 // 63, (c & 31) * 255 // 31)
            p0, p1 = rgb(c0), rgb(c1)
            if c0 > c1 or four != b'DXT1':
                pal = [p0, p1, tuple((2 * p0[k] + p1[k]) // 3 for k in range(3)),
                       tuple((p0[k] + 2 * p1[k]) // 3 for k in range(3))]
            else:
                pal = [p0, p1, tuple((p0[k] + p1[k]) // 2 for k in range(3)), (0, 0, 0)]
            for i in range(16):
                c = pal[(idx >> (2 * i)) & 3]
                at = ((by * 4 + i // 4) * w + bx * 4 + i % 4) * 4
                px[at:at + 4] = bytes((c[0], c[1], c[2], alpha[i]))
            off += step
    return w, h, bytes(px)


def stats(px, bgr=False):
    lum, alpha = [], []
    for i in range(0, len(px), 4 * 3):
        r, g, b = (px[i + 2], px[i + 1], px[i]) if bgr else (px[i], px[i + 1], px[i + 2])
        lum.append(0.2126 * r + 0.7152 * g + 0.0722 * b)
        alpha.append(px[i + 3])
    lum.sort()
    alpha.sort()
    n = len(lum)
    return [lum[n // 10], lum[n // 2], lum[9 * n // 10]], [alpha[n // 10], alpha[n // 2], alpha[9 * n // 10]]


def main():
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    tools = iconpreview.find_tools()
    if tools is None:
        print('  (no MSVC compiler here, so the weave could not be drawn)')
        return 0

    ours = draw(tools)
    kunos = kunos_weave()
    target = [14.0, 20.0, 45.0]
    if kunos is not None:
        target, kalpha = stats(kunos[2])
        print("Kunos' MAT_Carbon.dds, from the abarth: luminance %.0f / %.0f / %.0f, specular alpha "
              "median %d, p90 %d" % (target[0], target[1], target[2], kalpha[1], kalpha[2]))
    else:
        print("  (the abarth is not installed; using Kunos' figures as measured: 14 / 20 / 45)")

    medians = []
    for (name, _r, _g, _b, spec), px in zip(TINTS, ours):
        lum, alpha = stats(px)
        medians.append(lum[1])
        print('     ours at %-24s luminance %.0f / %.0f / %.0f%s'
              % (name, lum[0], lum[1], lum[2],
                 ('   specular alpha median %d, p90 %d' % (alpha[1], alpha[2])) if spec else ''))
        if spec:
            check(alpha[2] >= 4 * max(alpha[1], 1),
                  "the carbon paint's specular alpha is peaked on the crowns, as Kunos' is")

    check(all(abs(m - target[1]) <= 0.35 * target[1] for m in medians),
          "the median brightness is within a third of Kunos' at every tint")
    check(max(medians) - min(medians) <= 3, 'and the same whichever tint Automation sent')

    lum, _alpha = stats(ours[0])
    check(lum[2] / max(lum[1], 1) >= 1.7,
          'the crowns stand out: p90 is %.1f times the median (Kunos %.1f)'
          % (lum[2] / max(lum[1], 1), target[2] / max(target[1], 1)))

    #: the picture, for eyes: ours at the usual tint beside Kunos', each tiled twice, at 2x
    if kunos is not None:
        kw, kh, kpx = kunos
        tile = 256
        width, height = tile * 2 * 2 + 24, tile * 2
        img = bytearray([30] * (width * height * 3))
        for y in range(height):
            for x in range(tile * 2):
                a = ((y // 2) % tile * 256 + (x // 2) % tile) * 4
                for c in range(3):
                    img[(y * width + x) * 3 + c] = ours[0][a + c]
                ky, kx = (y // 2) % kh, (x // 2) % kw
                b = (ky * kw + kx) * 4
                for c in range(3):
                    img[(y * width + tile * 2 + 24 + x) * 3 + c] = kpx[b + c]
        rows = b''.join(b'\x00' + bytes(img[y * width * 3:(y + 1) * width * 3]) for y in range(height))

        def chunk(t, body):
            return struct.pack('>I', len(body)) + t + body + struct.pack('>I', zlib.crc32(t + body) & 0xffffffff)
        open(os.path.join(HERE, 'carbonweave.png'), 'wb').write(
            b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress(rows, 6)) + chunk(b'IEND', b''))
        print('     carbonweave.png: ours, left; Kunos, right')

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
