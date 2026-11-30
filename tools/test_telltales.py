"""Check the dash warning lamps: the script compiles, and every car value it reads is real.

    python test_telltales.py

WHY. Automation's modular dash carries one lamp per icon, each on its own material - Gauge_signal_L,
Gauge_highbeam, Gauge_lowfuel and so on - and BeamNG lights them because it reads those same names.
AC has nothing for it: digital_instruments.ini's [LED_n] switches on engine rpm and that is the
whole vocabulary. So the exporter writes extension/telltales.lua, a CSP car script that watches the
car and sets each lamp's emissive.

That script is built from string literals in ExportManager.cpp, which nothing else can check: a
missing `end` or a car field that does not exist would only show up as a dead dash in game, with
CSP swallowing the error. So this test reassembles the script the way the exporter does and then:

  * compiles it, so a syntax error in the template cannot ship;
  * reads every `car.<field>` out of the conditions and requires each to be a documented field of
    ac.CarState, taken from CSP's own Lua SDK in the installed game - which is the part most
    likely to rot, since the names were read out of that SDK in the first place.

The SDK check is skipped where Assetto Corsa is not installed, so this still runs anywhere.
"""
import io
import os
import re

HERE = os.path.dirname(os.path.abspath(__file__))
CPP = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'ExportManager.cpp')
WRITER = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Kn5Writer.cpp')

SDK = ('D:/SteamLibrary/steamapps/common/assettocorsa/extension/internal/lua-sdk/'
       'ac_car_scriptable_display/lib.lua')

#: Fields the script may read that are not ac.CarState members
BUILTIN = set()


def function_body(text, name):
    start = text.index('void AuExpManager::%s()' % name)
    depth, i, began = 0, start, False
    while i < len(text):
        if text[i] == '{':
            depth += 1
            began = True
        elif text[i] == '}':
            depth -= 1
            if began and depth == 0:
                return text[start:i + 1]
        i += 1
    raise AssertionError('no body for %s' % name)


def literals(body):
    """The C++ string literals, in order, unescaped - the script's own text."""
    out = []
    for m in re.finditer(r'"((?:[^"\\]|\\.)*)"', body):
        s = m.group(1)
        s = s.replace('\\r\\n', '\n').replace('\\n', '\n').replace('\\t', '\t')
        s = s.replace('\\"', '"').replace("\\'", "'").replace('\\\\', '\\')
        out.append(s)
    return out


def main():
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    cpp = io.open(CPP, encoding='utf-8', errors='replace').read()
    body = function_body(cpp, 'WriteTellTales')

    #: THE HALF THIS TEST MISSED THE FIRST TIME. Everything below rebuilds the script out of the
    #: source and compiles it - which was all working, while nothing in the exporter ever CALLED
    #: the function that writes it. The first car exported with the feature had no telltales.lua
    #: at all and black icons, and this file said "all checks passed".
    check(cpp.count('WriteTellTales();') >= 1,
          'something in the exporter actually calls WriteTellTales')
    check('SCRIPT=telltales.lua' in cpp,
          'and ext_config declares the script, or CSP would never load it')

    #: the lamps, as written in the table: what it matches and what lights it
    conditions = re.findall(r'\{\s*"([a-z_0-9]+)",\s*"([^"]+)",\s*\d+,\s*\d+,\s*\d+\s*\}',
                            body)
    check(len(conditions) >= 10,
          'the lamp table names %d icons Automation can carry' % len(conditions))

    #: EVERY LAMP NEEDS A SYMBOL TO DRAW, and the two halves live apart: the manager knows what
    #: lights a lamp, the writer knows what it looks like. Both match on the same fragments of
    #: Automation's material names, so a lamp added to one and not the other is a lamp that
    #: lights an empty rectangle - which is the bug this whole feature kept coming back as.
    writer = io.open(WRITER, encoding='utf-8', errors='replace').read()

    table = writer[writer.index('const char* TellTaleSymbol'):]
    table = table[:table.index('return nullptr;')]

    symbols = dict(re.findall(r'\{ "([a-z_0-9]+)", "([A-Za-z]+)" \}', table))

    missing = sorted(name for name, _cond in conditions if name not in symbols)
    check(not missing,
          'every lamp the manager wires has a symbol in the writer%s'
          % ('' if not missing else ': MISSING %s' % ', '.join(missing)))

    spare = sorted(name for name in symbols if name not in [n for n, _c in conditions])
    check(not spare,
          'and nothing is drawn that is never wired%s'
          % ('' if not spare else ': SPARE %s' % ', '.join(spare)))

    #: AND EVERY SYMBOL MUST BE ONE THE RASTERISER ACTUALLY DRAWS. Anything it does not know is
    #: spelled out as letters instead, which only works for letters it has glyphs for.
    drawn = set(re.findall(r'strcmp\(symbol, "([A-Za-z]+)"\) == 0', writer))
    glyphs = set(re.findall(r"\{ '([A-Z])', \d+,", writer))

    unknown = sorted(set(symbols.values()) - drawn
                     - set(w for w in symbols.values() if set(w) <= glyphs))
    check(not unknown,
          'every symbol is either drawn or spellable%s'
          % ('' if not unknown else ': MISSING %s' % ', '.join(unknown)))

    print('     symbols: %s' % ', '.join(sorted(set(symbols.values()))))

    #: THE SCRIPT ITSELF. Everything the function appends that is not a fragment of the table or
    #: a report line: the literals it assigns to `lua`, in order.
    pieces = []
    for line in body.split('\n'):
        if 'lua +=' in line or re.match(r'\s*"', line) and pieces:
            pieces.extend(literals(line))
        elif 'std::string lua =' in line:
            pieces.extend(literals(line))
    script = ''.join(pieces)

    #: the two generated parts, stubbed with a lamp of each kind
    script = script.replace('local LOW_FUEL = %.1f\n\n', 'local LOW_FUEL = 4.0\n\n')
    table = ''.join("  { 'Gauge_%s', function(car) return %s end, rgb(1, 1, 1) },\n"
                    % (name, cond) for name, cond in conditions)
    script = script.replace('local LAMPS = {\n}\n', 'local LAMPS = {\n%s}\n' % table)

    #: A CAR SCRIPT, NOT A DISPLAY. A display was tried, to draw the symbols CSP ships - and a
    #: display script cannot reach that icon set at all: what arrived on the panel was the WORD
    #: "ATTENTION" in eight point type. The symbols are drawn into the model now, so all the
    #: script has left to do is switch emissives, one material at a time.
    check('function script.update' in script and 'setMaterialProperty' in script,
          'the rebuilt script switches each lamp by its own material')
    check('ui.drawIcon' not in script and 'display.rect' not in script,
          'and draws nothing itself, which is what it was never able to do')

    #: CSP hands a car script its own car as a global. Asking for car 0 instead would light this
    #: car's lamps from whatever the player is driving - wrong in a replay and wrong online.
    check('ac.getCar' not in script and 'if car == nil' in script,
          "it reads CSP's own `car` global rather than looking a car up by index")

    try:
        import lupa
    except ImportError:
        print('  (lupa missing, cannot compile - install it to check the script itself)')
        lupa = None

    if lupa is not None:
        rt = lupa.LuaRuntime(unpack_returned_tuples=True)
        #: the stand-ins CSP provides; the script is only compiled and wired, never stepped
        rt.execute('''
            script = {}
            rgb = function(r, g, b) return { r = r, g = g, b = b } end
            rgbm = function(r, g, b, m) return { r = r, g = g, b = b, mult = m } end
            vec2 = function(x, y) return { x = x, y = y } end
            ac = { findMeshes = function() return nil end }
            car = nil
        ''')
        try:
            rt.execute(script)
            check(True, 'it compiles, and collecting its lamps against an empty car raises nothing')
        except Exception as problem:
            check(False, 'it does not compile: %s' % problem)
            print('----\n%s\n----' % script)

        #: AND A LIT LAMP IS AS BRIGHT AS THE CAR'S OWN LINE SAYS. Reported 2026-10-24 as "not
        #: particularly bright" at the colours alone (peak 2.2); the installed cars' own cluster
        #: lamps run 2 to 7 textured and 30 to 60 as LEDs. Now the colours are multiplied by a
        #: BRIGHTNESS the user can change at the top of the file - lit here against a stand-in
        #: material, to see the multiple actually arrive.
        lit = lupa.LuaRuntime(unpack_returned_tuples=True)
        lit.execute('''
            script = {}
            rgb = function(r, g, b) return { r = r, g = g, b = b } end
            written = {}
            local meshes = { 1, setMaterialProperty = function(self, key, value) written[#written + 1] = value end }
            ac = { findMeshes = function() return meshes end }
            car = nil
        ''')
        try:
            lit.execute(script)
            found = re.search(r'local BRIGHTNESS = ([0-9.]+)', script)
            brightness = float(found.group(1)) if found else None
        except Exception:                                         # noqa: BLE001
            brightness = None
        try:
            lit.execute("car = { turningLeftLights = true, turningRightLights = true, fuel = 0, "
                        "handbrake = 1, tractionControlInAction = true, absInAction = true, rpm = 0, "
                        "engineLifeLeft = 0, lowBeams = true, headlightsActive = true, highBeams = true }")
            lit.globals().script.update(0.016)
            values = list(lit.globals().written.values())
            peaks = [max(v['r'], v['g'], v['b']) for v in values]
        except Exception as problem:                              # noqa: BLE001
            peaks = []
            print('     could not light them: %s' % str(problem)[:120])
        check(brightness is not None and brightness >= 3,
              'a BRIGHTNESS line at the top of the file (%s), there to be tuned per car' % brightness)
        #: the lamps here are lit white, rgb(1, 1, 1), so a lit one peaks at exactly BRIGHTNESS;
        #: the unlit dark shape stays at 0.065, untouched
        lit_peaks = [p for p in peaks if p > 0.5]
        check(lit_peaks and all(abs(p - (brightness or 0)) < 1e-6 for p in lit_peaks)
              and all(abs(p - 0.065) < 1e-6 for p in peaks if p <= 0.5),
              'and every lit lamp carries it: brightest channels %s' %
              (', '.join('%.1f' % p for p in sorted(set(round(p, 1) for p in peaks))) or 'none'))

    #: EVERY CAR VALUE IT READS MUST EXIST. The names came out of CSP's SDK; this is what says so
    #: still, and it is the half that rots without anyone noticing.
    wanted = set()
    for _name, cond in conditions:
        wanted.update(re.findall(r'\bcar\.([A-Za-z_][A-Za-z_0-9]*)', cond))

    check(len(wanted) >= 8, 'the conditions read %d different values off the car' % len(wanted))

    if os.path.exists(SDK):
        sdk = io.open(SDK, encoding='utf-8', errors='replace').read()
        fields = set(re.findall(r'---@field ([A-Za-z_][A-Za-z_0-9]*)', sdk))
        missing = sorted(w for w in wanted if w not in fields and w not in BUILTIN)
        check(not missing,
              'all of them are documented ac.CarState fields%s'
              % ('' if not missing else ': MISSING %s' % ', '.join(missing)))
        print('     (%s)' % ', '.join(sorted(wanted)))
    else:
        print('  (no Assetto Corsa install here, so the field names could not be confirmed)')

    #: THE LAMP HAS TO BE ABLE TO LIGHT AT ALL, which is a question for the model and not for
    #: the script. Automation hands each Gauge_ material a WHITE tint behind a 2x2 pure black
    #: map - in BeamNG the black is what that game's own emissive channel lifts. AC has no such
    #: channel: ksEmissive is a multiplier of the diffuse, so a black lamp stays black however
    #: correctly the script drives it. That is what "still black boxes" was, with a perfectly
    #: good script running underneath it.
    print()
    print('and the model lets them light')

    check('IsTellTaleMaterial' in writer,
          'the writer knows which materials are warning lamps')
    check('!IsTellTaleMaterial(model.materials[i].name)' in writer,
          "and refuses the 2x2 map Automation sends, which is a lamp's whole 'artwork'")

    #: THE SYMBOLS ARE IN THE MODEL. One sheet, laid out by the lamps' own uvs, and the material
    #: alpha tested against it - which is what leaves a symbol on the panel instead of a box.
    check('BuildTellTaleAtlas' in writer and 'telltales.dds' in writer,
          'the writer draws the symbols into a sheet and ships it in the kn5')
    check('const bool lamp = IsTellTaleMaterial(model.materials[i].name)' in writer
          and '(lamp || (model.materials[i].alphaTest && masksSomething))' in writer,
          'and alpha tests the lamps against it, so only the symbol is drawn')

    #: WHAT SHOWS WHERE NO DISPLAY RUNS. Content Manager's custom showroom is its own renderer
    #: and runs no CSP script, so the lamp's own texture is what is on screen there - and when
    #: that was white, the first export with icons showed eleven white boxes instead.
    check('lampSwatch ? 10' in writer,
          'a lamp falls back to near black, not white, where its canvas never arrives')

    solid = writer[writer.index('const float solidValues[5]'):]
    solid = solid[:solid.index(';')]

    check('tellTale ? 0.0f' in solid,
          'a lamp answers to no outside light, so it shows its canvas and nothing else')

    #: AND KSEMISSIVE IS NOT THE LEADING FLOAT. A kn5 property carries a float, a vec2, a vec3
    #: and a vec4, and AC reads each property from the slot of its own type - a colour written
    #: into the float is read as black, which is a silent way to ship an unlit lamp.
    check('emissive3[0] = emissive3[1] = emissive3[2] = 0.06f;' in writer
          and 'colourSlot && pad >= 2 && pad <= 4 ? emissive3[pad - 2]' in writer,
          'a lamp carries its UNLIT glow, so its icon is a dark shape even with no script')
    check('colourSlot && pad >= 2 && pad <= 4' in writer,
          'and it is written into the vec3 slot, where AC reads a colour from')

    #: measured, not assumed: this is where the stock cars keep it
    cars = 'D:/SteamLibrary/steamapps/common/assettocorsa/content/cars'

    if os.path.isdir(cars):
        import matdump

        found = []

        for name in sorted(os.listdir(cars)):
            if not name.startswith('ks_') or len(found) >= 3:
                continue
            folder = os.path.join(cars, name)
            models = [f for f in os.listdir(folder) if f.endswith('.kn5')
                      and 'collider' not in f.lower()]
            if not models:
                continue
            try:
                for mat, floats in matdump.emissives(os.path.join(folder, sorted(models)[0])):
                    #: floats is the leading value and its nine, so the vec3 is 3 to 5
                    if any(abs(t) > 0.001 for t in floats[3:6]):
                        found.append('%s %s (%.0f, %.0f, %.0f)'
                                     % (name, mat, floats[3], floats[4], floats[5]))
                        break
            except Exception:                                     # noqa: BLE001
                continue

        if found:
            print('     stock cars keeping an emissive there: %s' % '; '.join(found))
            check(True, 'and the stock cars agree that is the slot')

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
