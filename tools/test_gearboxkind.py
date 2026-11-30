"""Check every gearbox Automation offers lands on the right AC behaviour.

    python test_gearboxkind.py

WHY. Automation has seven gearboxes and their localisation keys OVERLAP as substrings. The
exporter used to run two independent tests - "Manual" for the gearstick and "Auto" for the torque
converter - and `GearboxType_AutoManual_Name` matched BOTH. That car came out with an H-pattern
shifter, a clutch pedal and autoblip, AND a 500 ms slurred automatic shift. It is not a car.

The ORDER of the tests inside `GearboxKindOf` is now the whole correctness argument, and order is
exactly what a later edit breaks without noticing. Hence this file.

Two behaviours are asserted, because they are what the kind actually drives in drivetrain.ini:

  the stick      SUPPORTS_SHIFTER / ELECTRONIC / autoblip - a true manual and nothing else
  the converter  the 500 ms shift floor and gas cutoff - the slushboxes and nothing else
"""
import io
import os

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources',
                   'acExporter.lua')

#: name, expected kind, has a gearstick, is a torque converter.
#: `Sequential` and `SequentialDblClutch` are the two SEEN in real dumps - note that Automation
#: files a dual clutch under Sequential rather than giving it its own word, which is precisely
#: why the specific test has to come first. The rest follow the same
#: `GearboxType_<type>_Name` convention and Automation's own UI list.
CASES = [
    ('GearboxType_Manual_Name',              'manual',     True,  False),
    ('GearboxType_Manual6_Name',             'manual',     True,  False),
    ('GearboxType_Auto_Name',                'automatic',  False, True),
    ('GearboxType_AdvAuto_Name',             'automatic',  False, True),
    ('GearboxType_AutoManual_Name',          'automanual', False, False),
    ('GearboxType_SequentialDblClutch_Name', 'dualclutch', False, False),
    ('GearboxType_Sequential_Name',          'sequential', False, False),
    ('GearboxType_CVT_Name',                 'cvt',        False, True),
    ('GearboxType_Continuous_Name',          'cvt',        False, True),
    #: Anything unrecognised falls to paddles, the safe default for a box we cannot name.
    ('GearboxType_SomethingNew_Name',        'sequential', False, False),
    ('',                                     'sequential', False, False),
]


def main():
    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    rt.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    rt.execute(io.open(LUA, encoding='utf-8').read())
    g = rt.globals()

    bad = 0
    print('%-4s %-34s %-11s %-7s %s'
          % ('', 'gearbox', 'kind', 'stick', 'converter'))

    for name, kind, stick, converter in CASES:
        got = g.GearboxKindOf(name)
        #: The two behaviours drivetrain.ini derives from the kind.
        got_stick = (got == 'manual')
        got_conv = (got in ('automatic', 'cvt'))
        ok = (got == kind) and got_stick == stick and got_conv == converter
        bad += not ok
        print('%-4s %-34s %-11s %-7s %s'
              % ('ok' if ok else 'FAIL', name or '(empty)', got, got_stick, got_conv))

    #: The specific regression this file exists for: one name holding both words.
    if g.GearboxKindOf('GearboxType_AutoManual_Name') != 'automanual':
        print('\nFAIL: AutoManual did not beat the bare Auto and Manual tests')
        bad += 1

    #: And the name that must NOT be swallowed by the specific tests placed before it.
    if g.GearboxKindOf('GearboxType_Manual_Name') != 'manual':
        print('\nFAIL: a plain manual lost its gearstick')
        bad += 1

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
