"""Check the force feedback gain: normal cars unchanged, heavy ones held to what the fleet does.

    python test_ffb.py

WHY. FFMULT was a flat 2.0 - the stock median - and on a tester's 8.8 tonne bus the wheel
oscillated violently enough to injure the person holding it. AC's rim force follows the front
tyres' aligning torque, which grows with the load on them, and the bus carries eight times a
median car's load on its front axle. Nothing checked what a median does at eight times the input.

So this holds FfbGain in acExporter.lua to:

  * 2.0 for any car up to a median front load - every car that worked before still gets it;
  * the fleet's own answer where the fleet has one: the heaviest front axle among the installed
    cars is a Bentley's, and the gain there must land near what its author chose;
  * NO MORE RIM FORCE THAN THE FLEET EVER ASKS FOR, however heavy the car - the gain times the
    load must never pass what the heaviest car in the fleet produces;
  * never rising with load, and never reaching zero.
"""
import io
import os
import sys

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources', 'acExporter.lua')
BENTLEY = ('D:/SteamLibrary/steamapps/common/assettocorsa/content/cars/exmods_bentley_batur_24/'
           'data/car.ini')


def main():
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    rt.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    src = io.open(LUA, encoding='utf-8').read()
    rt.execute(src)
    gain = rt.globals().FfbGain

    loads = list(range(150, 9001, 50))
    gains = [gain(l) for l in loads]

    check(all(gain(l) == 2.0 for l in (150, 300, 450, 522)),
          'every car up to a median 522 kg on its front axle keeps the 2.0 it always had')

    check(all(b <= a + 1e-9 for a, b in zip(gains, gains[1:])),
          'the gain never rises as the steered wheels carry more')
    check(min(gains) > 0.0, 'and never reaches zero (lowest %.2f, at 9 t on the front)' % min(gains))

    #: the fleet's heaviest front axle, and what its author actually chose
    at = gain(1484)
    if os.path.exists(BENTLEY):
        chosen = None
        for line in io.open(BENTLEY, encoding='utf-8', errors='replace'):
            if line.strip().upper().startswith('FFMULT='):
                chosen = float(line.split('=')[1].split(';')[0])
        if chosen is not None:
            check(abs(at - chosen) < 0.15,
                  'at the fleet\'s heaviest front axle (1484 kg) it gives %.2f; that car\'s author '
                  'chose %.2f' % (at, chosen))
    else:
        print('  (the Bentley is not installed here, so the fleet end could not be compared)')

    #: THE ONE THAT MATTERS. Rim force, as gain times load, never above the fleet's heaviest.
    ceiling = gain(1500) * 1500
    worst = max(g * l for g, l in zip(gains, loads))
    check(worst <= ceiling * 1.001,
          'no load asks for more rim force than the fleet\'s heaviest car does '
          '(worst %.0f against %.0f)' % (worst, ceiling))

    bus = gain(4144)
    print('     the reported bus, 4144 kg on its front axle: FFMULT %.2f, where it was 2.0 - '
          '%.1f times less force' % (bus, 2.0 / bus))
    check(bus < 0.6, 'which is the bus back to the force a heavy saloon puts through the wheel')

    check('FFMULT=%.2f", FfbGain(frontLoad))' in src,
          'and car.ini is written from it, not from a constant')

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
