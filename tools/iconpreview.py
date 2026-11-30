"""Draw the dash warning lamp symbols the way the exporter draws them, as a PNG you can look at.

    python iconpreview.py                 # writes icons.png beside this file
    python iconpreview.py somewhere.png

WHY. Automation ships NO artwork for a dash warning lamp - a 2x2 black texture and no other map -
so the exporter draws the symbols itself, in Kn5Writer.cpp. Artwork you cannot see is artwork you
cannot fix, and the feature had already shipped three times without working (black boxes, white
boxes, and then CSP printing the word "ATTENTION" across the panel), each round costing the user a
re-export and a look in game.

So this lifts the drawing code OUT OF Kn5Writer.cpp verbatim, compiles it with a small main of its
own, and turns what it draws into a picture. Nothing is reimplemented here: if the picture is
right, the car is right, because it is the same code that runs in the exporter.

Needs the MSVC compiler that builds the DLL. It is found rather than configured - any Visual Studio
or Build Tools install with a Windows SDK beside it will do.
"""
import glob
import os
import struct
import subprocess
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Kn5Writer.cpp')
WORK = os.path.join(HERE, 'iconpreview_build')

#: 96 px is about what a lamp gets on a real dash panel, so this is the size to judge it at
CELL = 96

#: Every symbol the writer knows how to draw, in the order they are shown
SYMBOLS = ['arrowL', 'arrowR', 'hazard', 'mainbeam', 'dippedbeam', 'fuel',
           'brake', 'ESC', 'ABS', 'battery', 'oil', 'engine']


def find_tools():
    """The MSVC compiler and the include/lib paths it needs, or None."""
    roots = []
    for base in (os.environ.get('ProgramFiles', 'C:/Program Files'),
                 os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)')):
        roots += glob.glob(os.path.join(base, 'Microsoft Visual Studio', '*', '*', 'VC',
                                        'Tools', 'MSVC', '*'))

    roots = sorted(set(roots))

    if not roots:
        return None

    vc = roots[-1]                                                #: the newest that is installed
    cl = os.path.join(vc, 'bin', 'Hostx64', 'x64', 'cl.exe')

    if not os.path.exists(cl):
        return None

    sdks = []
    for base in (os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)'),
                 os.environ.get('ProgramFiles', 'C:/Program Files')):
        sdks += glob.glob(os.path.join(base, 'Windows Kits', '10', 'Include', '*'))

    sdks = sorted(set(s for s in sdks if os.path.isdir(os.path.join(s, 'ucrt'))))

    if not sdks:
        return None

    sdk = sdks[-1]
    kit = os.path.dirname(os.path.dirname(sdk))
    version = os.path.basename(sdk)

    return {
        'cl': cl,
        'include': ';'.join([os.path.join(vc, 'include'),
                             os.path.join(sdk, 'ucrt'),
                             os.path.join(sdk, 'shared'),
                             os.path.join(sdk, 'um')]),
        'lib': ';'.join([os.path.join(vc, 'lib', 'x64'),
                         os.path.join(kit, 'Lib', version, 'ucrt', 'x64'),
                         os.path.join(kit, 'Lib', version, 'um', 'x64')]),
        'bin': os.path.join(vc, 'bin', 'Hostx64', 'x64'),
    }


def drawing_code():
    """The rasteriser and the symbols, straight out of the writer."""
    src = open(SRC, encoding='utf-8-sig').read()

    start = src.index('\tstruct IconArt')
    end = src.index("\t//EVERY LAMP'S SYMBOL, IN ONE SHEET")

    return src[start:end]


def render(tools):
    """Compile the lifted code and return one coverage byte per texel, per symbol."""
    if not os.path.isdir(WORK):
        os.makedirs(WORK)

    harness = '''#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {
%s
}

int main()
{
    const char* names[] = { %s };
    const int count = (int)(sizeof(names) / sizeof(names[0]));
    FILE* f = fopen("icons.bin", "wb");

    if (f == NULL) return 1;

    for (int k = 0; k < count; k++)
    {
        IconArt art(%d);
        DrawTellTaleSymbol(art, names[k]);

        for (unsigned int y = 0; y < art.size; y++)
        {
            for (unsigned int x = 0; x < art.size; x++)
            {
                unsigned char v = (unsigned char)(art.At(x, y) * 255.0f + 0.5f);
                fwrite(&v, 1, 1, f);
            }
        }
    }

    fclose(f);
    return 0;
}
''' % (drawing_code(), ', '.join('"%s"' % s for s in SYMBOLS), CELL)

    open(os.path.join(WORK, 'harness.cpp'), 'w', encoding='utf-8').write(harness)

    env = dict(os.environ)
    env['INCLUDE'] = tools['include']
    env['LIB'] = tools['lib']
    env['PATH'] = tools['bin'] + os.pathsep + env.get('PATH', '')

    built = subprocess.run([tools['cl'], '/nologo', '/EHsc', '/O2',
                            '/Fe:harness.exe', 'harness.cpp'],
                           cwd=WORK, env=env, capture_output=True, text=True)

    if built.returncode != 0:
        print(built.stdout[-3000:])
        raise SystemExit('the drawing code did not compile')

    ran = subprocess.run([os.path.join(WORK, 'harness.exe')], cwd=WORK,
                         capture_output=True, text=True)

    if ran.returncode != 0:
        raise SystemExit('the harness did not run: %s' % ran.stdout)

    return open(os.path.join(WORK, 'icons.bin'), 'rb').read()


def write_png(path, width, height, rgb):
    rows = b''
    for y in range(height):
        rows += b'\x00' + bytes(rgb[y * width * 3:(y + 1) * width * 3])

    def chunk(kind, body):
        return (struct.pack('>I', len(body)) + kind + body
                + struct.pack('>I', zlib.crc32(kind + body) & 0xffffffff))

    open(path, 'wb').write(b'\x89PNG\r\n\x1a\n'
                           + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0))
                           + chunk(b'IDAT', zlib.compress(rows, 6))
                           + chunk(b'IEND', b''))


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, 'icons.png')

    tools = find_tools()

    if tools is None:
        print('no MSVC compiler found - this needs the same toolchain that builds the DLL')
        return 1

    print('compiler: %s' % tools['cl'])

    data = render(tools)

    cols = 6
    rows = (len(SYMBOLS) + cols - 1) // cols
    pad = 8
    width = cols * (CELL + pad * 2)
    height = rows * (CELL + pad * 2)

    #: white on near black, which is how they sit on a dash
    img = bytearray()
    for _ in range(width * height):
        img += bytes((16, 16, 18))

    for k in range(len(SYMBOLS)):
        ox = (k % cols) * (CELL + pad * 2) + pad
        oy = (k // cols) * (CELL + pad * 2) + pad
        base = k * CELL * CELL

        for y in range(CELL):
            for x in range(CELL):
                a = data[base + y * CELL + x] / 255.0
                at = ((oy + y) * width + ox + x) * 3

                for c in range(3):
                    img[at + c] = int(235 * a + img[at + c] * (1 - a))

    write_png(out, width, height, img)

    print('%s  -  %s' % (out, ', '.join(SYMBOLS)))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
