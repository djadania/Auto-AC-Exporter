"""Regenerate an engine-sim .mr for an exported car, from its own API dump.

    python regen_mr.py "Djadania CSR162 - (Djadania) Mars Jemini LX"

Runs the exporter's own Lua rather than reimplementing it, so what lands on disk is exactly
what Automation would write on the next export - and it goes to all three places that matter:
the car's export folder, ESRecorder, and engine-sim. Retyping that stub by hand is how the
family-vs-variant bore mixup survived as long as it did.
"""
import io
import os
import re
import sys

import lupa
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import localpaths  # noqa: E402

#: OneDrive moved it; both spellings, first one that exists
EXPORTS = next((p for p in (os.path.expanduser(r'~\OneDrive\Documents\Assetto Corsa Export'),
                            os.path.expanduser(r'~\Documents\Assetto Corsa Export'))
                if os.path.isdir(p)),
               os.path.expanduser(r'~\Documents\Assetto Corsa Export'))
ESREC = os.path.join(localpaths.ESRECORDER, 'es', 'assets', 'engines')
ESIM = os.path.join(localpaths.ENGINE_SIM, 'assets', 'engines')
LUA = 'acExporter/acExporter/Resources/acExporter.lua'


def dump_value(dump, key, default=None):
    m = re.search(re.escape(key) + r'\s+\[[a-z]+\]\s*(.+)', dump)
    return m.group(1).strip() if m else default


def build(car, slug):
    lua = lupa.LuaRuntime(unpack_returned_tuples=True)
    lua.execute('Files={} Data={} math.pow = math.pow or function(a,b) return a^b end')
    lua.execute(io.open(LUA, encoding='utf-8').read())

    path = os.path.join(EXPORTS, car, 'automation_api_dump.txt')
    dump = io.open(path, encoding='utf-8', errors='ignore').read()
    v = lambda k, d=None: dump_value(dump, k, d)

    stub = '''{ CarInfo={PlatformInfo={Name="%s"},TrimInfo={Name="%s",
     Results={Weight=%s,Capacity=%s},Gearbox={FinalDrive=3.79,GearRatios={2.9,1.8,1.3,1.0}},
     Interior={Name="%s"},
     EngineInfo={PlatformInfo={BlockType={Name="%s"},
       BlockConfig={Cylinders=%s,CylinderBanks=%s},
       Bore=%s,Stroke=%s,Valves={IntakeValves=%s,ExhaustValves=%s}},
      ModelInfo={Bore=%s,Stroke=%s,Name="%s",Compression=%s,RPMLimit=%s,CamProfileSetting=%s,
       ExhaustDiameter=%s,IntakeSize=%s,Headers={Length=%s},
       Muffler1={Name="%s"},Muffler2={Name="%s"},ExhaustBypassValves={Name="%s"},
       Intake={Name="%s"},
       FuelSystemType={Name="%s"},IntakeManifold={Name="%s"},
       Results={IdleSpeed=%s,MaxRPM=%s,ExhaustNoise=%s,IntakeNoise=%s,
        WeightBreakdown={BaseValues={Flywheel=%s}}}}}}}}''' % (
        v('PlatformInfo.Name', 'P'), v('TrimInfo.Name', 'T'),
        v('TrimInfo.Results.Weight', '1500'), v('TrimInfo.Results.Capacity', '2.0'),
        v('TrimInfo.Interior.Name', 'Standard'),
        v('PlatformInfo.BlockType.Name'), v('BlockConfig.Cylinders'),
        v('BlockConfig.CylinderBanks'), v('PlatformInfo.Bore'), v('PlatformInfo.Stroke'),
        v('Valves.IntakeValves', '1'), v('Valves.ExhaustValves', '1'),
        v('ModelInfo.Bore'), v('ModelInfo.Stroke'), v('ModelInfo.Name', 'E'),
        v('ModelInfo.Compression'), v('ModelInfo.RPMLimit'), v('ModelInfo.CamProfileSetting'),
        v('ModelInfo.ExhaustDiameter'), v('ModelInfo.IntakeSize'), v('Headers.Length'),
        v('Muffler1.Name'), v('Muffler2.Name'), v('ExhaustBypassValves.Name'),
        v('ModelInfo.Intake.Name'),
        v('ModelInfo.FuelSystemType.Name', 'FuelSys_Inj_Name'),
        v('ModelInfo.IntakeManifold.Name', 'FuelSys_InjIntake_Single_Name'),
        v('Results.IdleSpeed'), v('Results.MaxRPM'),
        v('Results.ExhaustNoise'), v('Results.IntakeNoise'), v('BaseValues.Flywheel', '32'))

    text, note = lua.eval('CACExporter.BuildEngineSimFile')(lua.eval(stub))

    #: THE BUNDLE TOO, and it is the one that matters. acTweaker records with the library
    #: shipped in acTweaker/enginetools, not with a full ESRecorder install - so writing only
    #: to the old tools regenerated an engine that nothing would ever load, and a fix looked
    #: like it had failed when it had simply gone somewhere unused.
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                    '..', 'acTweaker'))
    import enginesim

    targets = [os.path.join(EXPORTS, car, 'engine-sim'),
               os.path.join(ESREC, slug),
               os.path.join(ESIM, slug)]

    bundled = enginesim.find_library(None)

    if bundled:
        targets.append(os.path.join(bundled, 'es', 'assets', 'engines', slug))

    for t in targets:
        #: ONLY WHERE THE TOOL ALREADY LIVES. Making every target meant a machine without a
        #: full ESRecorder install grew an empty tree of one, in a path that means nothing to it.
        if not os.path.isdir(os.path.dirname(t)):
            continue

        if not os.path.isdir(t):
            os.makedirs(t)
        io.open(os.path.join(t, 'engine.mr'), 'w', encoding='utf-8',
                newline='').write(text)

    print('%-34s %s' % (slug, note))
    for line in text.splitlines():
        if 'exhaust:' in line or 'audio_volume' in line or 'outlet_flow' in line \
                or 'plenum' in line or 'runner_' in line or 'intake_flow' in line \
                or 'idle_' in line or 'volume:' in line and 'units.L' in line:
            print('    %s' % line.strip())
    return text


if __name__ == '__main__':
    if len(sys.argv) < 2:
        print(__doc__)
        sys.exit(1)

    #: THE SAME NAME acTweaker stages under, so a regenerated engine lands on the folder the
    #: app already points main.mr at instead of quietly creating a second copy beside it.
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                    '..', 'acTweaker'))
    import enginesim

    slug = sys.argv[2] if len(sys.argv) > 2 else enginesim.slug(sys.argv[1])
    build(sys.argv[1], slug)
