"""The DXT5 encoder in Kn5Writer.cpp, compiled on its own and checked by decoding what it writes.

    python tools/test_bc3.py

Rebuilt textures used to ship as raw RGBA. Since 2026-12-01 the big ones go through BuildDdsBc3,
a quarter of the size. This lifts that function and the helpers it needs straight out of the
source, compiles them with MSVC into a small exe, encodes test images and real textures from the
exports, decodes the DDS here, and checks:

  - a flat colour (every texel of a tinted plain image) comes back within 4 per channel - the
    flat writer's exact 565 fit, so dark plastic does not turn green;
  - an alpha that is only 0 or 255 comes back exactly, so a cutout cuts where it did;
  - a 4x4-unaligned size encodes and decodes;
  - photographic content - gradients, noise, real decals from the exports - stays above a
    PSNR floor, so a badge or a stripe is not visibly blocked.

Skips (and passes) when Visual Studio's compiler is not installed.
"""
import glob
import math
import os
import random
import re
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCE = os.path.join(ROOT, 'acExporter', 'acExporter', 'Kn5Writer.cpp')
VCVARS = glob.glob(r'C:\Program Files*\Microsoft Visual Studio\*\*\VC\Auxiliary\Build\vcvars64.bat')

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

NEEDED = ['void AppendU32', 'void BuildDdsHeader', 'bool BuildDdsUncompressed', 'void FitFlatColour565',
          'void Expand565', 'unsigned short Quantise565', 'int AssignColourIndices', 'bool BuildDdsBc3(']

DRIVER = r'''
#include <vector>
#include <cmath>
#include <cstdio>
#include <cstring>
namespace {
%s
}
int main(int argc, char** argv) {
    FILE* f = fopen(argv[1], "rb");
    unsigned int w = 0, h = 0;
    fread(&w, 4, 1, f); fread(&h, 4, 1, f);
    std::vector<unsigned char> rgba((size_t)w * h * 4);
    fread(rgba.data(), 1, rgba.size(), f);
    fclose(f);
    std::vector<unsigned char> dds;
    if (!BuildDdsBc3(dds, rgba, w, h)) return 2;
    f = fopen(argv[2], "wb");
    fwrite(dds.data(), 1, dds.size(), f);
    fclose(f);
    return 0;
}
'''


def extract(src, signature):
    start = src.find(signature)
    if start < 0:
        raise SystemExit('FAIL: %s not found in Kn5Writer.cpp' % signature)
    # back up to the start of the line, then over the return type on it
    line = src.rfind('\n', 0, start) + 1
    brace = src.find('{', start)
    depth = 0
    for i in range(brace, len(src)):
        if src[i] == '{':
            depth += 1
        elif src[i] == '}':
            depth -= 1
            if depth == 0:
                return src[line:i + 1]
    raise SystemExit('FAIL: unbalanced braces after %s' % signature)


def build(work):
    src = open(SOURCE, encoding='utf-8-sig').read()
    body = '\n\n'.join(extract(src, s) for s in NEEDED)
    # the flat writer's default argument is not needed here; nothing else in the lifted code has one
    cpp = os.path.join(work, 'bc3.cpp')
    open(cpp, 'w', encoding='utf-8').write(DRIVER % body)
    exe = os.path.join(work, 'bc3.exe')
    cmd = 'call "%s" >nul 2>&1 && cl /nologo /O2 /EHsc /Fe"%s" /Fo"%s\\\\" "%s" >"%s\\cl.log" 2>&1' % (
        VCVARS[0], exe, work, cpp, work)
    subprocess.run(cmd, shell=True, cwd=work)
    if not os.path.isfile(exe):
        raise SystemExit('FAIL: the encoder did not compile:\n' + open(os.path.join(work, 'cl.log'), errors='replace').read()[-3000:])
    return exe


def expand565(c):
    r, g, b = (c >> 11) & 31, (c >> 5) & 63, c & 31
    return [(r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)]


def decode_bc3(dds):
    assert dds[:4] == b'DDS ' and dds[84:88] == b'DXT5', 'not a DXT5 dds'
    h, w = struct.unpack_from('<II', dds, 12)
    out = bytearray(w * h * 4)
    o = 128
    for by in range((h + 3) // 4):
        for bx in range((w + 3) // 4):
            a0, a1 = dds[o], dds[o + 1]
            abits = int.from_bytes(dds[o + 2:o + 8], 'little')
            if a0 > a1:
                lv = [a0, a1] + [((7 - k) * a0 + k * a1) // 7 for k in range(1, 7)]
            else:
                lv = [a0, a1] + [((5 - k) * a0 + k * a1) // 5 for k in range(1, 5)] + [0, 255]
            c0, c1 = struct.unpack_from('<HH', dds, o + 8)
            cbits = struct.unpack_from('<I', dds, o + 12)[0]
            p0, p1 = expand565(c0), expand565(c1)
            pal = [p0, p1, [(2 * a + b) // 3 for a, b in zip(p0, p1)], [(a + 2 * b) // 3 for a, b in zip(p0, p1)]]
            for t in range(16):
                x, y = bx * 4 + t % 4, by * 4 + t // 4
                if x < w and y < h:
                    q = (y * w + x) * 4
                    out[q:q + 3] = bytes(pal[(cbits >> (2 * t)) & 3])
                    out[q + 3] = lv[(abits >> (3 * t)) & 7]
            o += 16
    return w, h, bytes(out)


def encode(exe, work, w, h, rgba):
    raw = os.path.join(work, 'in.raw')
    dds = os.path.join(work, 'out.dds')
    with open(raw, 'wb') as f:
        f.write(struct.pack('<II', w, h) + bytes(rgba))
    if subprocess.run([exe, raw, dds]).returncode != 0:
        raise SystemExit('FAIL: encoder returned an error for %dx%d' % (w, h))
    data = open(dds, 'rb').read()
    expected = 128 + ((w + 3) // 4) * ((h + 3) // 4) * 16
    assert len(data) == expected, 'size %d, expected %d' % (len(data), expected)
    return decode_bc3(data)


def psnr(a, b, only_opaque=True):
    se = n = 0
    for i in range(0, len(a), 4):
        if only_opaque and a[i + 3] < 128:
            continue
        for c in range(3):
            se += (a[i + c] - b[i + c]) ** 2
        n += 3
    if n == 0 or se == 0:
        return 99.0
    return 10 * math.log10(255 * 255 / (se / n))


def kn5_rgba_textures(path, limit):
    """Raw RGBA textures out of a kn5 written before the change - real decals and image paints."""
    d = open(path, 'rb').read()
    o = 6
    ver = struct.unpack_from('<i', d, o)[0]; o += 4
    if ver > 5:
        o += 4
    n = struct.unpack_from('<i', d, o)[0]; o += 4
    found = []
    for _ in range(n):
        o += 4
        l = struct.unpack_from('<i', d, o)[0]; o += 4
        name = d[o:o + l].decode('latin1'); o += l
        s = struct.unpack_from('<i', d, o)[0]; o += 4
        dds = d[o:o + s]; o += s
        h, w = struct.unpack_from('<II', dds, 12)
        flags = struct.unpack_from('<I', dds, 80)[0]
        bits = struct.unpack_from('<I', dds, 88)[0]
        if not flags & 4 and bits == 32 and 64 <= w <= 1024 and 64 <= h <= 1024 and len(dds) >= 128 + w * h * 4:
            bgra = dds[128:128 + w * h * 4]
            rgba = bytearray(bgra)
            rgba[0::4], rgba[2::4] = bgra[2::4], bgra[0::4]
            found.append((name, w, h, bytes(rgba)))
            if len(found) >= limit:
                break
    return found


def main():
    if not VCVARS:
        print('test_bc3: SKIPPED - no Visual Studio compiler here')
        return 0
    fails = []
    work = tempfile.mkdtemp(prefix='bc3-')
    exe = build(work)
    rnd = random.Random(7)

    # 1. flat colours, including the dark plastic that once turned green, behind a cutout mask
    for colour in [(13, 13, 13), (2, 101, 189), (255, 198, 0), (128, 128, 128), (255, 255, 255), (0, 0, 0)]:
        w, h = 64, 32
        rgba = bytearray()
        for y in range(h):
            for x in range(w):
                rgba += bytes(colour) + bytes([255 if (x // 7 + y // 5) % 3 else 0])
        _, _, back = encode(exe, work, w, h, rgba)
        worst = max(abs(back[i + c] - rgba[i + c]) for i in range(0, len(rgba), 4) for c in range(3) if rgba[i + 3] >= 128)
        if worst > 4:
            fails.append('flat %s comes back up to %d off' % (colour, worst))
        if any(back[i + 3] != rgba[i + 3] for i in range(0, len(rgba), 4)):
            fails.append('flat %s: a 0/255 cutout alpha did not come back exactly' % (colour,))

    # 2. an unaligned size with a gradient and noise
    w, h = 37, 23
    rgba = bytearray()
    for y in range(h):
        for x in range(w):
            rgba += bytes([x * 6 % 256, y * 10 % 256, (x * y) % 256, rnd.choice([0, 255])])
    _, _, back = encode(exe, work, w, h, rgba)
    p = psnr(rgba, back)
    if p < 24:
        fails.append('unaligned gradient+noise PSNR %.1f dB, want >= 24' % p)
    if any(back[i + 3] != rgba[i + 3] for i in range(0, len(rgba), 4)):
        fails.append('unaligned: 0/255 alpha not exact')

    # 3. a smooth gradient - what a painted stripe or a badge's shading looks like
    w, h = 128, 128
    rgba = bytearray()
    for y in range(h):
        for x in range(w):
            rgba += bytes([x * 2, y * 2, 255 - x, 255])
    _, _, back = encode(exe, work, w, h, rgba)
    p = psnr(rgba, back)
    if p < 36:
        fails.append('smooth gradient PSNR %.1f dB, want >= 36' % p)

    # 4. real raw-RGBA textures from the exports, written before this change
    try:
        from localpaths import EXPORTS
        roots = EXPORTS if isinstance(EXPORTS, (list, tuple)) else [EXPORTS]
    except Exception:
        roots = []
    real = []
    for root in roots:
        for kn5 in sorted(glob.glob(os.path.join(root, '*', 'model.kn5')))[:6]:
            for name, w, h, rgba in kn5_rgba_textures(kn5, 3):
                real.append((os.path.basename(os.path.dirname(kn5))[:28] + ' ' + name, w, h, rgba))
    worst = None
    for name, w, h, rgba in real[:12]:
        _, _, back = encode(exe, work, w, h, rgba)
        p = psnr(rgba, back)
        if worst is None or p < worst[0]:
            worst = (p, name)
        if p < 30:
            fails.append('%s (%dx%d): PSNR %.1f dB, want >= 30' % (name, w, h, p))
    if real:
        print('  %d real textures, worst PSNR %.1f dB (%s)' % (min(len(real), 12), worst[0], worst[1]))
    else:
        print('  no exports here - real-texture check skipped')

    for f in fails:
        print('FAIL ' + f)
    print('test_bc3: %s' % ('FAILED' if fails else 'OK'))
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
