"""Check how much silencing a car is credited with - which decides the exhaust it is given.

    python test_exhaust.py

WHY. Open item 2, the bus that "sounds like a single cylinder", sent me through the exhaust
path. The bus turned out to be honest - it carries NO muffler at all in Automation, its
generated engine fires a correct I6 (1-5-3-6-2-4, 120 degrees apart), and the least-muffled
impulse response is the right one for an open exhaust. Its fixed 3.85 kHz and 6.6 kHz tones are
that response's own pipe resonances, which is why they do not move with rpm.

But the muffler was being scored BY NAME, and the names do not all say what they are. Measured
over the 27 exported cars, the four mufflers Automation ships carry their own number:

    Muffler_None       BestNoiseloss 1.00      scored 0
    Muffler_Straight   BestNoiseloss 0.75      scored 1
    Muffler_Confused   BestNoiseloss 0.65      scored 0   <- an absorption silencer, missed
    Muffler_Reverse    BestNoiseloss 0.60      scored 3

Six mufflers across five cars are the third kind, and the Mars LXS has two of them: it was
written as a car with a completely open exhaust when it is one of the quietest in the fleet.
The score now comes from the number, with the name kept as a fallback.
"""
import glob
import io
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources', 'acExporter.lua')
#: both spellings, because the exports folder is in OneDrive on this machine and was not always
EXPORTS = [os.path.expanduser('~/OneDrive/Documents/Assetto Corsa Export'),
           os.path.expanduser('~/Documents/Assetto Corsa Export')]

#: name, BestNoiseloss, the score it must come out with, what it is
MUFFLERS = [
    ('Muffler_None_Name', 1.00, 0, 'no silencer at all'),
    ('Muffler_Straight_Name', 0.75, 1, 'a straight-through'),
    ('Muffler_Confused_Name', 0.65, 2, 'an absorption silencer - the one the name rule missed'),
    ('Muffler_Reverse_Name', 0.60, 3, 'a reverse-flow, the quietest Automation ships'),
]


def dumped(path, key):
    m = re.search(re.escape(key) + r'\s+\[[a-z]+\]\s*(.+)', io.open(path, encoding='utf-8',
                                                                    errors='replace').read())
    return m.group(1).strip() if m else None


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
    rt.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    rt.execute(io.open(LUA, encoding='utf-8').read())
    g = rt.globals()

    muffler = rt.eval('function(n, l) if l < 0 then return { Name = n } end\n'
                      '  return { Name = n, BestNoiseloss = l } end')
    model = rt.eval('''function(a, b, la, lb, bypass)
      return { Muffler1 = { Name = a, BestNoiseloss = la },
               Muffler2 = { Name = b, BestNoiseloss = lb },
               ExhaustBypassValves = { Name = bypass } } end''')

    print("Automation's own four, by the number they carry")

    for name, loss, want, what in MUFFLERS:
        got = g.MufflingScore(muffler(name, loss))
        check(got == want, '%-22s noiseloss %.2f -> %d, %s' % (name, loss, got, what))

    print()
    print('and the name only where there is no number')

    for name, _loss, want, _what in MUFFLERS:
        got = g.MufflingScore(muffler(name, -1))
        wanted = want if 'Confused' not in name else 2
        check(got == wanted, '%-22s with nothing but its name -> %d' % (name, got))

    check(g.MufflingScore(muffler('Muffler_SomethingNew_Name', 0.30)) == 3,
          'a muffler Automation has not shipped yet is placed by how quiet it is')
    check(g.MufflingScore(muffler('Muffler_SomethingNew_Name', -1)) == 0,
          'and one with neither counts as none, which is the loud end - nothing is invented')

    print()
    print('what that gives the car')

    quiet = g.ExhaustImpulse(model('Muffler_Confused_Name', 'Muffler_Confused_Name', 0.65, 0.65,
                                   'ExhaustBypassValvesNone_Name'))
    loud = g.ExhaustImpulse(model('Muffler_None_Name', 'Muffler_None_Name', 1.0, 1.0,
                                  'ExhaustBypassValvesNone_Name'))
    print('     two absorption silencers -> %s (%d stages); none at all -> %s'
          % (quiet[0], quiet[1], loud[0]))
    check(quiet[1] == 4 and quiet[0] == 'mild_exhaust_0_reverb',
          'two absorption silencers reach the top of the ladder, where the LXS belongs')
    check(loud[1] == 0 and loud[0] == 'minimal_muffling_01',
          'and a car with no silencer keeps the open exhaust, which is what the bus has')

    bypass = g.ExhaustImpulse(model('Muffler_Reverse_Name', 'Muffler_None_Name', 0.6, 1.0,
                                    'ExhaustBypassValvesActive_Name'))
    check(bypass[1] == 2, 'a bypass valve still takes a stage off, as it did')

    print()
    print('the outlet cannot be smaller than the engine breathes')

    #: the whole engine, so the exhaust block can be read out of it
    import test_intake                                            # noqa: E402

    def outlet_of(**kw):
        import math
        each = kw['litres'] * 1000.0 / kw['cylinders']
        bore = (each * 4.0 / math.pi) ** (1.0 / 3.0) * 10.0
        args = dict(kw, bore=bore, stroke=bore)
        args.setdefault('size', 0.5)
        args.setdefault('filter', 'FuelSys_InjFilter_Race_Name')
        args.setdefault('fuel', 'FuelSys_Inj_Name')
        args.setdefault('manifold', 'FuelSys_InjIntake_Single_Name')
        args.setdefault('muffler', 'Muffler_None_Name')
        stub = test_intake.STUB % args
        stub = stub.replace('Muffler1={Name="Muffler_None_Name"}',
                            'Muffler1={Name="%s"}' % args['muffler'])
        stub = stub.replace('ExhaustDiameter=2', 'ExhaustDiameter=%s' % args['pipe'])
        text, _note = rt.eval('CACExporter.BuildEngineSimFile')(rt.eval(stub))
        return float(re.search(r'outlet_flow_rate: k_carb\(([0-9.]+)\)', text).group(1))

    #: the bus: 11.6 L, 2200 rpm, on the 0.62 inch pipe Automation gives it
    bus_demand = 11.6 * 2200 * 0.01766
    bus = outlet_of(litres=11.6, cylinders=6, rpm=2200, pipe=0.625)
    print('     the bus: %.0f CFM of demand, a 0.62 inch pipe, outlet %.0f CFM (was 94)'
          % (bus_demand, bus))
    check(bus >= bus_demand * 0.9,
          'a pipe far too small for the engine is floored at what the engine breathes - it was '
          'holding the bus to a third of its torque in the simulator')

    #: a car whose pipe is already generous keeps exactly what it had: 150 CFM per inch
    roomy = outlet_of(litres=1.8, cylinders=4, rpm=9000, pipe=3.75)
    print('     a 1.8 L on a 3.75 inch pipe: outlet %.0f CFM, the diameter rule unchanged' % roomy)
    check(abs(roomy - 150.0 * 3.75) < 1.0,
          'and a car already breathing freely is left exactly where it was')

    quieter = outlet_of(litres=11.6, cylinders=6, rpm=2200, pipe=0.625,
                        muffler='Muffler_Reverse_Name')
    check(quieter < bus, 'silencers still restrict the floor, because a silencer really does')

    print()
    print('the exported cars, as they would be written now')

    dumps = []
    for root in EXPORTS:
        dumps += sorted(glob.glob(os.path.join(root, '*', 'automation_api_dump.txt')))

    changed = 0
    for dump in dumps:
        car = os.path.basename(os.path.dirname(dump))
        names, losses = [], []
        for slot in ('Muffler1', 'Muffler2'):
            key = 'CarInfo.TrimInfo.EngineInfo.ModelInfo.%s.' % slot
            names.append(dumped(dump, key + 'Name') or '')
            losses.append(float(dumped(dump, key + 'BestNoiseloss') or 1.0))
        bypassName = dumped(dump, 'CarInfo.TrimInfo.EngineInfo.ModelInfo.ExhaustBypassValves.Name') or ''
        now = g.ExhaustImpulse(model(names[0], names[1], losses[0], losses[1], bypassName))

        if 'Confused' in ''.join(names):
            changed += 1
            print('     %-40s %-18s -> %s' % (car[:40], names[0].replace('Muffler_', '').replace('_Name', '')
                                              + ' + ' + names[1].replace('Muffler_', '').replace('_Name', ''),
                                              now[0]))

    if not dumps:
        print('  (no exports on this machine to check against)')
    else:
        check(changed > 0, '%d exported car(s) carry the silencer the name rule could not see'
              % changed)

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
