"""Check the roll coupling a torsion beam adds to [ARB].

    python test_torsionbeam.py

WHY. Automation names eight suspension types and AC models three, so multilink, pushrod,
semi-trailing-arm and torsion were all written as `TYPE=DWB`. That is fair for the first
three, which really are independent. A TWIST BEAM IS NOT: the beam twists, so lifting one
wheel drags the other with it, and written as DWB that coupling does not exist at all.

AC has no torsion-beam type. It does have `[ARB]`, which is exactly a roll-only spring across
the axle - the same thing the beam is - so the beam is added there.

WHAT THE NUMBER IS ANCHORED TO. Across the 121 readable cars carrying both figures, ARB_REAR
over the roll stiffness the rear springs alone provide (0.5 * k * track^2) has a median of
0.096: one ordinary rear bar. `citroen_c4_thp_150` sits exactly on it, and the real C4 has no
separate rear bar, so that modder's figure IS the beam written as a bar. `suzuki_liana_FIX`,
also a twist beam, writes 0 - the same gap this fixes.

It is an ENGINEERING ESTIMATE anchored to a measured median, not a measurement of a beam, and
the checks below are written accordingly: they pin the shape of the rule and the size of the
result, not a value to more precision than it deserves.
"""
import io
import os

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources',
                   'acExporter.lua')

#: The Beret 1400, the only torsion-beam car exported so far, verbatim from its own files:
#: rear spring 18000 N/m, rear track 1.326 m, and Automation's reported rear bar 1200.
BERET = dict(spring=18000.0, track=1.326, bar=1200.0)

STUB = '''
function MakeCar(suspName, bar, spring, track)
    local cc = {}
    cc.CarInfo = {
        TrimInfo = {
            SuspensionDetails = {
                Front = { ARBStiffness = bar, SpringStiffness = spring },
                Rear  = { ARBStiffness = bar, SpringStiffness = spring },
            },
        },
        PlatformInfo = {
            FrontSuspension = { Name = suspName },
            RearSuspension  = { Name = suspName },
        },
    }
    function cc:GetCarParameters()
        return { FrontTrackWidth = track, RearTrackWidth = track }
    end
    return cc
end
'''


def spring_roll_stiffness(spring, track):
    """What the springs on one axle already give in roll, Nm per radian."""
    return 0.5 * spring * track * track


def main():
    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    rt.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    rt.execute(io.open(LUA, encoding='utf-8').read())
    rt.execute(STUB)

    axle_arb = rt.globals().CACExporter.AxleARB
    make = rt.globals().MakeCar

    if axle_arb is None:
        print('FAIL: the exporter does not expose AxleARB')
        return 1

    bad = 0
    k_roll = spring_roll_stiffness(BERET['spring'], BERET['track'])

    print('the Beret 1400, rear: spring %d N/m, track %.3f m, so the springs alone give'
          % (BERET['spring'], BERET['track']))
    print('%.0f Nm/rad in roll. Automation reports a %d Nm bar.\n'
          % (k_roll, BERET['bar']))

    print('%-4s %-26s %9s %9s %9s' % ('', 'rear suspension', 'written', 'of which', 'beam/k_roll'))

    #: Every type Automation names. Only the beam may add anything; a wrong match here
    #: would silently stiffen four other suspension types.
    EXPECT_BEAM = {
        'Suspend_Torsion_Name': True,
        'Suspend_DblWishbone_Name': False,
        'Suspend_MacPher_Name': False,
        'Suspend_Multilink_Name': False,
        'Suspend_Pushrod_Name': False,
        'Suspend_SemiTrailArm_Name': False,
        'Suspend_SolAxCoil_Name': False,
        'Suspend_SolAxLeaf_Name': False,
    }

    #: What the bar alone converts to, so the beam can be separated from it. Automation's
    #: figure is the BAR's twist rate, not roll stiffness - see test_arbscale.py.
    b = BERET['track'] / 2.0 - 0.15
    converted_bar = 4.0 * BERET['bar'] * b * b / (0.35 * 0.35)

    for name, wants_beam in EXPECT_BEAM.items():
        car = make(name, BERET['bar'], BERET['spring'], BERET['track'])
        total, beam, _ = axle_arb(car, 'Rear')

        ok = (beam > 0) == wants_beam
        #: and whatever it does, the converted bar must survive underneath it
        if abs((total - beam) - converted_bar) > 1e-6:
            ok = False

        bad += not ok
        print('%-4s %-26s %9.0f %9.0f %11.3f%s'
              % ('ok' if ok else 'FAIL', name.replace('Suspend_', '').replace('_Name', ''),
                 total, beam, beam / k_roll,
                 '' if ok else '   <-- expected beam: %s' % wants_beam))

    print()

    #: The size of it. One ordinary rear bar is 0.096 of the springs' own roll stiffness;
    #: anything outside half to double that is not "about one bar" any more.
    car = make('Suspend_Torsion_Name', BERET['bar'], BERET['spring'], BERET['track'])
    total, beam, _ = axle_arb(car, 'Rear')
    fraction = beam / k_roll

    if not (0.048 <= fraction <= 0.192):
        print('FAIL: the beam is %.3f of the springs\' roll stiffness, not about one bar (0.096)'
              % fraction)
        bad += 1
    else:
        print('ok   the beam is %.3f of the springs\' own roll stiffness (one ordinary bar is 0.096)'
              % fraction)

    #: It has to be worth having. The axle's roll stiffness is the springs plus whatever
    #: [ARB] carries, so the beam is measured against that total, not against the bar alone.
    #: A change of a couple of per cent is indistinguishable from the bug it replaces.
    #: Measured against the same car WITHOUT a beam, so the bar conversion cancels out.
    lift = (k_roll + total) / (k_roll + converted_bar) - 1.0
    if lift < 0.02:
        print('FAIL: rear roll stiffness only moves %.1f%%, which is not a fix' % (lift * 100))
        bad += 1
    else:
        print('ok   rear roll stiffness rises %.1f%% against springs plus bar' % (lift * 100))

    #: A car reporting NO bar at all is the case that matters most - that is the Liana,
    #: which ships zero rear roll coupling today. The beam must still arrive.
    car = make('Suspend_Torsion_Name', 0.0, BERET['spring'], BERET['track'])
    total, beam, _ = axle_arb(car, 'Rear')
    if not (total > 0 and abs(total - beam) < 1e-6):
        print('FAIL: with no bar fitted the beam did not carry the axle on its own (%r)' % total)
        bad += 1
    else:
        print('ok   with no bar fitted the beam alone gives %.0f Nm' % total)

    #: MISSING DATA MUST NOT INVENT STIFFNESS, and this caught a real one: sized off the
    #: WheelRate and track fallbacks (30000 N/m, 1.4 m) the beam came out at 2822 Nm on a car
    #: reporting nothing at all, bigger than most real bars. It has to keep the bar and stop.
    car = make('Suspend_Torsion_Name', BERET['bar'], None, None)
    total, beam, _ = axle_arb(car, 'Rear')
    if beam != 0 or total <= 0:
        print('FAIL: with no spring or track data it invented a %.0f Nm beam' % beam)
        bad += 1
    else:
        print('ok   with no spring or track data it writes the bar alone (%.0f Nm)' % total)

    #: Front axles are read with the same helper, so a front torsion beam - which Automation
    #: permits even if nothing sane uses one - must behave the same way rather than be ignored.
    car = make('Suspend_Torsion_Name', BERET['bar'], BERET['spring'], BERET['track'])
    front_total, _, _ = axle_arb(car, 'Front')
    rear_total, _, _ = axle_arb(car, 'Rear')
    if abs(front_total - rear_total) > 1e-6:
        print('FAIL: the front axle is treated differently (%.0f vs %.0f)'
              % (front_total, rear_total))
        bad += 1
    else:
        print('ok   the front axle goes through the same rule')

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
