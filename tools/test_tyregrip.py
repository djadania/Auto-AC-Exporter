"""Check what the tyre grip figure does to tyres.ini - and what it must NOT do.

    python test_tyregrip.py

WHY. Reported 2026-09-23: testers say raising a tyre's QUALITY in Automation has strange effects
on grip. The exporter never reads quality; it reads Automation's own grip coefficient (u_xf, u_xr)
and writes it as DX_REF/DY_REF, so whatever quality does to grip should arrive by itself and
nothing else should move with it.

That is what this checks: the same car built twice, with only the grip figure changed, must differ
in the grip lines and in NOTHING ELSE. If a tester sees something strange, this test says whether
it could have come from here.

It cannot say what Automation's quality slider does - those parameters exist only while the game
is running, they are not in the api dump, the game's own scripts are encrypted, and no two
exported cars differ by quality alone. So the export now WRITES THEM DOWN, at the top of
tyres.ini: every numeric field of the tyre parameter table, and the quality setting beside it.
Two exports of one car at two qualities, diff those lines, and the question is answered. This
checks that block is there and readable.
"""
import io
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources', 'acExporter.lua')

STUB = '''
local function tyre(grip, extra)
  local t = { u_xf = grip, u_xr = grip, u_yf = grip * 0.82, u_yr = grip * 0.82,
    u_xf_Export = 1.3035, u_xr_Export = 1.3035, u_r = 0.0093,
    r_f = 0.3145, r_r = 0.3145, OptimalWidth = 205, Camber = -1.5 }
  if extra ~= nil then for k, v in pairs(extra) do t[k] = v end end
  return t
end

calc = {
  CarInfo = { TrimInfo = {
    Tyres = { Name = "TyreType_SportComp_Name" },
    QualitySettings = { Tyres = %(quality)d },
    TyreDetails = {
      Front = { Width = 225, Rim = 17, OverallDiameter = 629, ProfileCalc = 45 },
      Rear  = { Width = 225, Rim = 17, OverallDiameter = 629, ProfileCalc = 45 } },
    Brakes = { Front = { Diameter = 300 }, Rear = { Diameter = 280 } },
    CachedWeights = { frontRim = 9, frontTyre = 10, frontDisc = 7,
                      rearRim = 9, rearTyre = 10, rearDisc = 6 },
    CachedCG = { TotalMass = 1300 },
    Time = { Date = { Year = 2020 } },
    Results = { Weight = 1300 },
    Description = "" } },
  GetFrontTyreParameters = function() return tyre(%(grip)f) end,
  GetRearTyreParameters = function() return tyre(%(grip)f) end,
  GetCarParameters = function() return { length = 2.6 } end,
  CalculateDynamicCG = function() return { l_f = 1.25 } end,
}
'''


def build(rt, grip, quality=0):
    rt.execute(STUB % dict(grip=grip, quality=quality))
    text = rt.eval('CACExporter.BuildTyresIni(calc)')
    if isinstance(text, tuple):
        text = text[0]
    return text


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

    print('what Automation handed over, written down')

    text = build(rt, 1.20, quality=7)
    notes = [line for line in text.splitlines() if line.startswith(';')]
    block = '\n'.join(notes)

    check('FRONT tyre, as Automation handed it over' in block
          and 'REAR tyre, as Automation handed it over' in block,
          'both axles report their parameters into the file')
    check('quality setting 7' in block, 'and the quality setting they were read at')
    for field in ('u_xf=1.2', 'u_yf=0.984', 'u_r=0.0093', 'OptimalWidth=205', 'Camber=-1.5'):
        check(field in block, 'the block carries %s' % field)
    check('u_xf_Export' in block,
          'including the flavours nothing reads - the interesting field may be one of those')

    print()
    print('the grip figure moves the grip, and nothing else')

    low = build(rt, 1.00)
    high = build(rt, 1.40)

    lows = [l for l in low.splitlines() if not l.startswith(';')]
    highs = [l for l in high.splitlines() if not l.startswith(';')]

    check(len(lows) == len(highs), 'the two files have the same shape')

    moved = [(a, b) for a, b in zip(lows, highs) if a != b]
    for a, b in moved:
        print('     %-28s -> %s' % (a.strip()[:28], b.strip()[:28]))

    names = set(re.match(r'([A-Z_0-9]+)=', a).group(1) for a, _b in moved
                if re.match(r'([A-Z_0-9]+)=', a))
    check(names == {'DX_REF', 'DY_REF', 'DX0', 'DY0'},
          'only the four grip lines differ - %s' % (', '.join(sorted(names)) or 'none'))

    def value(text, key):
        return float(re.search(r'^%s=([0-9.]+)' % key, text, re.M).group(1))

    check(abs(value(high, 'DX_REF') / value(low, 'DX_REF') - 1.4) < 1e-3,
          'and they follow the figure exactly: 40% more grip in, 40% more out')
    check(value(high, 'DY_REF') == value(high, 'DX_REF'),
          'with lateral equal to longitudinal, as the stock fleet has it')

    print()
    print('nothing else in the file is grip-shaped')

    for key in ('FZ0', 'RATE', 'PRESSURE_STATIC', 'PRESSURE_IDEAL', 'LS_EXPY', 'LS_EXPX',
                'ANGULAR_INERTIA', 'ROLLING_RESISTANCE_0', 'DX1', 'DY1'):
        a = re.search(r'^%s=(.+)' % key, low, re.M)
        b = re.search(r'^%s=(.+)' % key, high, re.M)
        check(a is not None and b is not None and a.group(1) == b.group(1),
              '%s is untouched by the grip figure (%s)' % (key, a.group(1) if a else 'missing'))

    print()
    print('the rim size, in AC\'s convention')

    #: AC writes RIM_RADIUS one inch over nominal ("use 1 inch more than nominal", in Kunos'
    #: own files) and whatever reads it back takes the inch off - written at nominal, an
    #: 18 inch wheel was shown as 17 (player report, 2026-12-04). The stub's wheels are 17s.
    rims = re.findall(r'^RIM_RADIUS=([0-9.]+)', low, re.M)
    check(bool(rims) and all(abs(float(r) - 18 * 0.0254 / 2) < 1e-4 for r in rims),
          'a 17 inch wheel goes in as RIM_RADIUS 0.2286 (17 + 1 inch) - got %s' % rims)
    shown = [round(float(r) * 2 / 0.0254 - 1) for r in rims]
    check(bool(shown) and set(shown) == {17}, 'and reads back as 17 inches - %s' % shown)

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
