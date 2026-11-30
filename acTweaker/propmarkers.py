"""Build and read the `~prop:` markers that make Automation fixtures move.

A marker lives in the car's description in Automation and reads

    ~prop:<fixture>,<function>,<rot x>,<rot y>,<rot z>,<move x>,<move y>,<move z>,<min>,<max>,<offset>,<multiplier>~

It is BeamNG's format first - Automation's own BeamNG exporter reads it - and the Assetto Corsa
exporter reads the same markers, so one marker has to be right for both. Everything here follows
the rules both of them actually apply, and where those were not written down they were taken off
markers already confirmed working in both games.

THE FIELDS, as the two exporters use them:

  fixture     the number Automation's Fixtures panel shows, exactly as shown
  function    a BeamNG `electrics` name, case and all - BeamNG looks it up verbatim and moves
              nothing if it is misspelt. The AC exporter lower-cases it, so BeamNG's spelling
              suits both.
  rot x/y/z   DEGREES PER UNIT of the function, not total degrees: sweep / (max - min).
  move x/y/z  centimetres per unit; unused by anything here
  min, max    the function's range, in BeamNG's own unit for it (see UNITS)
  offset      added to the value before it turns the part; -min rests a needle on its first mark
  multiplier  always 1

THE AXIS IS PICKED BY THE COLOUR OF AUTOMATION'S GIZMO ARROW, exactly as BeamNG's community
generator (AutoBeamAnimationGenerator) asks for it, because that is what a person can actually see
in Automation's fixture editor:

    Red   -> rot x      Green -> rot y      Blue -> rot z

THE SIGN follows the same tool, read from its source rather than its README: clockwise is +,
counter-clockwise is -, and the red axis is flipped on top. A single-axis rotation gets no other
conversion. Its one rule of thumb - when the arrow points TOWARD you, pick the other direction - is
a tick box here rather than something to remember.

THAT SENSE IS THE STEERING WHEEL'S. Every other part - needles, spinners, the wing - is described by
which way it turns as its value RISES, and a steering wheel turns clockwise as its value FALLS, so
those take the opposite sign (see _kind_sign). Without it every gauge built here ran backwards in
game while the steering wheel was right.

Every working marker on the exported cars fits that convention: the Yugi's gauges are green with
the needle turning the way that reads negative, its steering wheel green and positive, the
Rolypoly's flat wheel blue and negative, its pulley red and positive, the GR3's wing red.
"""
import re

#: How a value typed in the unit on the dial becomes BeamNG's unit for that function.
#: Each entry is (label, to_beamng). Temperature needs an offset as well as a factor, so these are
#: functions rather than plain factors.
def _factor(k):
    return lambda v: v * k


UNITS = {
    'speed': [('km/h', _factor(1.0 / 3.6)), ('mph', _factor(0.44704))],        # BeamNG: m/s
    'boost': [('psi', _factor(1.0)), ('bar', _factor(14.5038)),
              ('kPa', _factor(0.145038))],                                    # BeamNG: psi
    'temp': [('°C', _factor(1.0)), ('°F', lambda v: (v - 32.0) * 5.0 / 9.0)],  # BeamNG: °C
    'rpm': [('rpm', _factor(1.0))],
    'fraction': [('empty 0 to full 1', _factor(1.0))],
    'degrees': [('degrees', _factor(1.0))],
}

#: Automation's gizmo arrows, the marker field each turns, and the extra flip AutoBeam applies.
AXES = [
    ('red', 'Red (X)', 0, -1),
    ('green', 'Green (Y)', 1, 1),
    ('blue', 'Blue (Z)', 2, 1),
]
AXIS_BY_KEY = dict((a[0], a) for a in AXES)

#: kind:
#:   gauge    a needle over a printed scale
#:   steering the steering wheel; turns 1:1 with BeamNG's steering value, in degrees
#:   spin     turns continuously with the function; only the axis and the sense matter
#:   wing     the active wing the AC exporter animates; not a BeamNG electric
#:
#: `games` says who acts on it, so nobody spends an evening on a marker one exporter ignores.
PRESETS = [
    dict(key='speed', label='Speedometer', function='wheelspeed', kind='gauge', units='speed',
         sweep=270.0, start=0.0, end=240.0, axis='green', games='AC and BeamNG'),
    dict(key='rpm', label='Rev counter', function='rpmTacho', kind='gauge', units='rpm',
         sweep=270.0, start=0.0, end=8000.0, axis='green', games='AC and BeamNG'),
    dict(key='water', label='Coolant temperature', function='watertemp', kind='gauge',
         units='temp', sweep=90.0, start=60.0, end=120.0, axis='green',
         games='AC and BeamNG'),
    dict(key='oil', label='Oil temperature', function='oiltemp', kind='gauge', units='temp',
         sweep=90.0, start=60.0, end=140.0, axis='green', games='AC and BeamNG'),
    dict(key='fuel', label='Fuel level', function='fuel', kind='gauge', units='fraction',
         sweep=90.0, start=0.0, end=1.0, axis='green', games='AC and BeamNG'),
    dict(key='boost', label='Turbo boost', function='turboBoost', kind='gauge', units='boost',
         sweep=180.0, start=-10.0, end=30.0, axis='green', games='AC and BeamNG'),
    dict(key='steering', label='Steering wheel', function='steering', kind='steering',
         units='degrees', sweep=900.0, start=-900.0, end=900.0, axis='green',
         games='AC and BeamNG'),
    dict(key='rpmspin', label='Engine pulley / spinning part', function='rpmspin', kind='spin',
         units='rpm', sweep=720.0, start=-360.0, end=360.0, axis='red',
         games='AC and BeamNG'),
    dict(key='fan', label='Radiator fan', function='radiatorFanSpin', kind='spin', units='rpm',
         sweep=360.0, start=0.0, end=360.0, axis='green', games='AC and BeamNG'),
    dict(key='wing', label='Active rear wing', function='WING', kind='wing', units='fraction',
         sweep=20.0, start=0.0, end=1.0, axis='red', games='AC only'),
    #: THE PARKING BRAKE MOVES THINGS, and on a bus what it moves is the doors. BeamNG reads
    #: this function name directly; the AC exporter gives the part a node of its own and turns
    #: it from `car.handbrake` with a small CSP script, the same field its warning lamp uses.
    #: One marker per leaf - a pair of doors that swing apart is two markers, opposite ways.
    #: BLUE BY DEFAULT, because a door hinges about a VERTICAL line and blue is the car's
    #: up. The AC exporter takes this axis literally for these parts - there is nothing in
    #: a door's mesh that says which edge its hinge is on - so what is picked here is what
    #: the part turns about. Green would hinge it along the car, like a hatch.
    dict(key='pbrake', label='Parking brake part (bus door)', function='parkingbrake',
         kind='pbrake', units='fraction', sweep=90.0, start=0.0, end=1.0, axis='blue',
         games='AC and BeamNG'),
]

PRESET_BY_KEY = dict((p['key'], p) for p in PRESETS)


class MarkerError(ValueError):
    """Something about the inputs means no correct marker can be written."""


class Marker(object):
    """One `~prop:` marker, field for field."""

    __slots__ = ('fixture', 'function', 'rot', 'move', 'low', 'high', 'offset', 'multiplier')

    def __init__(self, fixture, function, rot, move=(0.0, 0.0, 0.0), low=0.0, high=1.0,
                 offset=0.0, multiplier=1.0):
        self.fixture = int(fixture)
        self.function = function
        self.rot = tuple(float(v) for v in rot)
        self.move = tuple(float(v) for v in move)
        self.low = float(low)
        self.high = float(high)
        self.offset = float(offset)
        self.multiplier = float(multiplier)

    def text(self):
        values = list(self.rot) + list(self.move) + [self.low, self.high, self.offset,
                                                      self.multiplier]
        return '~prop:%d,%s,%s~' % (self.fixture, self.function,
                                    ','.join(number(v) for v in values))

    def __eq__(self, other):
        if not isinstance(other, Marker):
            return NotImplemented
        close = lambda a, b: abs(a - b) <= 1e-4 * max(1.0, abs(a), abs(b))
        pairs = list(zip(self.rot + self.move, other.rot + other.move))
        pairs += [(self.low, other.low), (self.high, other.high),
                  (self.offset, other.offset), (self.multiplier, other.multiplier)]
        return (self.fixture == other.fixture and self.function == other.function
                and all(close(a, b) for a, b in pairs))

    def __repr__(self):
        return 'Marker(%s)' % self.text()


def number(value):
    """Short, exact enough, and never `-0`: Automation's description box is a narrow field."""
    if abs(value) < 5e-7:
        return '0'
    text = ('%.5f' % value).rstrip('0').rstrip('.')
    return text if text not in ('-0', '') else '0'


#: How far a parking-brake part draws inwards over its whole travel, in metres. Taken from
#: the bus this was built for, whose six door markers all carry 0.2.
PLUG_SLIDE = 0.2


def _kind_sign(kind):
    """+1 for the steering wheel, -1 for everything driven by a rising value - see build."""
    return 1.0 if kind == 'steering' else -1.0


def build(preset_key, fixture, sweep=None, clockwise=True, axis=None, start=None, end=None,
          unit=None, toward=False):
    """A marker from what is printed on the part, in the part's own terms.

    `axis` is the colour of Automation's gizmo arrow the part turns about (see AXES), `clockwise`
    the direction as AutoBeam asks for it, and `toward` whether that arrow points at the person
    looking - which reverses it. `sweep` is how far the part turns over the whole scale, in
    degrees; `start` and `end` are the first and last marks, in `unit` - any label UNITS lists for
    the preset.

    For a steering wheel `sweep` is how far it turns from centre to full lock; `start`/`end` are
    ignored, because BeamNG's steering value already IS the wheel's angle.
    """
    preset = PRESET_BY_KEY.get(preset_key)

    if preset is None:
        raise MarkerError('unknown part %r' % preset_key)

    try:
        fixture = int(fixture)
    except (TypeError, ValueError):
        raise MarkerError('the fixture number has to be a whole number')

    if fixture < 0:
        raise MarkerError('the fixture number cannot be negative')

    sweep = preset['sweep'] if sweep is None else float(sweep)
    start = preset['start'] if start is None else float(start)
    end = preset['end'] if end is None else float(end)

    chosen = AXIS_BY_KEY.get(axis or preset['axis'])

    if chosen is None:
        raise MarkerError('unknown axis %r' % axis)

    index = chosen[2]

    #: AutoBeam's sense: clockwise +, the red axis flipped, and an arrow pointing at the viewer
    #: reversing the lot.
    sense = (1.0 if clockwise else -1.0) * chosen[3] * (-1.0 if toward else 1.0)

    kind = preset['kind']

    #: A STEERING WHEEL TURNS CLOCKWISE AS ITS VALUE FALLS - steering right is negative - while
    #: a needle, a spinner and a wing turn the way they are said to as their value RISES. One sense
    #: for both put every gauge on the car backwards while the steering wheel was right, which is
    #: exactly how it was reported in game. See _kind_sign.
    sense *= _kind_sign(kind)
    rot = [0.0, 0.0, 0.0]

    if kind == 'steering':
        #: 1:1 with BeamNG's steering value, which is the wheel's own angle in degrees, so the
        #: range is the lock either way and the step is 2 x lock / range = 1.
        lock = abs(sweep)

        if lock <= 0:
            raise MarkerError('the steering lock has to be more than 0 degrees')

        rot[index] = sense
        return Marker(fixture, preset['function'], rot, low=-lock, high=lock, offset=0.0)

    if kind in ('spin', 'wing', 'pbrake'):
        #: The range is the function's own, fixed; only the axis and the sense are the car's.
        #: A spinner turns one degree per unit over its range, the wing `sweep` degrees over 0..1
        #: - the GR3's working marker reads WING,20 about x.
        low, high = preset['start'], preset['end']
        rot[index] = sense * (1.0 if kind == 'spin' else abs(sweep))

        #: A PLUG DOOR DRAWS IN AS IT SWINGS, and the marker carries that in its move
        #: fields - metres per unit, the third slot, which is where the bus's own markers
        #: put it. The AC exporter takes only the SIZE and slides the part along the way
        #: its panel faces; BeamNG uses the slot, so it is written where BeamNG wants it.
        if kind == 'pbrake':
            return Marker(fixture, preset['function'], rot, move=(0.0, 0.0, PLUG_SLIDE),
                          low=low, high=high, offset=0.0)

        #: NO OFFSET. A spinner has no resting mark to line up - every working marker of both
        #: kinds carries 0 - and -low would add a whole turn to an rpmspin's -360.
        return Marker(fixture, preset['function'], rot, low=low, high=high, offset=0.0)

    #: A GAUGE. The printed scale is converted to BeamNG's unit first, because the degrees per
    #: unit have to be per unit of what BeamNG actually feeds it - a speedometer printed in km/h
    #: is driven in metres per second.
    units = dict(UNITS[preset['units']])
    convert = units.get(unit or UNITS[preset['units']][0][0])

    if convert is None:
        raise MarkerError('%r is not a unit this gauge can read' % unit)

    low, high = convert(start), convert(end)

    if not high > low:
        raise MarkerError('the last mark has to read higher than the first')

    if not abs(sweep) > 0:
        raise MarkerError('the needle has to sweep more than 0 degrees')

    rot[index] = sense * abs(sweep) / (high - low)

    return Marker(fixture, preset['function'], rot, low=low, high=high, offset=-low)


_MARKER = re.compile(r'~prop:([^~]*)~')


def parse(text):
    """Every marker in a description, in order. Anything that is not a whole marker is skipped."""
    found = []

    for body in _MARKER.findall(text or ''):
        fields = [f.strip() for f in body.split(',')]

        if len(fields) < 12:
            continue

        try:
            values = [float(v) for v in fields[2:12]]
            found.append(Marker(int(float(fields[0])), fields[1], values[0:3], values[3:6],
                                values[6], values[7], values[8], values[9]))
        except ValueError:
            continue

    return found


def preset_for(function):
    """The preset a function name belongs to, matched the way the AC exporter matches it."""
    name = (function or '').lower()

    for preset in PRESETS:
        if preset['function'].lower() == name:
            return preset

    #: BeamNG's plain `rpm` drives the same needle as `rpmTacho`.
    if name == 'rpm':
        return PRESET_BY_KEY['rpm']

    return None


def describe(marker, unit=None):
    """One readable line saying what a marker will do, in AutoBeam's terms.

    `unit` names the unit to state a gauge's scale in; without it, the dial's first unit.
    """
    preset = preset_for(marker.function)
    label = preset['label'] if preset else marker.function

    index = max(range(3), key=lambda i: abs(marker.rot[i]))
    value = marker.rot[index]
    colour = [a for a in AXES if a[2] == index][0]

    if abs(value) < 1e-9:
        return 'fixture %d  %s  - does not turn' % (marker.fixture, label)

    #: Undo the red flip to say which button AutoBeam would show, arrow pointing away.
    #: And the kind's own sign, the same one build applies.
    sign = _kind_sign(preset['kind']) if preset else 1.0
    way = 'clockwise' if value * colour[3] * sign > 0 else 'counter-clockwise'
    games = ('  [%s]' % preset['games']) if preset else '  [not a part acTweaker knows]'
    #: Said with the arrow pointing AWAY, because that is the one form every marker has - a
    #: marker built as clockwise with the arrow toward the viewer is this same marker.
    head = 'fixture %d  %s  %s %s (arrow away)' % (marker.fixture, label, colour[1], way)

    if preset and preset['kind'] == 'steering':
        return '%s, %.0f degrees each way%s' % (head, marker.high, games)

    if preset and preset['kind'] == 'spin':
        return '%s%s' % (head, games)

    if preset and preset['kind'] in ('wing', 'pbrake'):
        return '%s, %.0f degrees%s' % (head, abs(value), games)

    sweep = abs(value) * (marker.high - marker.low)
    scale = ''

    if preset:
        units = UNITS[preset['units']]
        chosen = [u for u in units if u[0] == unit] or units[:1]
        back = _inverse(chosen[0][1])
        scale = ', %s to %s %s' % (number(back(marker.low)), number(back(marker.high)),
                                   chosen[0][0])

    return '%s, %.0f degrees%s%s' % (head, sweep, scale, games)


def seen_angle(marker, value, toward=False):
    """How far the part has turned at `value`, in degrees CLOCKWISE as a person sees it.

    Seen looking along the marker's gizmo arrow with the arrow pointing away, or toward the viewer
    when `toward` - the same two views the builder offers. Worked out from the MARKER, not from
    what was typed, so a preview of a pasted marker shows what that marker will really do.

    It is build's convention run backwards: the part is at rest at `value = -offset`, and a rise
    in value turns it `-rot * flip` degrees clockwise per unit (flip being the red axis's).
    Steering falls under the same line - its clockwise pick means clockwise as the value FALLS,
    which is exactly what the one formula gives it.
    """
    index = max(range(3), key=lambda i: abs(marker.rot[i]))
    flip = [a for a in AXES if a[2] == index][0][3]
    angle = -marker.rot[index] * flip * (value + marker.offset) * marker.multiplier
    return -angle if toward else angle


def motion_axis(marker):
    """The AXES entry a marker turns about - the colour of the arrow the preview is seen along."""
    index = max(range(3), key=lambda i: abs(marker.rot[i]))
    return [a for a in AXES if a[2] == index][0]


def _inverse(convert):
    """BeamNG's unit back to a dial unit, for describing a marker. Every conversion is linear."""
    one, zero = convert(1.0), convert(0.0)
    scale = one - zero
    return lambda v: (v - zero) / scale if scale else v
