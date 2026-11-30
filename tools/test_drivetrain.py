"""Check the drivetrain efficiency that power.lut is built from.

    python test_drivetrain.py

WHY. AC has no drivetrain-loss field of its own, so `power.lut` has to carry torque already
at the wheels. The number that scales it is therefore the single largest correctness lever in
the whole engine export - get it wrong and the car is simply faster in Assetto Corsa than in
Automation, with nothing in either file to say so.

It WAS wrong. The exporter multiplied two terms out of `GetDrivetrainLosses`'s breakdown
(`gearboxEff * diffEff`) and ignored `DriveTrainLosses`, which is Automation's own figure for
the whole drivetrain. The breakdown product leaves out the shafts, so every car came out too
powerful; and for AWD the old code SQUARED `diffEff` to invent a centre-diff loss, which on
the AVG 180STR gave 0.9321 where Automation says 0.8843 - 5.4% of free power.

The cases below are the real numbers, read out of the exported cars' own
`automation_api_dump.txt`. Each asserts the overall figure is used verbatim: no shaft term
guessed back in, and no centre-diff doubling on top of a number that already contains it.
"""
import io
import os

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources',
                   'acExporter.lua')

#: name, DriveTrainLosses, gearboxEff, diffEff, drive type, expected efficiency.
#: Every row is a car in the export folder. The 180STR is the AWD one and the reason this
#: file exists; the MS5 pair matter because they share a breakdown (0.9754 x 0.9683) but have
#: DIFFERENT overall figures - proof the breakdown product cannot stand in for it.
CASES = [
    ('180STR (AWD)',    0.8843160415235, 0.9753, 0.9776, 'ALL',   0.8843160415235),
    ('GR3 GT3 EV',      0.93924621112611, 0.9753, 0.9776, 'REAR', 0.93924621112611),
    ('MS5 3 Wheeler',   0.92455539370814, 0.9754, 0.9683, 'REAR', 0.92455539370814),
    ('MS5 Turbo',       0.93115472714113, 0.9754, 0.9683, 'REAR', 0.93115472714113),
    ('LXS',             0.908260959553,  0.9582, 0.9683, 'FRONT', 0.908260959553),
]


#: `GetDrivetrainLosses` has to be a real LUA function, not a Python one. lupa hands Python
#: callables to Lua as userdata, and `SafeCall` opens with `type(f) ~= "function"` - so a
#: Python stub is refused before it is ever called and the breakdown silently arrives nil.
MAKE_METHOD = 'function(losses, breakdown) return function(self) return losses, breakdown end end'


def calculator(rt, losses, gearbox, diff, driven):
    """A CarCalculator stub carrying only what DrivetrainEfficiency reads."""
    breakdown = rt.table_from({'gearboxEff': gearbox, 'diffEff': diff})

    return rt.table_from({
        'GetDrivetrainLosses': rt.eval(MAKE_METHOD)(losses, breakdown),
        'CarInfo': rt.table_from({'TrimInfo': rt.table_from({
            'Results': rt.table_from({'DriveTrainLosses': losses}),
            'Gearbox': rt.table_from({'DriveType': rt.table_from({
                'DrivenWheels': driven,
                'CenterDiff': '4X4' if driven == 'ALL' else 'NONE',
            })}),
        })}),
    })


def main():
    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    rt.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    rt.execute(io.open(LUA, encoding='utf-8').read())
    fn = rt.globals().CACExporter.DrivetrainEfficiency

    bad = 0
    print('%-4s %-16s %10s %10s %8s' % ('', 'car', 'automation', 'applied', 'excess'))

    for name, losses, gearbox, diff, driven, want in CASES:
        got, _ = fn(calculator(rt, losses, gearbox, diff, driven))
        ok = abs(got - want) < 1e-9
        bad += not ok
        print('%-4s %-16s %10.4f %10.4f %+7.2f%%'
              % ('ok' if ok else 'FAIL', name, losses, got, 100 * (got / losses - 1)))

    #: The old bug, stated directly: AWD must NOT be squared on top of the overall figure.
    awd, _ = fn(calculator(rt, 0.8843160415235, 0.9753, 0.9776, 'ALL'))
    if abs(awd - 0.9753 * 0.9776 * 0.9776) < 1e-4:
        print('\nFAIL: AWD is back to gearbox x diff x centre diff')
        bad += 1

    #: And the fallback still stands when Automation says nothing, because a zero here would
    #: delete the engine entirely.
    guess, note = fn(calculator(rt, None, 0.0, 0.0, 'REAR'))
    if abs(guess - 0.88) > 1e-9:
        print('\nFAIL: no fallback for a car with no drivetrain figures (%r, %r)' % (guess, note))
        bad += 1

    #: A usable breakdown with no overall figure falls back to the product, not to 0.88.
    part, _ = fn(calculator(rt, None, 0.9754, 0.9683, 'REAR'))
    if abs(part - 0.9754 * 0.9683) > 1e-9:
        print('\nFAIL: the breakdown fallback did not use the breakdown (%r)' % part)
        bad += 1

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
