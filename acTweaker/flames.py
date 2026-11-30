"""Read, edit and write a car's data/flames.ini.

Exhaust flames are the simplest thing in a car folder that is genuinely POSITIONAL: each one
is a point and a direction in the car's own space, and nothing but looking at the car tells
you whether a given point is on the tailpipe or inside the boot floor. That makes it the
right first job for the model view, and a useful one in its own right - the exporter guesses
these from the exhaust path, and a guess is worth correcting by hand.

Everything not understood is preserved. The file belongs to the car, not to this tool: keys
this module has never heard of are written back untouched and in their original order, so
editing a position cannot quietly drop something the exporter or a future AC adds.
"""
import io
import os
import re

#: Written when a flame is added, and the only invented numbers in this module. They are the
#: exporter's own defaults for a tip it has measured, so an added flame looks like an
#: exported one rather than like a special case.
DEFAULTS = (
    ('VSIZE_START', '0.15'),
    ('VSIZE_END', '0.05'),
    ('LSIZE', '0.05'),
    ('IS_LEFT', '0'),
    ('GROUP', '0'),
)

HEADER_DEFAULTS = (
    ('EDIT_MODE', '0'),
    ('INTENSITY', '70'),
    ('EDIT_BIG', '0'),
    ('EDIT_STATE', '4'),
    ('BURN_FUEL_MULT', '10'),
    ('FLASH_THRESHOLD', '7'),
)


class FlameError(Exception):
    pass


def _triple(text):
    parts = [p.strip() for p in str(text).split(',')]
    if len(parts) != 3:
        raise FlameError('expected three numbers, got %r' % text)
    try:
        return tuple(float(p) for p in parts)
    except ValueError:
        raise FlameError('not three numbers: %r' % text)


def _fmt(values):
    return ','.join('%.4f' % v for v in values)


class Flame(object):
    """One [FLAME_n] section. `extra` holds every key this module does not model."""

    def __init__(self, position=(0.0, 0.0, 0.0), direction=(0.0, 0.0, -0.5), extra=None):
        self.position = tuple(position)
        self.direction = tuple(direction)
        #: `is not None`, not truthiness: read() passes an EMPTY list to say "no keys yet,
        #: I am about to parse them", and an empty list is falsy. Treating that as "none
        #: supplied" handed it the defaults, which the parsed keys were then appended
        #: after - so get() found the DEFAULT first and a flame read its own IS_LEFT wrong.
        self.extra = list(extra) if extra is not None else [list(p) for p in DEFAULTS]

    def get(self, key, fallback=''):
        for k, v in self.extra:
            if k == key:
                return v
        return fallback

    def set(self, key, value):
        for pair in self.extra:
            if pair[0] == key:
                pair[1] = str(value)
                return
        self.extra.append([key, str(value)])

    @property
    def is_left(self):
        return self.get('IS_LEFT', '0').strip() not in ('0', '')

    def side(self):
        """Which side of the car it sits on, by POSITION rather than by the flag.

        The two disagree on real cars, because IS_LEFT is about which bank of the engine
        drives it and X is about where the pipe comes out. The list shows the geometry,
        since that is what the marker on the drawing is doing.
        """
        if abs(self.position[0]) < 0.02:
            return 'centre'
        return 'left' if self.position[0] > 0 else 'right'

    def __repr__(self):
        return '<Flame %s>' % _fmt(self.position)


def read(car):
    """Load a car folder's flames. Returns (header, [Flame, ...]).

    A car with no flames.ini is not an error - plenty have none - and comes back as an
    empty list with default header values, ready to be added to.
    """
    path = os.path.join(car, 'data', 'flames.ini')

    if not os.path.isfile(path):
        return [list(p) for p in HEADER_DEFAULTS], []

    header = []
    flames = []
    section = None
    current = None

    for raw in io.open(path, encoding='utf-8', errors='replace'):
        line = raw.split(';')[0].strip()
        if not line:
            continue

        if line.startswith('['):
            section = line.strip('[]').upper()
            if section.startswith('FLAME_'):
                current = Flame(extra=[])
                flames.append(current)
            continue

        if '=' not in line:
            continue

        key, value = line.split('=', 1)
        key, value = key.strip().upper(), value.strip()

        if section == 'HEADER':
            header.append([key, value])
        elif current is not None:
            if key == 'POSITION':
                current.position = _triple(value)
            elif key == 'DIRECTION':
                current.direction = _triple(value)
            else:
                current.extra.append([key, value])

    if not header:
        header = [list(p) for p in HEADER_DEFAULTS]

    return header, flames


def write(car, header, flames):
    """Write flames.ini back. Returns the path written.

    The whole file is rebuilt rather than patched, because section NUMBERING has to stay
    contiguous - AC stops reading at the first missing [FLAME_n], so deleting the middle of
    three by editing in place would silently lose the third as well.
    """
    data = os.path.join(car, 'data')
    if not os.path.isdir(data):
        raise FlameError('%s has no data folder' % car)

    out = ['; Edited by acTweaker', '', '[HEADER]']
    out.extend('%s=%s' % (k, v) for k, v in header)

    for i, flame in enumerate(flames):
        out.append('')
        out.append('[FLAME_%d]' % i)
        out.append('POSITION=' + _fmt(flame.position))
        out.append('DIRECTION=' + _fmt(flame.direction))
        out.extend('%s=%s' % (k, v) for k, v in flame.extra)

    path = os.path.join(data, 'flames.ini')
    io.open(path, 'w', encoding='utf-8', newline='\r\n').write('\n'.join(out) + '\n')
    return path


def add(flames, position=None):
    """A new flame, placed where the last one is if there is one."""
    if position is None:
        position = flames[-1].position if flames else (0.0, 0.3, -2.0)
    made = Flame(position=position)
    if flames:
        made.direction = flames[-1].direction
    flames.append(made)
    return made
