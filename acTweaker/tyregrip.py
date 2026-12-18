"""Tyre grip, turned up or down after export, in percent of what Automation gave the tyre.

WHY THIS EXISTS. The exporter writes Automation's own grip coefficient as AC's DX_REF/DY_REF,
unscaled. Automation's figures run lower than AC's: measured 2026-12-04, a GT3 on Automation's
hard race tyre comes out 15-20% under Kunos' AMG GT3 on its hardest slick at the same load, and
September's check found the semi-slick and street classes further under still. The exported
number stays Automation's - this is the knob for players who want their car to sit with AC's own
cars instead, without a re-export.

WHAT MOVES. The four grip lines of every compound: DX_REF and DY_REF, and the legacy DX0/DY0
pair that matches them. Nothing else in the file is grip-shaped (tools/test_tyregrip.py proves
the exporter moves exactly these four with grip, and nothing else). The benchmark compound,
"Standard Semi Slick", is left alone: it exists to be identical on every car.

ALWAYS FROM THE EXPORTED FIGURES. The first change writes the exported values into a comment at
the top of each compound, and every later one works from those - so +10% then +10% is +10%, not
+21%, and 0% puts the exported numbers back exactly and removes the comments. A re-export writes
a fresh file and the adjustment is gone with it.

The file is edited line by line, never re-serialised: comments, order and layout survive.
"""
import os
import re
import shutil

KEYS = ('DX_REF', 'DY_REF', 'DX0', 'DY0')
MIN_PERCENT = -25
MAX_PERCENT = 30

#: Where each compound keeps its exported figures once it has been adjusted.
MARK = '; acTweaker grip:'

#: How the exporter labels its benchmark compound (see acExporter.lua); the NAME is the
#: fallback for a file whose comments were stripped.
BENCHMARK_NOTE = 'Standard benchmark compound'
BENCHMARK_NAME = 'Standard Semi Slick'

_SECTION = re.compile(r'^\s*\[([^\]]+)\]')
_TYRE = re.compile(r'^(FRONT|REAR)(_\d+)?$')
_KEY = re.compile(r'^(\s*)([A-Z0-9_]+)(\s*=\s*)([-+0-9.eE]+)(.*)$', re.S)
_MARKED = re.compile(r'([A-Z0-9_]+)=([-+0-9.eE]+)')


class GripError(Exception):
    pass


def tyres_path(car):
    return os.path.join(car, 'data', 'tyres.ini')


def _check_car(car):
    path = tyres_path(car)
    if not os.path.isfile(path):
        if os.path.isfile(os.path.join(car, 'data.acd')):
            raise GripError('This car\'s data is packed into data.acd, so there is no tyres.ini '
                            'to edit. Unpack it first (Content Manager can).')
        raise GripError('No data/tyres.ini in %s.' % car)
    if os.path.isfile(os.path.join(car, 'data.acd')):
        raise GripError('This car has a data.acd beside its data folder, and AC reads the .acd - '
                        'a change to tyres.ini would do nothing. Remove or rename data.acd '
                        'first.')
    return path


def _read_lines(path):
    #: latin-1 round-trips any byte exactly, and newline='' keeps each line's own ending
    with open(path, encoding='latin-1', newline='') as f:
        return f.read().splitlines(True)


def _sections(lines):
    """[(name, first line index, end index)] for every [SECTION] in the file."""
    found = []
    for i, line in enumerate(lines):
        m = _SECTION.match(line)
        if m:
            if found:
                found[-1][2] = i
            found.append([m.group(1).strip(), i, len(lines)])
    return [tuple(s) for s in found]


def _compound(lines, name, start, end):
    values, marked, label, benchmark, mark_at = {}, {}, '', False, None
    for i in range(start + 1, end):
        line = lines[i]
        if line.lstrip().startswith(MARK):
            mark_at = i
            marked = dict((k, float(v)) for k, v in _MARKED.findall(line.split(':', 1)[1]))
            continue
        if BENCHMARK_NOTE in line:
            benchmark = True
        m = _KEY.match(line.split(';')[0].rstrip('\r\n') + '\n')
        if m and m.group(2) in KEYS:
            values[m.group(2)] = (i, float(m.group(4)))
        elif line.split(';')[0].strip().upper().startswith('NAME='):
            label = line.split('=', 1)[1].split(';')[0].strip()
    if label == BENCHMARK_NAME:
        benchmark = True
    return {'section': name, 'name': label, 'benchmark': benchmark,
            'values': values, 'exported': marked or dict((k, v) for k, (_i, v) in values.items()),
            'mark_at': mark_at, 'start': start}


def read(car):
    """What the car's tyres have now: every compound, its exported grip and the percent on it."""
    path = _check_car(car)
    lines = _read_lines(path)
    compounds = [_compound(lines, n, s, e) for n, s, e in _sections(lines) if _TYRE.match(n)]
    if not compounds:
        raise GripError('tyres.ini has no [FRONT] or [REAR] section.')

    percent = 0.0
    for c in compounds:
        if c['benchmark'] or 'DX_REF' not in c['values'] or not c['exported'].get('DX_REF'):
            continue
        percent = (c['values']['DX_REF'][1] / c['exported']['DX_REF'] - 1.0) * 100.0
        break

    return {'path': path, 'percent': percent, 'compounds': compounds}


def apply(car, percent):
    """Set the car's grip to `percent` above (or below) its exported figures. Returns read()."""
    percent = float(percent)
    if not MIN_PERCENT <= percent <= MAX_PERCENT:
        raise GripError('Keep it between %d%% and +%d%%.' % (MIN_PERCENT, MAX_PERCENT))

    path = _check_car(car)
    lines = _read_lines(path)
    newline = '\r\n' if any(l.endswith('\r\n') for l in lines) else '\n'
    factor = 1.0 + percent / 100.0
    restore = abs(percent) < 1e-9
    inserts, removals = [], []

    for name, start, end in _sections(lines):
        if not _TYRE.match(name):
            continue
        c = _compound(lines, name, start, end)
        if c['benchmark']:
            continue

        for key, (i, _now) in c['values'].items():
            exported = c['exported'].get(key)
            if exported is None:
                continue
            body = lines[i].rstrip('\r\n')
            ending = lines[i][len(body):]
            m = _KEY.match(body)
            if not m:
                continue
            lines[i] = '%s%s%s%.4f%s%s' % (m.group(1), m.group(2), m.group(3),
                                          exported * factor, m.group(5), ending)

        exported_text = ' '.join('%s=%.4f' % (k, c['exported'][k]) for k in KEYS
                                 if k in c['exported'])
        mark = '%s %+.0f%% of the exported grip, which was %s%s' % (MARK, percent, exported_text,
                                                                     newline)
        if c['mark_at'] is not None:
            if restore:
                removals.append(c['mark_at'])
            else:
                lines[c['mark_at']] = mark
        elif not restore:
            inserts.append((start + 1, mark))

    for i in sorted(removals, reverse=True):
        del lines[i]
    for at, mark in sorted(inserts, reverse=True):
        lines.insert(at, mark)

    #: ONE BACKUP, of the file as it was before acTweaker first touched it
    backup = path + '.bak'
    if not os.path.isfile(backup):
        shutil.copyfile(path, backup)

    temp = path + '.tmp'
    with open(temp, 'w', encoding='latin-1', newline='') as f:
        f.write(''.join(lines))
    os.replace(temp, path)

    return read(car)
