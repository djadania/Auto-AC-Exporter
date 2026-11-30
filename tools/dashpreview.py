"""Show the digital dash the exporter writes, without exporting a car or starting the game.

    python dashpreview.py                    # writes dashpreview.html beside this file
    python dashpreview.py --electric
    python dashpreview.py --template x.lua   # try a script before it goes into the C++

WHY. The dash is a CSP scriptable display: a Lua script drawing onto the screen every frame, and
the only place it has ever been seen is in game - after an export, a reload and a drive. Layout
mistakes cost a round each that way.

So this runs THE SCRIPT ITSELF - lifted out of ExportManager.cpp, tokens filled the way the
exporter fills them - against stand-ins for the handful of CSP calls it makes, records what it
draws, and replays that onto an HTML canvas for two moments: standing and at speed, the same two
the BeamNG reference shots show. Text is measured with Bahnschrift's own widths, so alignment is
what the game will do. Colours are shown as the canvas holds them; the screen's emissive then
makes them glow in game, in HDR, which keeps their hue.

What it cannot show: bloom, the panel's curvature, and how the artwork's 2:1 stretches onto the
physical screen. Those still want a look in game.
"""
import io
import json
import os
import re
import sys

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
CPP = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'ExportManager.cpp')

#: Bahnschrift Bold advance widths per em, measured in a browser with the font installed
WIDTHS = {
    '0': 0.552, '1': 0.333, '2': 0.517, '3': 0.529, '4': 0.569, '5': 0.544, '6': 0.513,
    '7': 0.503, '8': 0.563, '9': 0.513, ' ': 0.269, '%': 0.687, '+': 0.528, '-': 0.479,
    '.': 0.227, ':': 0.227, 'A': 0.647, 'B': 0.646, 'C': 0.619, 'D': 0.656, 'E': 0.598,
    'F': 0.559, 'G': 0.646, 'H': 0.679, 'I': 0.275, 'J': 0.505, 'K': 0.642, 'L': 0.573,
    'M': 0.779, 'N': 0.7, 'O': 0.646, 'P': 0.623, 'Q': 0.657, 'R': 0.652, 'S': 0.616,
    'T': 0.481, 'U': 0.655, 'V': 0.587, 'W': 0.847, 'X': 0.567, 'Y': 0.503, 'Z': 0.544,
    'a': 0.532, 'b': 0.544, 'c': 0.498, 'd': 0.539, 'e': 0.536, 'f': 0.317, 'g': 0.539,
    'h': 0.559, 'i': 0.251, 'j': 0.268, 'k': 0.529, 'l': 0.29, 'm': 0.856, 'n': 0.559,
    'o': 0.545, 'p': 0.544, 'q': 0.539, 'r': 0.427, 's': 0.519, 't': 0.326, 'u': 0.556,
    'v': 0.5, 'w': 0.773, 'x': 0.517, 'y': 0.483, 'z': 0.495,
}

#: The two moments the BeamNG reference shots show
SCENES = [
    ('standing', dict(rpm=1498, rpmLimiter=7200, gear=0, speedKmh=0, fuel=70, maxFuel=80,
                      waterTemperature=81, oilTemperature=87, turboBoost=0.0, gas=0.0,
                      brake=0.35, clutch=1.0, lapTimeMs=0, previousLapTimeMs=0,
                      bestLapTimeMs=0, performanceMeter=0, absMode=1, absInAction=False,
                      tractionControlMode=0, tractionControlInAction=False,
                      tyres=[(38, 85), (38, 85), (37, 85), (37, 85)])),
    ('at speed', dict(rpm=6057, rpmLimiter=7200, gear=5, speedKmh=176, fuel=69, maxFuel=80,
                      waterTemperature=90, oilTemperature=100, turboBoost=0.8, gas=0.92,
                      brake=0.0, clutch=0.0, lapTimeMs=83420, previousLapTimeMs=92815,
                      bestLapTimeMs=92815, performanceMeter=-0.42, absMode=1,
                      absInAction=False, tractionControlMode=1, tractionControlInAction=True,
                      tyres=[(88, 85), (91, 85), (79, 85), (104, 85)])),
]


def template():
    """The dash script as the exporter holds it, or a file given with --template."""
    if '--template' in sys.argv:
        return io.open(sys.argv[sys.argv.index('--template') + 1], encoding='utf-8').read()

    cpp = io.open(CPP, encoding='utf-8-sig').read()
    body = cpp[cpp.index('void AuExpManager::WriteDashScreen()'):]
    start = body.index('R"LUA(') + len('R"LUA(')
    end = body.index(')LUA"', start)
    return body[start:end]


def fill(src, width, height, electric):
    """The tokens, filled as the exporter fills them."""
    return (src.replace('@W@', str(width)).replace('@H@', str(height))
            .replace('@ELECTRIC@', 'true' if electric else 'false')
            .replace('@MESHES@', "{ 'INTERIOR_MESH_screen' }"))


def run(script, state):
    """One frame of the script against a car in `state`; returns what it drew."""
    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    calls = []
    g = rt.globals()

    def colour(c):
        return [c['r'], c['g'], c['b'], c['m']] if c is not None else [1, 1, 1, 1]

    def vec(v):
        return [v['x'], v['y']]

    def measure(s, size):
        w = sum(WIDTHS.get(ch, 0.55) for ch in str(s)) * size
        return rt.eval('function(x, y) return { x = x, y = y } end')(w, size)

    g.py_rect = lambda t: calls.append(('fill', vec(t['pos']), [t['pos']['x'] + t['size']['x'],
                                        t['pos']['y'] + t['size']['y']], colour(t['color']), 0))
    g.py_fill = lambda a, b, c, r: calls.append(('fill', vec(a), vec(b), colour(c), r or 0))
    g.py_stroke = lambda a, b, c, r, t: calls.append(('stroke', vec(a), vec(b), colour(c),
                                                      r or 0, t or 1))
    g.py_line = lambda a, b, c, t: calls.append(('line', vec(a), vec(b), colour(c), t or 1))
    g.py_text = lambda s, size, p, c: calls.append(('text', str(s), size, vec(p), colour(c)))
    g.py_emissive = lambda v: calls.append(('emissive', colour(v)))
    g.py_measure = measure

    rt.execute('''
        rgbm = function(r, g, b, m) return { r = r, g = g, b = b, m = m } end
        rgb = function(r, g, b) return { r = r, g = g, b = b, m = 1 } end
        vec2 = function(x, y) return { x = x, y = y } end
        display = { rect = function(t) py_rect(t) end, text = function() end }
        ui = {
          drawRectFilled = function(a, b, c, r) py_fill(a, b, c, r) end,
          drawRect = function(a, b, c, r, f, t) py_stroke(a, b, c, r, t) end,
          drawLine = function(a, b, c, t) py_line(a, b, c, t) end,
          dwriteDrawText = function(s, size, p, c) py_text(s, size, p, c) end,
          measureDWriteText = function(s, size) return py_measure(s, size) end,
          pushDWriteFont = function() end,
          popDWriteFont = function() end,
          Alignment = { Center = 0, Start = 1, End = 2 },
        }
        ac = { findMeshes = function(name)
          return { setMaterialProperty = function(self, k, v) py_emissive(v) end }
        end }
    ''')

    car = rt.eval('{}')
    for k, v in state.items():
        if k != 'tyres':
            car[k] = v

    wheels = rt.eval('{}')
    for i, (core, optimum) in enumerate(state['tyres']):
        w = rt.eval('{}')
        w['tyreCoreTemperature'] = core
        w['tyreOptimumTemperature'] = optimum
        wheels[i] = w
    car['wheels'] = wheels
    g.car = car

    rt.execute(script)
    g.update(0.016)
    return calls


def main():
    electric = '--electric' in sys.argv
    width, height = 1024, 512

    src = fill(template(), width, height, electric)
    glow = float(re.search(r'local GLOW = ([0-9.]+)', src).group(1)) \
        if re.search(r'local GLOW = ([0-9.]+)', src) else 1.0

    scenes = [(name, run(src, state)) for name, state in SCENES]

    page = '''<!doctype html>
<html><head><meta charset="utf-8"><title>Dash preview</title>
<style>
  body { background: #1c1c1e; color: #ddd; font: 14px system-ui, sans-serif; margin: 16px; }
  h2 { font-weight: 600; font-size: 15px; margin: 18px 0 8px; }
  canvas { width: min(100%%, 900px); background: #000; border-radius: 6px; display: block; }
  p { color: #999; max-width: 900px; }
</style></head><body>
<p>The exporter's own dash script, run against stand-ins for CSP and replayed here.
Colours are the canvas as drawn; in game the screen's emissive (%.2f) makes them glow.</p>
<div id="out"></div>
<script>
const W = %d, H = %d, GLOW = %f;
const scenes = %s;
function css(c) {
  //The canvas colours as they are, not multiplied by the emissive: the game lights them in
  //HDR and tonemaps, which keeps their hue, where clamping each channel here would turn lime
  //to yellow and blue to cyan and misrepresent the very thing being checked
  const k = v => Math.round(255 * Math.min(1, Math.max(0, v)));
  return `rgba(${k(c[0])},${k(c[1])},${k(c[2])},${c[3]})`;
}
for (const [name, calls] of scenes) {
  const h = document.createElement('h2'); h.textContent = name;
  const cv = document.createElement('canvas'); cv.width = W; cv.height = H;
  document.getElementById('out').append(h, cv);
  const x = cv.getContext('2d');
  for (const c of calls) {
    if (c[0] === 'fill') {
      x.fillStyle = css(c[3]); x.beginPath();
      x.roundRect(c[1][0], c[1][1], c[2][0] - c[1][0], c[2][1] - c[1][1], c[4]); x.fill();
    } else if (c[0] === 'stroke') {
      x.strokeStyle = css(c[3]); x.lineWidth = c[5]; x.beginPath();
      x.roundRect(c[1][0], c[1][1], c[2][0] - c[1][0], c[2][1] - c[1][1], c[4]); x.stroke();
    } else if (c[0] === 'line') {
      x.strokeStyle = css(c[3]); x.lineWidth = c[4]; x.beginPath();
      x.moveTo(c[1][0], c[1][1]); x.lineTo(c[2][0], c[2][1]); x.stroke();
    } else if (c[0] === 'text') {
      x.fillStyle = css(c[4]); x.font = `bold ${c[2]}px Bahnschrift`;
      x.textBaseline = 'top'; x.fillText(c[1], c[3][0], c[3][1]);
    }
  }
}
</script></body></html>
''' % (glow, width, height, glow, json.dumps(scenes))

    out = os.path.join(HERE, 'dashpreview.html')
    io.open(out, 'w', encoding='utf-8').write(page)

    for name, calls in scenes:
        kinds = {}
        for c in calls:
            kinds[c[0]] = kinds.get(c[0], 0) + 1
        print('%-9s %s' % (name, ', '.join('%d %s' % (v, k) for k, v in sorted(kinds.items()))))

    print(out)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
