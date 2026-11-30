"""Check what feeds a generated engine: the manifold's shape, its flow, and its idle air.

    python test_intake.py

WHY. Asked to look at the sound side, and the carburettor side in particular. Three things were
wrong with the intake the exporter writes, and all three were numbers with nothing behind them:

  * HOW MANY THROTTLES were never read. Automation names the manifold - CarbIntake_Single,
    _Twin_, _Octa_, InjIntake_Single, _PerCyl_ - and across the 27 exported cars 8 of the 22
    injected ones run individual throttle bodies and one of the 5 carburetted ones runs eight
    carburettors. Every one of them was written as a single throttle on a shared plenum.

  * THE PLENUM'S CROSS SECTION was `8 + 12 * IntakeSize` cm2 whatever the engine, so a 1.4 litre
    four and an 11.6 litre bus both breathed through about 10 cm2. Engine simulator's own part
    library says 100 cm2 on a 7.44 L big block.

  * THE FLOW was `200 + 400 * IntakeSize` CFM, with no reference to how much air the engine
    actually wants: the bus was written at 214 CFM when it swallows 452. What it should be was
    measured in the simulator rather than reasoned about - see the table in the exporter.

And the idle air was zero on every car ever exported, while the throttle plate - the thing the
off-throttle samples are recorded through - stayed where it was, because engine-sim's own 0.975
leaves a small engine PULLING at a shut throttle. That was measured too.
"""
import io
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources', 'acExporter.lua')

STUB = '''{ CarInfo={PlatformInfo={Name="P"},TrimInfo={Name="T",
 Results={Weight=1500,Capacity=%(litres).2f},Gearbox={FinalDrive=3.9,GearRatios={3,2,1.4,1}},
 Interior={Name="Standard"},
 EngineInfo={PlatformInfo={BlockType={Name="Inline"},
   BlockConfig={Cylinders=%(cylinders)d,CylinderBanks=1},
   Bore=%(bore).2f,Stroke=%(stroke).2f,Valves={IntakeValves=1,ExhaustValves=1}},
  ModelInfo={Bore=%(bore).2f,Stroke=%(stroke).2f,Name="E",Compression=9.5,RPMLimit=%(rpm)d,
   CamProfileSetting=50,ExhaustDiameter=2,IntakeSize=%(size).2f,Headers={Length=0.5},
   Muffler1={Name="Muffler_None_Name"},Muffler2={Name="Muffler_None_Name"},
   ExhaustBypassValves={Name="ExhaustBypassValvesNone_Name"},
   Intake={Name="%(filter)s"},
   FuelSystemType={Name="%(fuel)s"},IntakeManifold={Name="%(manifold)s"},
   Results={IdleSpeed=800,MaxRPM=%(rpm)d,ExhaustNoise=30,IntakeNoise=18,
    WeightBreakdown={BaseValues={Flywheel=32}}}}}}}}'''


def intake_of(rt, **kw):
    """The intake block the exporter writes for an engine like this, as numbers."""
    #: bore and stroke that come to the displacement asked for, square
    import math
    each = kw['litres'] * 1000.0 / kw['cylinders']
    bore = (each * 4.0 / math.pi) ** (1.0 / 3.0) * 10.0
    args = dict(kw, bore=bore, stroke=bore / 10.0 * 10.0)
    args.setdefault('size', 0.5)
    args.setdefault('filter', 'FuelSys_InjFilter_Race_Name')
    args.setdefault('fuel', 'FuelSys_Inj_Name')
    args.setdefault('manifold', 'FuelSys_InjIntake_Single_Name')
    text, _note = rt.eval('CACExporter.BuildEngineSimFile')(rt.eval(STUB % args))
    block = text[text.index('    intake intake('):]
    block = block[:block.index('    )')]

    def number(key):
        m = re.search(re.escape(key) + r':\s*k_carb\(([0-9.]+)\)|'
                      + re.escape(key) + r':\s*([0-9.]+)', block)
        return float(m.group(1) or m.group(2))

    engine = text[text.index('    engine engine('):]
    engine = engine[:engine.index('    )')]

    return {
        'jitter': float(re.search(r'jitter: ([0-9.]+)', engine).group(1)),
        'decay': number('velocity_decay'),
        'plenum': number('plenum_volume'),
        'area': number('plenum_cross_section_area'),
        'intake': number('intake_flow_rate'),
        'runner': number('runner_flow_rate'),
        'length': number('runner_length'),
        'idle': number('idle_flow_rate'),
        'plate': number('idle_throttle_plate_position'),
        'gamma': number('throttle_gamma'),
    }


def main():
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    try:
        import lupa
    except ImportError:
        print('  (lupa is not installed, so the script could not be run)')
        return 0

    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    rt.execute('Files={} Data={} math.pow = math.pow or function(a,b) return a^b end')
    rt.execute(io.open(LUA, encoding='utf-8').read())

    print("against engine simulator's own intake, which is the only reference there is")

    #: a 454 big block: 7.44 L, 6000 rpm, a big intake and no filter to speak of. Its library
    #: intake is 650 CFM, 2.0 L, 100 cm2, 6 inch runners, 1.0 CFM of idle air.
    bbc = intake_of(rt, litres=7.44, cylinders=8, rpm=6000, size=0.9,
                    fuel='FuelSys_Carb_Name', manifold='FuelSys_CarbIntake_Single_Name')
    print('     ours: %.0f CFM, %.1f cm2, %.2f L, %.1f inch, idle %.2f CFM'
          % (bbc['intake'], bbc['area'], bbc['plenum'], bbc['length'], bbc['idle']))
    #: NOT equal to their 650, and that is measured rather than conceded. Their big block is a
    #: mild street pairing - 650 CFM is 0.82 of what a 7.44 L swallows at 6000 - while the
    #: generated engines measured in the simulator are still choked there: a 1.4 L four only
    #: stops losing torque near twice its own demand. So ours sits above theirs, and the cap is
    #: what keeps it from becoming the oversized intake that costs a V16 its top end.
    check(650 <= bbc['intake'] <= 1625,
          'the flow is above their 650 CFM and no more than two and a half times it')
    check(abs(bbc['area'] - 100) / 100 < 0.35, 'and the plenum mouth within a third of their 100 cm2')
    check(abs(bbc['plenum'] - 2.0) / 2.0 < 0.35, 'and the plenum itself within a third of their 2.0 L')
    check(bbc['length'] == 6.0, 'a carburettor on a shared manifold gets their 6 inch runners')
    check(abs(bbc['idle'] - 1.0) < 0.2, 'and their idle air, which was zero on every car until now')
    check(bbc['gamma'] == 2.0, 'the throttle curve is theirs too - ours had none at all')
    check(bbc['plate'] == 0.9965,
          'but the plate stays tight: at their 0.975 a small engine still pulls at a shut throttle')

    print()
    print('the flow is the engine\'s own appetite')

    small = intake_of(rt, litres=1.4, cylinders=4, rpm=5500)
    big = intake_of(rt, litres=11.6, cylinders=6, rpm=2200)
    sixteen = intake_of(rt, litres=6.0, cylinders=16, rpm=5600)

    for label, one, litres, rpm, cylinders in (('1.4 L four', small, 1.4, 5500, 4),
                                               ('11.6 L six', big, 11.6, 2200, 6),
                                               ('6.0 L sixteen', sixteen, 6.0, 5600, 16)):
        demand = litres * rpm * 0.01766
        want = 1.0 + 3.2 / cylinders
        print('     %-14s wants %3.0f CFM, gets %3.0f (x%.2f, the knee is x%.2f), through %.0f cm2'
              % (label, demand, one['intake'], one['intake'] / demand, want, one['area']))
        check(abs(one['intake'] / demand - want) / want < 0.25,
              '%s: within a quarter of the multiple the simulator measured for its cylinder count'
              % label)

    check(small['intake'] / (1.4 * 5500 * 0.01766) > sixteen['intake'] / (6.0 * 5600 * 0.01766),
          'a four gets more headroom over its demand than a sixteen, which is what was measured')

    check(big['area'] > small['area'] * 3,
          'and the bigger engine breathes through a much bigger hole (it used to be the same)')

    print()
    print('how many throttles there are')

    single = intake_of(rt, litres=3.0, cylinders=6, rpm=6000,
                       fuel='FuelSys_Carb_Name', manifold='FuelSys_CarbIntake_Single_Name')
    twin = intake_of(rt, litres=3.0, cylinders=6, rpm=6000,
                     fuel='FuelSys_Carb_Name', manifold='FuelSys_CarbIntake_Twin_Name')
    octa = intake_of(rt, litres=3.0, cylinders=6, rpm=6000,
                     fuel='FuelSys_Carb_Name', manifold='FuelSys_CarbIntake_Octa_Name')
    itb = intake_of(rt, litres=3.0, cylinders=6, rpm=6000,
                    manifold='FuelSys_InjIntake_PerCyl_Name')
    inj = intake_of(rt, litres=3.0, cylinders=6, rpm=6000)

    for label, one in (('carb, single', single), ('carb, twin', twin), ('carb, per cylinder', octa),
                       ('injection, single', inj), ('injection, per cylinder', itb)):
        print('     %-24s plenum %.2f L, %.1f inch runners, %.0f cm2'
              % (label, one['plenum'], one['length'], one['area']))

    check(octa['plenum'] < twin['plenum'] < single['plenum'],
          'a throttle per cylinder has almost no plenum, a pair has less than one')
    check(octa['length'] < twin['length'] < single['length'],
          'and the runners shorten the same way, which is what raises the induction pitch')
    check(itb['plenum'] < inj['plenum'] and itb['length'] < inj['length'],
          'injection splits the same way - eight of the exported cars run individual bodies')
    check(single['length'] < inj['length'],
          'a carburettor still sits closer to the ports than a plenum does')
    check(octa['area'] > single['area'],
          'and a throttle per cylinder is more open area, not less')

    print()
    print('the air filter')

    race = intake_of(rt, litres=2.0, cylinders=4, rpm=7000, filter='FuelSys_InjFilter_Race_Name')
    road = intake_of(rt, litres=2.0, cylinders=4, rpm=7000,
                     filter='FuelSys_InjFilter_StandardLow_Name')
    print('     race %.0f CFM, economy road %.0f CFM' % (race['intake'], road['intake']))
    check(road['intake'] < race['intake'],
          'a road filter costs the engine breath, as it did before')
    check(road['intake'] > race['intake'] * 0.7,
          'but not a third of the intake, which is a blocked filter rather than a standard one')

    print()
    print('the idle air')

    check(abs(small['idle'] - 0.134 * 1.4) < 0.06 or small['idle'] == 0.2,
          'a small engine gets a floor of 0.2 CFM rather than nothing')
    check(abs(big['idle'] - 0.134 * 11.6) < 0.2,
          "a big one gets engine simulator's own 0.134 CFM per litre (%.2f)" % big['idle'])

    print()
    print('the ram, and how evenly the cylinders are fed')

    race = intake_of(rt, litres=2.0, cylinders=4, rpm=7000, filter='FuelSys_InjFilter_Race_Name')
    road = intake_of(rt, litres=2.0, cylinders=4, rpm=7000,
                     filter='FuelSys_InjFilter_StandardLow_Name')
    print('     velocity decay: race %.2f, economy road %.2f (engine-sim ships 0.1 and 1.0)'
          % (race['decay'], road['decay']))
    check(race['decay'] < road['decay'],
          'a race intake keeps its charge velocity and a road one gives it up - it was 0.25 '
          'for every car, because nothing set it at all')
    check(0.1 <= race['decay'] and road['decay'] <= 1.0,
          "and both stay inside the pair engine simulator's own library ships")

    print('     jitter: injection %.2f, one carburettor %.2f, a carburettor per cylinder %.2f'
          % (inj['jitter'], single['jitter'], octa['jitter']))
    #: eight carburettors on a SIX is one each (Automation's Octa is a count, not a rule), so
    #: this pair is the two ends; a V16 on the same manifold lands halfway between them
    check(inj['jitter'] < octa['jitter'] < single['jitter'],
          'one carburettor feeding everything runs least evenly, injection most, per-cylinder '
          'carburettors between - which is the lumpiness people mean by a carburetted engine')
    check(inj['jitter'] == 0.6,
          'and an injected car is left exactly where it was, so nothing already exported moves')

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
