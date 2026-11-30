"""Run the exporter's aspiration classifier against real API dumps.

    python test_aspiration.py [extra car folder ...]

WHY THIS EXISTS. The classifier read ModelInfo.AspirationType.Name, which is nil on every
boosted engine, so a supercharged car was tagged, classified and SOUNDED like a turbocharged
one. Nothing caught it because the only way to see the answer was to export a car and read
the file it wrote - by which point the recording had already been made from the wrong engine.

Every car this exporter has written carries an automation_api_dump.txt, which is the same
data the plugin sees. So the real Lua can be loaded and asked the real question, here, in a
second, without launching Automation.
"""
import io
import os
import re
import sys

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources',
                   'acExporter.lua')

#: What the dump calls the engine, and what the plugin calls it.
ENGINE_PREFIX = 'CarInfo.TrimInfo.EngineInfo.ModelInfo.'


def read_dump(path):
    """The engine's half of an API dump, as nested dictionaries.

    Only strings and numbers are kept - the classifier reads names, and a [table] line in
    the dump is a header for the lines under it rather than a value of its own.
    """
    out = {}

    for line in io.open(path, encoding='utf-8', errors='ignore'):
        found = re.match(r'(\S+)\s+\[(string|number)\]\s?(.*)', line.rstrip('\n'))

        if not found or not found.group(1).startswith(ENGINE_PREFIX):
            continue

        keys = found.group(1)[len(ENGINE_PREFIX):].split('.')
        value = found.group(3)

        if found.group(2) == 'number':
            try:
                value = float(value)
            except ValueError:
                continue

        where = out
        for key in keys[:-1]:
            where = where.setdefault(key, {})
            if not isinstance(where, dict):
                break
        else:
            where[keys[-1]] = value

    return out


def to_lua(runtime, value):
    if not isinstance(value, dict):
        return value

    table = runtime.table()
    for key, sub in value.items():
        table[key] = to_lua(runtime, sub)
    return table


def load_exporter():
    """The plugin's Lua, with the game API it touches at load time stubbed out."""
    runtime = lupa.LuaRuntime(unpack_returned_tuples=True)

    #: The plugin is given these by Automation. Nothing here calls them - the file is
    #: definitions - but they have to exist for it to load.
    runtime.execute('''
        CACExporter = CACExporter or {}
        AutomationExport = AutomationExport or {}
    ''')

    source = io.open(LUA, encoding='utf-8').read()

    #: NO BOM. The resource must not have one either, or the plugin will not load at all -
    #: so a failure here is worth reporting rather than working around.
    if source.startswith('﻿'):
        raise SystemExit('FAIL: acExporter.lua has a BOM. The plugin will not load it.')

    runtime.execute(source)
    return runtime


def cars_with_dumps(extra):
    """Every car on this machine that carries a dump, plus anything named on the command
    line."""
    found = []

    sys.path.insert(0, os.path.join(HERE, os.pardir, 'acTweaker'))
    try:
        import carlibrary
        found = [c.path for c in carlibrary.discover() if c.from_automation]
    except Exception as bad:
        print('(no car library: %s)' % bad)

    return [p for p in list(extra) + found
            if os.path.isfile(os.path.join(p, 'automation_api_dump.txt'))]


def check_facts(runtime, cars):
    """Read the measured charger fields off every car, naturally aspirated ones included.

    THE POINT IS THE CARS WITHOUT A CHARGER. Every field here lives under Results.Turbo_1,
    which simply does not exist on a naturally aspirated engine - so all of them depend on
    Sub returning nil for a missing parent rather than raising. That is true by inspection,
    and the aspiration bug was also true by inspection, so it is run instead.
    """
    facts_of = runtime.globals().CACExporter.ChargerFacts

    if facts_of is None:
        print('\nFAIL: the exporter does not expose ChargerFacts')
        return 1

    bad = 0
    shown = 0
    stale = 0
    print('\n%-40s %-9s %-9s %-8s %-9s %s'
          % ('car', 'blowerRPM', 'engineRPM', 'surge', 'bearing', 'PR'))

    for path in cars:
        dump = read_dump(os.path.join(path, 'automation_api_dump.txt'))

        try:
            facts = facts_of(to_lua(runtime, dump))
        except Exception as broke:
            print('FAIL: %s raised %s' % (os.path.basename(path)[:39], broke))
            bad += 1
            continue

        boosted = dump.get('Results', {}).get('PeakBoost', 0.0) > 0.01

        #: A charger that reports no shaft speed AND no pressure ratio has told us nothing,
        #: which is expected without one and a problem with one.
        if boosted and facts.chargerRpm <= 0 and facts.ratio <= 0:
            print('FAIL: %s is boosted but reports neither shaft speed nor pressure ratio'
                  % os.path.basename(path)[:39])
            bad += 1

        #: OLD DUMPS CANNOT ANSWER THIS. The exporter's dump grew from 414 lines to 1872
        #: at the start of September, and a car exported before that simply has no MaxRPM in
        #: it. Failing those was measuring the age of the file rather than the code, so they
        #: are skipped by name - the absence of the key, not a date.
        if 'MaxRPM' not in dump.get('Results', {}):
            stale += 1
            continue

        if facts.engineRpm <= 0:
            print('FAIL: %s reports no max rpm' % os.path.basename(path)[:39])
            bad += 1

        if boosted or shown < 2:
            shown += 1
            print('%-40s %-9.0f %-9.0f %-8.4f %-9s %.3f'
                  % (os.path.basename(path)[:39], facts.chargerRpm, facts.engineRpm,
                     facts.surge, facts.bearing, facts.ratio))

    if not bad:
        print('%d cars read, charger or not, nothing raised (%d skipped, dumps too old '
              'to carry these fields)' % (len(cars), stale))

    return bad


def main():
    runtime = load_exporter()
    charger_kind = runtime.globals().CACExporter.ChargerKind

    if charger_kind is None:
        print('FAIL: the exporter does not expose ChargerKind')
        return 1

    cars = cars_with_dumps(sys.argv[1:])

    if not cars:
        print('No exported cars with an API dump were found, so nothing was checked.')
        return 0

    bad = 0
    print('%-40s %-14s %-13s %s' % ('car', 'charger', 'blower', 'from'))

    for path in cars:
        dump = read_dump(os.path.join(path, 'automation_api_dump.txt'))
        boost = dump.get('Results', {}).get('PeakBoost', 0.0)
        kind, why, named, blower = charger_kind(to_lua(runtime, dump))
        name = os.path.basename(path)[:39]

        #: WHAT MUST HOLD. Boost and a charger go together in both directions - a boosted
        #: engine that classifies as nothing is the bug this file was written for, and an
        #: unboosted one naming a charger would be just as wrong.
        note = ''

        if boost > 0.01 and kind is None:
            note = '  UNCLASSIFIED, though it makes %.2f bar' % boost
            bad += 1
        elif boost <= 0.01 and kind is not None:
            note = '  claims a %s with no boost' % kind
            bad += 1

        print('%-40s %-14s %-13s %s%s'
              % (name, kind or '-', blower or '-', named or why, note))

    bad += check_facts(runtime, cars)

    print('\n%s' % ('FAILED' if bad else 'every car read from its own dump'))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
