"""Check what Automation's export SDK offers against what the exporter actually reads.

    python test_sdk.py

WHY. Reported 2026-09-22: modded materials with special properties - some of them glow - come
through to BeamNG and not to us, "suggesting we're not reading something from unreal".

Nothing is missing on Automation's side. Both exporters speak the same interface: the BeamNG dll
installed beside ours (`AutomationCarExBNGx64.dll`) reports interface version 29 and so does this
one, and `Include/AuCarExport.h` is that interface. The glow arrives as `GetEmmissiveTint()`, the
exporter has been reading it into the material since the report was written, and then never did
anything with it. Of 2618 materials across the 27 exported cars exactly one - a modded `WhiteLED`
at FFFFFF - carries one, which is why it took modded parts to notice.

So this test does two things: it holds the emissive path together, and it LISTS every getter the
SDK offers that the exporter never calls. That list is written down here, so the day Automation
ships a new field this test fails and says what arrived.
"""
import ctypes
import glob
import io
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

ROOT = os.path.join(HERE, os.pardir, 'acExporter')
HEADER = os.path.join(ROOT, 'Include', 'AuCarExport.h')
WRITER = os.path.join(ROOT, 'acExporter', 'Kn5Writer.cpp')
MANAGER = os.path.join(ROOT, 'acExporter', 'ExportManager.cpp')
PLUGINS = ('C:/Program Files (x86)/Steam/steamapps/common/Automation/UE427/AutomationGame/'
           'Content/ExportPlugins')

#: Everything the SDK offers that nothing here calls, and why that is all right. A getter leaving
#: this list means the exporter started reading it; a getter ARRIVING in it means Automation added
#: something - go and look at what it is.
UNREAD = {
    'GetAlphaBlendEnabled': 'the tint\'s own alpha decides transparency, and it agrees',
    'GetBodyPaintIndex': 'IsMainBodyMaterial answers the same question',
    'GetBodyShape': 'the body is identified by its meshes, not by its name',
    'GetDetailMapUVScale': "Automation's own detail map is not used; ours is generated",
    'GetDoNotUseBlockCompression': 'every texture is re-encoded here anyway',
    'GetHeightOffset': 'the full transform is read instead',
    'GetRotationEulerDegrees': 'the full transform is read instead',
    'GetScale': 'the full transform is read instead',
    'IsSRGB': 'textures are passed through in the format they arrive in',
    'IsUniqueTexture': 'textures are deduplicated by their encoded bytes, which is stronger',
}


def main():
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    print('the interface both exporters speak')

    versions = {}
    for name in ('AutomationCarExBNGx64.dll', 'acExporter_x64.dll'):
        path = os.path.join(PLUGINS, name)
        if not os.path.exists(path):
            continue
        try:
            dll = ctypes.CDLL(path, winmode=8)
            fn = dll.AuCarExpDLLInterface
            fn.restype = ctypes.c_longlong
            versions[name] = fn()
        except Exception as problem:                              # noqa: BLE001
            print('     %s could not be asked: %s' % (name, str(problem)[:60]))

    ours = re.search(r'#define AUCAREXPORT_DLL_INTERFACE_VERSION (\d+)',
                     io.open(os.path.join(ROOT, 'Include', 'AuCarExportDLL.h'),
                             encoding='utf-8', errors='replace').read())
    ours = int(ours.group(1))
    print('     the header says %d, the installed plugins say %s' % (ours, versions or 'nothing'))

    if 'AutomationCarExBNGx64.dll' in versions:
        check(versions['AutomationCarExBNGx64.dll'] == ours,
              "BeamNG's own exporter is on the same interface, so it is handed no more than we are")
    else:
        print('  (the BeamNG exporter is not installed here)')

    print()
    print('what the SDK offers that nothing reads')

    hdr = io.open(HEADER, encoding='utf-8', errors='replace').read()
    getters = set(re.findall(r'inline [\w:&<>\* ]+?([A-Z]\w+)\s*\(\s*\)\s*const', hdr))

    src = ''
    for path in glob.glob(os.path.join(ROOT, 'acExporter', '*.cpp')) \
            + glob.glob(os.path.join(ROOT, 'acExporter', '*.h')):
        src += io.open(path, encoding='utf-8', errors='replace').read()

    unread = sorted(g for g in getters if g + '(' not in src)

    for name in unread:
        print('     %-32s %s' % (name, UNREAD.get(name, '*** NEW - nobody has looked at this ***')))

    check(set(unread) == set(UNREAD),
          '%d of %d getters go unread, and every one of them is a known and reasoned omission'
          % (len(unread), len(getters)))
    check('GetEmmissiveTint(' in src,
          "the emissive tint IS read - it was never the missing half")
    check('GetClearCoatRoughness(' in src,
          "and so is the clear coat roughness, which is a paint's own gloss straight off the "
          'material rather than matched to it by colour')

    print()
    print('and what happens to a material that glows')

    w = io.open(WRITER, encoding='utf-8-sig').read()
    block = w[w.index('float emissive3[3]'):]
    block = block[:block.index('for (int p = 0; p < propertyCount; p++)')]

    level = float(re.search(r'const float level = ([0-9.]+)f;', block).group(1))
    check('(model.materials[i].emissiveTint & 0xFFFFFFu) != 0u' in block,
          "Automation's emissive tint decides, rather than the material's name")
    check('emissive3[0] = (float)((tint >> 16) & 0xFF) / 255.0f * level * strength;' in block,
          'and it glows in its own colour, channel by channel')
    check('GetEmmissiveMultiplier' in io.open(MANAGER, encoding='utf-8-sig').read()
          and 'emissiveMultiplier > 0.0f' in block and ': 8.0f;' in block,
          "at Automation's own strength (SDK 32): zero is off, clamped at 8x")
    check('colourSlot && pad >= 2 && pad <= 4 ? emissive3[pad - 2]' in w,
          'written into the vec3 slot, which is the only one AC reads a colour from')
    check('tellTale' in block and '0.06f' in block,
          'the warning lamps keep their own unlit level, which the display script drives')

    print('     ours is %.1f' % level)

    #: Kunos' own, so the level is theirs rather than a guess
    try:
        import matdump
    except ImportError:
        matdump = None

    peaks = []
    cars = sorted(glob.glob('D:/SteamLibrary/steamapps/common/assettocorsa/content/cars/ks_*'))

    if matdump is not None and cars:
        for car in cars:
            kn5s = [k for k in glob.glob(car + '/*.kn5') if 'lod' not in os.path.basename(k).lower()]
            if not kn5s:
                continue
            try:
                found = matdump.emissives(max(kn5s, key=os.path.getsize))
            except Exception:                                     # noqa: BLE001
                continue
            for _name, values in found:
                peak = max(values)
                #: the forties and up are rev-limiter LEDs and burning decals, not a lit material
                if 0.001 < peak < 20.0:
                    peaks.append(peak)

    if not peaks:
        print('  (no Assetto Corsa install here, so Kunos could not be asked)')
    else:
        peaks.sort()
        median = peaks[len(peaks) // 2]
        print("     Kunos' %d glowing materials: median peak %.1f, quartiles %.1f and %.1f"
              % (len(peaks), median, peaks[len(peaks) // 4], peaks[3 * len(peaks) // 4]))
        check(abs(level - median) <= 1.5,
              'ours is within 1.5 of their median, so an unknown modded material is lit the way '
              'they light one rather than the way a rev-limiter LED is')

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
