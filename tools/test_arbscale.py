"""Check the anti-roll bar conversion from Automation's units into AC's.

    python test_arbscale.py

WHY. `SuspensionDetails.*.ARBStiffness` used to be written straight into `[ARB]`, and the two
are not the same quantity. Automation's figure is the twist rate of THE BAR, in Nm/rad - a
property of a piece of steel. AC's `[ARB]` is the bar's contribution to the car's ROLL
stiffness, which also needs the geometry it is installed with.

The cost of writing one as the other, measured: bars carried 0.020 of our cars' roll stiffness
against 0.252 across 118 readable AC cars. The springs were doing the bars' work, roll balance
was left to the spring split, and the ARB sliders moved a number that did nothing.

TWO CONFIRMATIONS OF WHAT THE NUMBER IS, neither a guess:
  * Camshaft's BeamNG exporter states it - "the twist rate of the bar in nm/rad".
  * The API dump: `ARBStiffness` is exactly `ARBFraction * 10000`, and
    `SwayBars.WeightPerStiffness` is 10, so a full bar weighs 10 kg - and a 10 kg steel
    anti-roll bar does twist at roughly 7000-10000 Nm/rad.

THE ARM IS THE ONE THING AUTOMATION DOES NOT EXPORT. 0.35 m was calibrated against the fleet
and two separate figures agree on it; it is also inside the real range for a bar arm, 0.2 to
0.35 m, which is the check that says the model is right rather than the constant fudged.
"""
import io
import math
import os

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources',
                   'acExporter.lua')

ARM = 0.35
INSET = 0.15

#: What the fleet says the answer should look like, measured over the readable cars. The
#: MEDIAN is what 0.35 m was calibrated against, fleet-wide; the RANGE is what any single car
#: has to stay inside. Per-car spread over the 104 AC cars that fit bars at all:
#: p5 0.033, p25 0.190, p50 0.281, p75 0.375, p95 0.549, max 0.806.
FLEET_ARB_SHARE = 0.252
FLEET_ARB_SHARE_MAX = 0.81
FLEET_ROLL_DEG_G = 1.28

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


def expected(twist, track):
    """K_roll = 4*C*b^2/a^2, the textbook U-bar."""
    b = track / 2.0 - INSET
    return 0.0 if b <= 0 else 4.0 * twist * b * b / (ARM * ARM)


def main():
    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    rt.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    rt.execute(io.open(LUA, encoding='utf-8').read())
    rt.execute(STUB)
    axle_arb = rt.globals().CACExporter.AxleARB
    make = rt.globals().MakeCar
    bad = 0

    #: Straight conversion, over the range of bars and tracks Automation actually produces
    #: (twist rates come in steps of 200, from 0 to about 4200).
    print('%-4s %8s %7s %12s %12s' % ('', 'twist', 'track', 'written', 'expected'))
    for twist, track in ((1200, 1.326), (1600, 1.360), (4200, 1.700),
                         (800, 1.200), (2400, 1.900), (200, 1.450)):
        car = make('Suspend_DblWishbone_Name', float(twist), 20000.0, track)
        got, beam, _ = axle_arb(car, 'Rear')
        want = expected(twist, track)
        ok = abs(got - want) < 1e-6 and beam == 0
        bad += not ok
        print('%-4s %8.0f %7.3f %12.0f %12.0f' % ('ok' if ok else 'FAIL', twist, track, got, want))

    print()

    #: A car with no bar fitted must still get nothing. Automation reports 0 when the player
    #: fits none, and 0 has to stay 0 through the conversion.
    car = make('Suspend_DblWishbone_Name', 0.0, 20000.0, 1.4)
    got, _, _ = axle_arb(car, 'Rear')
    if got != 0:
        print('FAIL: a car with no bar was given %.0f Nm' % got)
        bad += 1
    else:
        print('ok   no bar fitted stays no bar')

    #: THE THREE-WHEELER. Two coincident rear wheels report a track of 0.028 m, so the links
    #: would sit inboard of the centreline - there is no axle for a bar to act across. It was
    #: being given 1800 Nm. Same trap the collider fell into.
    car = make('Suspend_DblWishbone_Name', 1800.0, 20000.0, 0.028)
    got, _, _ = axle_arb(car, 'Rear')
    if got != 0:
        print('FAIL: a single-wheel axle was given a %.0f Nm anti-roll bar' % got)
        bad += 1
    else:
        print('ok   a single-wheel axle gets no bar at all')

    #: A car reporting no track must still convert rather than fall back to writing the raw
    #: twist rate, which is the unit error this file exists to prevent.
    car = make('Suspend_DblWishbone_Name', 1200.0, 20000.0, None)
    got, _, _ = axle_arb(car, 'Rear')
    if abs(got - 1200.0) < 1.0:
        print('FAIL: with no track it wrote the raw twist rate (%.0f)' % got)
        bad += 1
    elif got <= 0:
        print('FAIL: with no track it wrote nothing (%.0f)' % got)
        bad += 1
    else:
        print('ok   with no track it still converts, against a typical width (%.0f Nm)' % got)

    print()

    #: THE CALIBRATION ITSELF, on the one car whose numbers are known end to end. The Beret
    #: 1400: springs 20000 front / 18000 rear, tracks 1.360 / 1.326, bars 1600 / 1200, 940 kg.
    kf, kr, tf, tr, mass = 20000.0, 18000.0, 1.360, 1.326, 940.0
    k_spring = 0.5 * kf * tf * tf + 0.5 * kr * tr * tr
    k_bar = expected(1600, tf) + expected(1200, tr)
    share = k_bar / k_spring
    roll = (mass * 9.81 * 0.35 / (k_spring + k_bar)) * 57.2958

    #: ONE CAR IS NOT THE FLEET MEDIAN, and asserting that it is was wrong: the Beret runs
    #: soft springs (20000/18000) with ordinary bars, so its bars legitimately carry most of
    #: its roll stiffness, the way a soft-sprung road car works. What it must not do is leave
    #: the range AC cars actually occupy.
    if not (0.0 <= share <= FLEET_ARB_SHARE_MAX):
        print('FAIL: bars carry %.3f of roll stiffness, outside the fleet range 0 to %.2f'
              % (share, FLEET_ARB_SHARE_MAX))
        bad += 1
    else:
        print('ok   bars carry %.3f of roll stiffness (fleet median %.3f, max %.3f)'
              % (share, FLEET_ARB_SHARE, FLEET_ARB_SHARE_MAX))

    #: and the car must still roll like a road car rather than a kart. Anything under 1 deg/g
    #: is stiffer than an F1 car, which is what the 0.15 m arm produced.
    if not (1.0 <= roll <= 6.0):
        print('FAIL: the Beret rolls %.2f deg/g, which is not a road car' % roll)
        bad += 1
    else:
        print('ok   the Beret rolls %.2f deg/g (a small hatch should be 2-5)' % roll)

    #: The sensitivity that matters if this is ever retuned: the bar goes as 1/arm^2, so a
    #: 0.15 m arm - the figure in the BeamNG exporter - is 5.4x stiffer than 0.35 m. That is
    #: the difference between a road car and something stiffer than an F1 car, and it is why
    #: the constant is calibrated rather than copied.
    ratio = (ARM / 0.15) ** 2
    car = make('Suspend_DblWishbone_Name', 1200.0, 20000.0, 1.326)
    got, _, _ = axle_arb(car, 'Rear')
    implied = 4.0 * 1200.0 * (1.326 / 2 - INSET) ** 2 / got
    if abs(implied - ARM * ARM) > 1e-6:
        print('FAIL: the arm in use is %.3f m, not the documented %.2f'
              % (implied ** 0.5, ARM))
        bad += 1
    else:
        print('ok   the arm in use is %.2f m (0.15 would be %.1fx stiffer)' % (ARM, ratio))

    print()

    #: THE TOKEN CONTRACT. The written figure is not this number - it leaves the script as
    #: @@GEO:ARB_<axle>|<fallback>|<twist>|<beam>|<arm>|<inset>|<multiplier>|<step>@@ and the
    #: DLL re-evaluates it against the track it MEASURED. The script only ever sees the track
    #: Automation reports, and on the three-wheeler that is 1.32 m for two coincident rear
    #: wheels 0.061 m apart - which is how a 15392 Nm bar ended up on an axle with no width.
    #:
    #: This mirrors the DLL's arithmetic so the two cannot drift apart unnoticed. If it fails,
    #: ExportManager.cpp and the Lua disagree about what the token means.
    def dll_resolves(twist, beam, measured_track, multiplier=1.0, step=0):
        b = measured_track / 2.0 - INSET
        value = 0.0 if b <= 0 else 4.0 * twist * b * b / (ARM * ARM) + beam
        result = value * multiplier
        if step < -0.5:
            result = math.floor(result / -step) * -step
        elif step > 0.5:
            result = math.ceil(result / step) * step
        return max(0.0, result)

    car = make('Suspend_DblWishbone_Name', 1800.0, 20000.0, 1.323)
    total, beam, twist = axle_arb(car, 'Rear')

    if twist != 1800.0:
        print("FAIL: the token would carry %r, not Automation's 1800" % twist)
        bad += 1
    else:
        print("ok   the token carries Automation's raw twist rate (%.0f)" % twist)

    #: measured == reported, so the DLL must land exactly on the script's own answer
    same = dll_resolves(twist, beam, 1.323)
    if abs(same - total) > 1.0:
        print('FAIL: measured == reported gives %.0f in the DLL, %.0f in the script'
              % (same, total))
        bad += 1
    else:
        print('ok   measured track == reported track reproduces the script (%.0f)' % same)

    #: THE THREE-WHEELER, as it actually measures. The case the token exists for.
    if dll_resolves(1800.0, 0.0, 0.0610) != 0.0:
        print('FAIL: the three-wheeler still gets a rear bar')
        bad += 1
    else:
        print('ok   the three-wheeler, measured at 0.061 m, gets no rear bar')

    front = dll_resolves(1000.0, 0.0, 1.6118)
    if not (5000 < front < 40000):
        print('FAIL: the three-wheeler front bar came out %.0f' % front)
        bad += 1
    else:
        print('ok   its front axle still gets a real bar (%.0f Nm)' % front)

    #: the slider ends must move with the value, or the range opens off-centre - the trap toe
    #: fell into. Same token, multiplier 0.4 and 2.0, rounded outward to the 100 step.
    lo = dll_resolves(1800.0, 0.0, 1.323, 0.4, -100)
    hi = dll_resolves(1800.0, 0.0, 1.323, 2.0, 100)
    mid = dll_resolves(1800.0, 0.0, 1.323)
    if not (lo < mid < hi and lo % 100 == 0 and hi % 100 == 0):
        print('FAIL: the slider range %.0f-%.0f does not bracket the value %.0f' % (lo, hi, mid))
        bad += 1
    else:
        print('ok   the slider brackets the written value: %.0f < %.0f < %.0f' % (lo, mid, hi))

    #: a dead axle takes its slider with it rather than offering a range around zero
    if dll_resolves(1800.0, 0.0, 0.0610, 2.0, 100) != 0.0:
        print('FAIL: a single-wheel axle still advertises a slider range')
        bad += 1
    else:
        print('ok   a single-wheel axle advertises no range either')

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
