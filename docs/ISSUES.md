# Possible issues

Everything that looked wrong during a complete read of the source on 2026-09-13, grouped by the part of the code it was found in. These are leads, not confirmed bugs: each was found by reading, not by running, so check the cited line before acting on one. Some may already be intended behaviour.

Confidence after each item: **H** = read directly in the code, **M** = depends on an assumption about AC, CSP or the rest of the code, **L** = low impact or speculative. Line numbers are from 2026-09-13 and will drift. Items tagged **fixed** were changed in the code later the same day; they have not been checked in game yet.

## The Lua script, lines 1-4250 (engine, drivetrain, props, electric)

### Numeric or model inconsistencies
1. **`acExporter.lua:171` vs `:155-167` (H).** `TOE_REFERENCE = 0.1332`, but the whole comment justifies a 0.25 reference length measured on the first car, and the value is never explained. Either the comment is stale (recalibrated without documenting it) or the constant is wrong. With 0.1332, 1.5° gives 0.00349, which CM would show as about 0.8° if the 0.25 geometry holds.
2. **`acExporter.lua:2740` vs `:2935` (M).** The power peak is 0.65 (`ELECTRIC_POWER_POINT = 0.65*0.641`) when solving peak torque, but `powerRpm = 0.62*maxRpm` is reported and used for shift points and the graph. Between grid points the interpolated power peaks near 0.625 at 0.4172 vs 0.41665. That's a 0.1% power difference, so it's cosmetic, but it's two definitions of one quantity.
3. **`acExporter.lua:2897-2903` with `:2829-2830` (H).** The regen power cap never binds with current constants. `ceiling/peakTorque = 1.1 x 0.41665 = 0.458`, which is always above `0.43`, so `ElectricRegenTorque` is effectively `0.43 x peakTorque` for every car. The clamp is dead code unless the curve or constants change.
4. **`acExporter.lua:3644` (H).** The `ElectricCeilingNote` warning (`fraction < 0.66`) can never fire with the current curve: ceiling power / peak = 0.308/0.41665 = 0.739 for every motor. It was written for the old honda_e curve (16%).
5. **`acExporter.lua:3198-3199` (H).** The EV engine.ini comment says "The curve shape is measured from the one readable electric car in the installed library". That's stale: the curve is now built from the performance-EV median of about 10 cars (2690-2727).
6. **`acExporter.lua:3815-3817` and `:3832-3834` (H).** The `!ev2!` comments and the text written to drivetrain.ini say first gear "runs out at half top speed" and the "launch twice as strong". With `ELECTRIC_GEAR_STEP = 1.7` it runs out at 1/1.7 = 59% of top speed with +70% launch. Stale from step 2.0, and it's user-visible in the generated file.
7. **`acExporter.lua:4000-4005` (H).** The comment says a `!ev!` car "keeps the gearbox Automation designed for it, with ordinary small steps", but since 3771-3800 `!ev!` is a single gear. Stale.
8. **[FIXED 2026-09-16]** **`acExporter.lua:4168-4171` (M).** "After an upshift the motor sits at just under half revs": with step 1.7 it sits at 0.97/1.7 = 57%. Stale from step 2.0; the chosen DOWN (0.351) still avoids hunting.
  *Comment corrected while the shift points were being shared with ai.ini.* The electric down point is documented beside `ELECTRIC_TORQUE_RPM_FRACTION`: 0.54 x 0.65 = 35% of the ceiling, against the 57% an upshift lands at.
9. **`acExporter.lua:3085-3086` (H).** The comment "the rear brakes give a little back" sits over `BRAKE_REAR_CORRECTION=0`, which gives nothing back. Comment and value disagree.
10. **`acExporter.lua:3706-3711` (L).** Two stacked comments: "Sized to the motor with the same margin" and then "Sized so it can never be the limit", with a 3.0x factor that isn't "the same margin" as anything. Leftover from an edit.
11. **[PARTLY FIXED 2026-09-16]** **`acExporter.lua:3751` vs `:3600` (M).** Two copies of the CVT rule. `isCvt` only checks `"CVT"` in Type.Name, while `GearboxKindOf` also accepts `"Continuous"`. If Automation's key is `GearboxType_Continuous_Name` (the actual CVT key isn't confirmed in the comments), the car would be classed `cvt`/automatic with 100 overrev but get NO ratio expansion (a 2-speed box, the original bug), no 30 ms shift, 0.30 s gas cutoff, and no CVT autoshift. This is exactly the "two copies of a rule" trap the file warns about elsewhere.
  *The gas cutoff now goes through `GasCutoffTime`, keyed off `GearboxKindOf`, for both drivetrain.ini and ai.ini* - so a "Continuous" box would at least get the CVT cut. `isCvt` still tests "CVT" alone for the ratio expansion. Real CVT cars carry "CVT" and were confirmed in game, so this only matters for a name nobody has seen.
12. **`acExporter.lua:3728` and `:3737` vs `:236-285` (M).** drivetrain.ini's header prints efficiency from `GetCarParameters().DriveTrainLosses`, while power.lut uses `TrimInfo.Results.DriveTrainLosses` or `GetDrivetrainLosses()`. The comment at 226-227 says "Two files, one quantity, two numbers" was fixed, but the drivetrain file still reads a third source. They may be equal in practice. The printed note "already accounted for in the wheel torque AC derives" is also misleading: the exporter scales power.lut, AC derives nothing.
13. **`acExporter.lua:1100` vs `:3251` vs `:4090` (L-M).** Inconsistent limiter source order. engine-sim prefers `ModelInfo.RPMLimit` then `Results.MaxRPM`; engine.ini uses `Results.MaxRPM` only; drivetrain uses `MaxRPM` then `RPMLimit`. Idle fallbacks also differ: 800 (1101), 1000 (3255), 900 (4092). If RPMLimit ≠ MaxRPM, the engine-sim redline and the AC LIMITER disagree.
14. **[NOT A BUG]** **`acExporter.lua:3883` (M).** `GEAR_R = -ratios[1]`. For `!ev!` that's the single TALL gear (e.g. about 1.0-1.5), so reverse is extremely tall. For CVT it's the lowest ratio, which is fine.
  *Intended, and tested.* A single-gear electric car has no reverse gear: it reverses by running the motor backwards through its only ratio, with full torque from standstill. `test_electric.py` pins that reverse equals the drive gear on purpose.
15. **[FIXED 2026-09-16]** **`acExporter.lua:3724-3726` (M).** An unknown differential name silently becomes a 45% geared LSD. The comment at 3518-3524 documents that this exact fallback hid a bug on 5 of 14 cars. Centre diffs fall back to the car's own diff, but the main diff falls back to an invented LSD; open would be the conservative choice. The two fallbacks are inconsistent.
  *One lookup, `DiffSettingsFor`, used by drivetrain.ini and setup.ini, falling back to OPEN.* Worse than stated: setup.ini had its own lookup with NO fallback, so an unknown name got a 45% lock in drivetrain.ini and no slider to remove it. All seven real names are mapped, so it is latent; an unknown name now says NOT RECOGNISED in the file. `tools/test_diff.py` runs both builders on every real name and one invented one.
16. **`acExporter.lua:3702-3719`, `:4075-4079`, `:4109-4112` with `:3180-3182` (L).** If a car is tagged `!ev!` but `Results.PeakPower` isn't positive, `ElectricMotor` returns nil. engine.ini then falls through to the COMBUSTION path, but drivetrain.ini still applies electric clutch settings (`FORCED_ON=1`, band 10/100, no shifter) to the combustion gearbox. The result is a mixed car.
17. **`acExporter.lua:4187-4191` (L).** The CVT autoshift reads `GEARING.ratios[1]/[2]`, but `GEARING.ratios` only holds numeric entries while `[GEARS]` uses `#ratios` for COUNT. If a ratio were non-numeric, COUNT and the GEAR_i numbering would disagree (GEAR_i indices would skip). Unlikely with GetRealGearRatios.

### Stale or misplaced comments (documentation hygiene)
18. **`acExporter.lua:80` (H).** The `NumberOr` doc line ("Returns fallback unless value is a usable number") sits on top of the CVT comment block, about 100 lines from `NumberOr` at 183.
19. **`acExporter.lua:908-913` (H).** The IntakeRestriction doc comment is separated from its function (1039) by the whole spring-progression block (914-970) and the carb block. SpringProgression itself (a suspensions.ini feature) lives in the engine-sim section.
20. **`acExporter.lua:1822-1842` (H).** The "counts instances, not definitions" mirror-instance comment sits above `CentreOfGravityHeight` (1843+), and it describes the instance-counting approach that `:1913-1930` says "cannot work". Stale and misplaced.
21. **`acExporter.lua:1913-1966` (H).** Three unrelated comment blocks (list position, fixture pivot fields, AC_MIRROR paint) are stacked above `PaintedFixturePositions`. The pivot and position blocks belong to `PropFixturePivot` (2050) and `PropMeshIndex` (2096).
22. **`acExporter.lua:2207-2208` (H).** A fragment "THE STEERING WHEEL, if this car declares one. Only `steering` is understood" sits above `PropMarkers`, which handles gauges, spinners and wing too. Stale.
23. **`acExporter.lua:2421-2431` and `:2468-2478` (H).** The analog instruments header says `ZERO = -STEP x low`, and the second block says "ZERO is the UNCONVERTED step against the marker's own minimum". Both are superseded by 2479-2485 ("ZERO IS 0") and the code (ZERO=0 or -step x 1 bar for turbo).
24. **`acExporter.lua:2784-2787` (H).** The `ELECTRIC_QUIET` (sound) comment and constant are wedged into the middle of the inertia comment (2760-2783 then 2789).
25. **`acExporter.lua:2942-2943` (H).** The `ElectricMotorPoints` doc lines sit above `ElectricCeilingPowerFraction` (2956); the function itself is at 2982.
26. **`acExporter.lua:3967-3971` (H).** "Slow the shifts right down ... A floor rather than a fixed figure" contradicts the next paragraph ("THE 500 ms FLOOR IS GONE") and the code. `:3963-3964` also says the CVT "only reaches its cutoff handling", but CVT has its own cutoff branch (4210) and still gets OVERREV=100. `:3994-3995` refers to "leaving it at 500" and "nine slurred changes", both stale (no floor, 14 gears).
27. **`acExporter.lua:3419-3464` (M). fixed 2026-09-15, confirmed in game.** The COCKPIT_ADJUSTABLE comment argued both ways and a future reader couldn't tell which conclusion was current. Settled: both readings were incomplete. The knob alone does start at zero boost, and `[ENGINE_DATA] DEFAULT_TURBO_ADJUSTMENT` (0-1) is what sets its starting position. Both are now written, the default at 1, and the comment records the measurement instead of the argument.
28. **`acExporter.lua:305-306` (M).** "every access here goes through pcall instead", but in game SafeCall has no pcall (21-29), so `Peek` protects nothing against a userdata index error. The comment overstates the protection.
29. **`acExporter.lua:71-72`, `:2799-2801` vs usage (H).** Comments claim "math is not proven to exist in the sandbox", yet this range calls `math.tan` (179), `math.floor` (375), `math.sqrt` (519, 4191), `math.fmod` (1207), `math.abs` (1227). It also uses `table.sort` (665), `ipairs` (1027), `string.find/match/gmatch`, `tonumber`, and the `:lower()` method (3386), none of which are in the header's "confirmed present" list (6-9). Either the header list is stale (likely, since these paths run in game) or several paths are one missing library away from killing the export. The ElectricInertia comment also says SquareRoot is "a thousand lines further down"; it's at 4478, about 1680 lines.
30. **`acExporter.lua:638` vs `:629` (L).** "Our median sat below that fleet's FIFTH percentile", but the table only gives p10 (7.14), and the clamps are described as p10/p90. Minor wording inconsistency.
31. **`acExporter.lua:1553` and `:1571-1573` (L).** Historical figures (120 L, 58% outlet, "30 + 15x") describe superseded formulas. Fine as history, but easy to misread as current.
32. **`acExporter.lua:1-4` (L).** The file header "Steps 3-4: engine, drivetrain, brakes, electronics" undersells what the file now does (engine-sim, props, EV, suspension, ...).

### Dead code, structure, scope
33. **`acExporter.lua:2181-2204` (H).** `SteeringAxisSign` is a local function that is never called anywhere in the file (grep: only the definition). Its logic is duplicated inline in `PropMarkers` (2268-2282). Dead code.
34. **`acExporter.lua:2096-2108` (M).** `PropMeshIndex` just returns its input when the fixture exists, so `marker.mesh` and `marker.position` are the same number. The name suggests a mesh index and invites misuse. It's kept for API shape only.
35. **Globals (H).** Many helpers are globals instead of locals: `SpringProgression` (956), `FuelSystemIsCarburetted` (1025), `CentreOfGravityHeight` (1867), `PaintedFixturePositions` (1969), `MirrorFixturePositions`, `PropFixturePivot`, `PropMeshIndex`, `FixtureTypeList`, `PropMarkers`, `PROP_GAUGES`, `TURBO_GAUGE_REST_BAR`, `AnalogInstrumentsIni`, `PROP_SPINNERS`, `ExtraAnimationsIni`, `PropGaugeFor`, `SteeringMeshIndex`, `ElectricGearingMode`, `CarIsElectric`, `ElectricInertia`, `ElectricRegenTorque`, `ElectricCeilingPowerFraction`, `GearboxKindOf`, `ElectricCeilingNote`, `GEARING`. That's inconsistent with the `CACExporter.` namespace and the local helpers. Risk (L-M): collisions in Automation's shared Lua state with other exporters, and a stale `GEARING` if call order changes.
36. **`acExporter.lua:3657`, `:3861-3870` (M).** `GEARING` couples BuildDrivetrainIni to BuildSetupIni through hidden global state. If drivetrain returns nil via `SafeCall` erroring, or the call order changes, setup reads the reset/empty state (it's guarded at 8534). The design is documented but fragile.
37. **`acExporter.lua:2334` (L).** `PropMarkers` references global `PROP_SPINNERS`, which is defined later at 2558. That's fine at runtime (resolved at call time), but calling PropMarkers during chunk load would error.
38. **Top-level local count (L).** 115 top-level `local` declarations in the whole file (45 in this range). LuaJIT/Lua cap a function, including the main chunk, at 200 locals. There's headroom, but continued growth of `local CONSTANT` lines will eventually fail to compile the chunk, and every file would be lost.
39. **`acExporter.lua:2637-2649` (L, perf).** `SteeringMeshIndex` re-parses all markers and re-walks fixtures on every call; `PropMarkers` is probably called several times per export. Performance only.
40. **`acExporter.lua:60-68` (L, perf).** JoinLines concatenates quadratically. With about 700-line files it's fine.

### Risky assumptions
41. **`acExporter.lua:2241` (M).** Marker fields are split with `gmatch("([^,]+)")`, which SKIPS empty fields. A marker like `~prop:5,rpm,,4.5,0,...~` would shift every later field (min/max read from the wrong slots). There's no field-count validation.
42. **`acExporter.lua:2297` (L).** After each marker the search resumes at `to + 1` (inside the marker), not after `close`. That's harmless unless marker text itself contains `~prop:`.
43. **`acExporter.lua:2323-2369` (L).** Spinner slots are claimed even when `marker.mesh == nil` (the wing path checks mesh, the spinner path doesn't). A bad-position spinner consumes `SPIN_RPM`, ExtraAnimationsIni skips it (mesh nil), and the next valid one becomes `SPIN_RPM_2` with no `SPIN_RPM`. Probably harmless if DLL and ini both use the marker's slot, but slots are wasted against the cap of 6.
44. **`acExporter.lua:2444-2534` (M).** Two markers for the same gauge function (e.g. two `rpm` needles, or `rpm` + `rpmtacho`) each write a `[RPM_INDICATOR]` section with the same `OBJECT_NAME=ARROW_RPM`. Duplicate INI sections: AC will use one or merge them, and the second needle never moves. Spinners got numbered slots for exactly this; gauges didn't.
45. **`acExporter.lua:337` (M).** `BoostCurve` counts `pairs(map)` entries and takes `map[rows]` as full throttle. That assumes a dense 1-based array. A 0-based binding (0..100) gives `map[101] = nil`, so the car is silently exported naturally aspirated ("no full-throttle row"). Measured as working on a real export, so low practical risk.
46. **`acExporter.lua:369-383` (M).** Boost is resampled by index, assuming the pressure-map columns and the torque rpm axis span the same rpm range (the comment admits this is unknown). The power is exact regardless; only spool position can shift.
47. **`acExporter.lua:466-501` (L).** The FitTurbo gamma grid starts at 1.0, so a curve that truly fits gamma < 1 can only be approximated by a low REF. The comment accepts this. The local named `error` shadows Lua's global `error()` inside the loop (harmless today). Cost is about top/100 x 77 x N points per export (about 370k iterations at 8000 rpm), acceptable.
48. **`acExporter.lua:242` (L-M).** `GetDrivetrainLosses` is called unconditionally, even when `TrimInfo.Results.DriveTrainLosses` is already valid. In game an error there would kill the export (SafeCall has no pcall). It's presumably proven, but it's a call that isn't needed in the common case.
49. **`acExporter.lua:733`, `:716` (L).** The comment says the crank is a disc "at its throw", but a fixed 0.04 m radius is used instead of the real stroke/2, which is available elsewhere. The flywheel radius 0.11 m is also an unsourced magic number.
50. **`acExporter.lua:1144-1146`, `:1253-1262`, `:1381-1382`, `:1437-1465`, `:1734-1745` (M, magic numbers).** Many engine-sim constants have no stated source: 0.29/0.20 runner volumes, 12/9 cm2 runner areas, 83.6 mm reference bore, starter torque, crank mass formula, fixed crank `moment_of_inertia 0.22986844776863`, piston/rod mass formulas, `max_clutch_torque 300 lb_ft`, drag 0.32, frontal area, tyre radius 0.31, rolling resistance 200, and a single fixed cam lobe profile for every engine. These affect sound only, but they aren't calibrated.
51. **`acExporter.lua:1706-1712` (L).** The ignition timing curve is only sampled 0-7000 rpm, while `redline`/`rev_limit` can be up to ~10000+. engine-sim will clamp or extrapolate above 7000; high-revving engines may get wrong advance.
52. **`acExporter.lua:1150-1152` (L).** If `cylinders < banks`, banks is set to 1 but `layout` stays "V" with its bankAngle. The bank-1 path then ignores bankAngle, so it works, but the header/report still say V. `EngineLayout` detects boxers only by "Boxer"/"Flat" in the block name; the actual Automation key isn't cited as seen, so a boxer with another key and 2 banks would be treated as a V with the angle parsed from `V(%d+)` or defaulted to 90.
53. **`acExporter.lua:1747-1767` (L).** The engine-sim transmission uses raw `Gearbox.GearRatios`. For a CVT that's the 2-number span, and for EVs the discarded combustion gearbox. It only affects engine-sim's dyno/vehicle, not AC.
54. **`acExporter.lua:1267` (L).** `CarInfo.PlatformInfo.Name` is read as a nested table field. The comment at 1421-1426 shows ModelInfo.Name is a plain string, so a similar shape mismatch here would only print "nil" in a comment line.
55. **`acExporter.lua:1881-1895` (L).** The CG loop is wrapped in SafeCall "for protection", but in game it's a bare call, so `counted` is always true and any error propagates. The comment at 1850 describes a WeightDistribution cross-check that the code does not perform at runtime.
56. **[CLOSED 2026-09-16 - CONFIRMED IN GAME]** **`acExporter.lua:117` (M, explicitly flagged in code).** `CVT_GEARS = 14` is unverified. If AC caps gear count below 14, every CVT car fails to load.
57. **`acExporter.lua:949-953` (L, flagged in code).** `Springs_Hydropneumatic` and `Springs_Air` keys are guesses. `FuelSystemIsCarburetted`'s "Carb" (1030) is also inferred. Both fail safe.
58. **`acExporter.lua:4037-4039`, `:4159`, `:4201` (L, magic numbers).** `VALID_SHIFT_RPM_WINDOW=1000`, `CONTROLS_WINDOW_GAIN=0.4`, gearbox `INERTIA=0.02`, `LEVEL=0.8`, `SLIP_THRESHOLD=0.95`, automatic `GAS_CUTOFF_TIME=0.30` and `OVERREV` 100/200 have no fleet measurement cited, unlike their neighbours. `RPM_WINDOW_K=100` is also uncited.
59. **`acExporter.lua:3083` (L).** `MAX_KJ_PER_LAP=10000000000000` (1e13) is a huge integer literal in an ini. AC may parse it as float or overflow an int. The ERS delivers zero torque anyway, so impact is likely nil.
60. **`acExporter.lua:2794-2797` (L).** `ElectricInertia` indexes `motor.peakPowerKw <= 0` after only checking that `motor` is a table. A table without the field would throw (nil comparison). Only ElectricMotor output reaches it today.

## The Lua script, lines 4200-end (brakes to DoExport)

### Bugs / behavioural risks
1. **[FIXED 2026-09-16]** `acExporter.lua:8980-8983` — drs.ini is written only when the car has an active wing but
   `ActiveAeroStates` is nil; in exactly that case WING_2 uses the flat `aero_unit.lut`, so
   `MODE=ANGLE, ANGLE=0` changes nothing and the DRS button is inert. (M-H)
  *drs.ini is no longer written.* Confirmed by reading: in the only case it was written, the rear wing points at aero_unit.lut, a flat 1.0 at every angle, so `ANGLE=0` looked up the same value and the button did nothing. Making it work would mean inventing how far the wing moves. No exported car had one; the DLL already sweeps a stale data/drs.ini. `DrsIni` is kept, marked not called, as the only specification of the format.
2. **[FIXED 2026-09-16]** `acExporter.lua:8775-8796` vs `:5901-5972` — setup damper range uses a different rate fallback chain
   (CaseA → `DamperStiffness` → 2500) and CaseA wheel weights WITHOUT the ≤100 N mass-split fallback
   BuildSuspensionsIni applies; when CaseA is missing the written value is scaled but the range is not,
   reintroducing the "pinned slider" bug the comment says was fixed. (M)
  *Both files now read `DamperInputs`.* Confirmed and measured: run against the code before the fix, a car without CaseA wrote a front bump of 2546 against a slider running 400 to 1600 - 179% along, unreachable from the setup screen. Now 59%. `tools/test_dampers.py` runs both builders with CaseA, without it, and without DamperStiffness either. Note the RATE half of this changes nothing in practice: the damping-ratio scale cancels the input rate, so DamperStiffness and 2500 write the same damper. The corner weight was the fix.
3. **[NOT A BUG (primary path)]** `acExporter.lua:5316-5330` — DamperScale uses total corner weight (CaseA `WheelWeight`, which the
   comment at `:5963` says includes 65–76 kg unsprung) as the mass for critical damping instead of
   sprung mass, overstating critical damping and so the damper level. (L-M)
  *CaseA WheelWeight is SPRUNG weight, measured.* On the Beret 1400 the four WheelWeights sum to CaseA TotalWeight, 786.5 kg, on a 940 kg car; CaseA's own unsprung-to-sprung ratios account for the 148.8 kg difference to within half a per cent. So critical damping already used sprung mass. The comment this lead came from said splitting the mass "ignored unsprung mass", which is backwards - it was corrected. The no-CaseA FALLBACK did use total mass, and now subtracts the hubs to mean the same thing.
4. `acExporter.lua:5881-5883` + `:6002` — early `return nil` happens before `ROD_LENGTH_METRES` is
   assigned, so a failed suspension build leaves the previous export's (or default) rods for setup.ini;
   unlike `GEARING` (`:3660`) it is never reset per export. (L)
5. `acExporter.lua:8735-8751`, `:8695`, `:8666` — slider MIN is snapped to the step grid but the value
   written in suspensions.ini (rod in 0.1 mm, wheel rate in N/mm, toe clicks) generally is not on
   `MIN + k·STEP`, so AC may snap the car by up to one step once a setup is saved. (L)
6. **[FIXED 2026-09-16]** `acExporter.lua:8373-8379` — AI `GAS_CUTOFF_TIME` is 0.300 for every non-CVT box including manuals,
   while drivetrain.ini gives manuals 0.19 (`:4215`); inconsistent shift behaviour between player
   auto-shifter and AI. (L)
  *One `GasCutoffTime` for both files: manual, sequential and dual clutch 0.19, automatic 0.30, CVT 0.03.* The same ai.ini check found two more, both fixed: `AERO_HINT` was 0 or 1 on a downforce threshold, but it is a multiplier - 83 of 104 library cars write exactly 1.0, winged or not, and only 2 write 0 - so 14 of 35 exports told the AI to ignore their downforce; and an electric car's AI shifted on the petrol engine (RaceBweb EV: 9800 on a 14286 motor, against the auto-shifter's 13857), and now takes both points from the auto-shifter. `DOWN=80` was checked and is right: all 42 VERSION=4 cars write a percentage. `tools/test_ai.py` runs ai.ini and drivetrain.ini on the same car and requires agreement.
7. **[FIXED 2026-09-16]** `acExporter.lua:9457-9461` — dash_cam.ini uses the bounding-box eye guess (0.20·width, 0.80·height)
   while car.ini DRIVEREYES is a GEO token carrying Automation's own camera (comment `:4726` says the
   guess was wrong on the test car). (M)
  *dash_cam.ini now goes through the same EYE tokens as DRIVEREYES, with a new DASH_CAM_Z = eye Z + 0.15.* Worse than stated: the "guess" never ran - all 34 exports carried the identical fallback 0.32, 0.95, 0.07. Measured across 123 library cars, a dash camera sits at the eye sideways and in height (median difference 0.000 on both) and 0.152 m forward. The median correction on our cars is 33 cm. Note QFC39 Mahoso: its Automation driver camera, which the dash camera now inherits, sits 2.5 m behind the midpoint - worth a look in game.
8. **[OPEN - PREMISE WRONG, REAL ISSUE CONFIRMED, NOT FIXED]** `acExporter.lua:9425-9427` — driver3d `STEER_ANIMATION LOCK=200` is a constant while car.ini
   STEER_LOCK varies 120–540 (and via UI); driver hands will not match the wheel. Also
   `[MODEL] POSITION=0,0,0` regardless of car. (L-M)
  *LOCK should NOT follow STEER_LOCK.* Only 20 of 145 library cars have them equal, and cars sharing a byte-identical steer.ksanim keep the same LOCK whatever their lock - both S2000s, STEER_LOCK 414 and 468, write LOCK=360. LOCK belongs to the animation. *The real problem:* our cars ship NO animations/steer.ksanim at all, while all 124 library cars with a driver3d.ini ship their own and no fallback exists anywhere in the install - so the hands very likely do not animate. **CONFIRMED IN GAME 2026-09-16: the hands do not move.** *Copying the donor's steer.ksanim was considered and NOT done.* A .ksanim stores full bone transforms per frame, so playing the donor's would snap the arms and hands to where the donor's driver sat - overriding driver_base_pos.knh, including any pose set with the acTweaker Driver app. A better route, if this is picked up: GENERATE steer.ksanim from the car's own base pose, turning the hand and forearm bones about the steering wheel's axis, with LOCK set to the angle it was generated for. The writer already produces .ksanim files for the moving wing and props (WriteKsAnim), so the format is in hand; the unknown is which bones to turn and by how much.
9. `acExporter.lua:11218` — `AC_EngineLitres` reads `TrimInfo.Results.Capacity`, whereas
   `ChargerFacts` (`:7994-7996`) warns the engine capacity lives on `ModelInfo.Capacity` and the other
   path "silently returned zero"; possibly wrong source for sound-bank selection (first half `:1122`
   also uses the TrimInfo path, so it may be a different, valid field). (L-M)
10. `acExporter.lua:7514-7521` + `:7470-7480` — controllers stack additively, so coasting through a
    corner (throttle closed 10 + LATG 10 = 20°) interpolates halfway to the BRAKING drag/downforce
    state; an unmodelled air-brake effect mid-corner. (L)
11. `acExporter.lua:7780-7788` — cross-check divides by `frontCl + rearCl`; an active-aero car with
    zero downforce prints NaN/inf in the comment (harmless text). (L)
12. `acExporter.lua:6177-6194` — SHORT_NAME collisions: MedComp and SportComp both "SP"; SemiOffRoad and
    AllTerrain both "AT"; vintage Rally "VR" equals Cross-Ply Race "VR". ai_tyres.ini is keyed by
    SHORT_NAME; harmless within one car but ambiguous labels in game. (L)
13. `acExporter.lua:6805` — rolling resistance uses the FRONT `u_r` for both axles. (L)
14. `acExporter.lua:6797-6800` — tyres FZ0 uses unclamped `frontFraction` and g = 9.80665, suspensions
    clamps to 0.1–0.9 and uses 9.81; minor inconsistency. (L)
15. `acExporter.lua:5029-5031` — for very large wheels (r ≳ 0.9 m) upperInboard exceeds 0.20 and the
    solved KPI/scrub silently falls back to the old 0.03/0.08 pair that the comment calls wrong (negative scrub). (L)
16. `acExporter.lua:5647-5650` — WBCAR front/rear z spread fixed ±0.10/±0.12 m, not scaled with car size
    (the reach and strut were rescaled for pedal cars; these were not). (L)
17. `acExporter.lua:8816-8826` — diff sliders always named `REAR_DIFF_POWER/COAST`, even for FWD/AWD
    cars; the installed library also uses plain `DIFF_POWER/DIFF_COAST` (42 files) — whether AC maps
    REAR_DIFF_* onto a front diff is unverified. (L)
18. `acExporter.lua:4554-4556` — BodyDimensions rejects cars outside w 1.0–2.6 / l 2.5–6.5 / h 0.8–2.3
    (karts, pedal cars, buses), dropping to the mass-vector box that the comment says is < half the truth
    (only matters if the DLL measurement is missing). (L)
19. `acExporter.lua:9223` + `:9156` + `:10604` + `:8990` — `PropMarkers` is parsed four times per export;
    `:9223` and `SteeringMeshIndex` call it without SafeCall/type check (safe today because it always
    returns a table, `:2223`). Duplication. (L)
20. `acExporter.lua:9001-9002` — spinning props use PeakTorqueRPM as a fixed spin rate; stated
    limitation. (L)
21. **[partly fixed 2026-09-13]** (probes now only run for `!probe!` cars) `acExporter.lua:10081-10085` — probe `string.format("%.0f", last[k])` inside DoExport with no
    protection; a non-number cell in a pressure map would throw and lose the entire export (probe code
    running on every export). (L-M)
22. **[fixed 2026-09-13, not yet checked in game]** (gated behind `!probe!`) The whole API dump/probe block (`:9510-10933`, ~1400 lines) runs on every export and calls engine
    methods (`GetTotalEffectiveArea` ×19 modes incl. "" and NOT_A_MODE, `GetPressureMap`,
    `BuildDownforceGraph(self)`) with SafeCall that cannot catch — a game update that makes any of them
    throw kills every export. (M)

### Dead code / unused
23. `acExporter.lua:8263` `CACExporter.BuildCollidersIni` — never called (acknowledged `:9086`). (H)
24. `acExporter.lua:8420` `SETUP_TABS.aero` — never used. (H)
25. `acExporter.lua:4937` `rideHeight` in BuildCarIni is only used for the `[RIDE]` fallback; the
    `MIN_HEIGHT` it once fed is gone, and the C++ still computes `values["MIN_HEIGHT"]`
    (`ExportManager.cpp:1826`) that no Lua token consumes. (M)
26. `acExporter.lua:10657-10673` — `_G`-based sandbox rows are known artifacts (`_G` nil) but still
    emitted every export. (H)
27. `acExporter.lua:5305` `WHEEL_RATE_OVER_SPRING = 1.0` — intentional no-op placeholder. (H, by design)
28. `acExporter.lua:7236-7244` `ACTIVE_AERO_ACCEL_ANGLE = 0` makes several subtractions no-ops; fine but
    `ActiveAeroLut` first guard point `-30` is below any reachable controller output (all ≥ 0). (L)

### Stale / contradictory comments
29. `acExporter.lua:4476-4477` and `:6269-6270` — claim `math` and `string.find` are not proven in the
    sandbox, yet `math.tan/sqrt/min/max/abs/floor/rad` and `string.find` are used throughout (first
    half `:545` says LuaJIT has math). (H)
30. `acExporter.lua:5106-5123` — says ROD_LENGTH is a mid-range constant 0.05 and that per-axle sag rods
    were the wrong diagnosis; contradicted by `:5130-5163` and `:5975-6005` (rod = 1.11 × sag). (H)
31. `acExporter.lua:5494-5517` "NO STATIC SAG COMPENSATION … the car does not need raising" contradicts
    the rod-equals-sag scheme actually implemented (`:6002`). (H)
32. `acExporter.lua:5257-5264` — orphaned damper-scale comment sits above `WHEEL_RATE_OVER_SPRING`;
    `:5839-5852` "HOW FAR EACH END SETTLES" has no function under it (dangling). (H)
33. `acExporter.lua:5464-5474` — "SOLID AXLES ARE STILL WRITTEN AS DWB" while the function returns
    "AXLE" (resolved later in same comment block, but headline is stale). (H)
34. Rod-to-height ratio quoted three ways: 1.15 mm/mm (`:5986`), 38.7/40 (`:5512`), 49.4–50.4/50 (`:5152`). (M)
35. `acExporter.lua:6412-6414` — old VerticalRate header ("falls with sidewall height … 200-230 kN/m")
    contradicts the new near-constant formula below it. (H)
36. `acExporter.lua:7548-7552` (ActiveAeroRestFraction) and `:9281-9283` — say the animation spans
    "−10 to +20" with rest at 0; constants are now 0/10/30 (fraction still 1/3). (H)
37. `acExporter.lua:7489-7491` — "lifting off returns to zero, which is the resting state"; zero is now
    the throttle/flat state and rest is 10. (H)
38. `acExporter.lua:8976-8978` — says `ANGLE=0` on WING_2 "now means the RESTING state"; with the
    current axis 0 is the flat throttle state again. (M)
39. `acExporter.lua:9086` — "BuildCollidersIni is kept below", but it is defined above (`:8263`). (H)
40. `acExporter.lua:10436-10447` — probe comment says `Diff_Standard_Name` has no DIFF_SETTINGS row and
    falls through to a geared LSD; the table now has that row (`:3543`) as open. (H)
41. `acExporter.lua:10505-10511` — says `PROGRESSIVE_SPRING_RATE` is hardcoded to 0; it now comes from
    `SpringProgression` (`:6020`). (H)
42. `acExporter.lua:10022-10025` — boost probe says power.lut bakes boosted torque flat with no turbo
    model; the first half now builds `[TURBO_0]` from `GetPressureMap` (`:297-327`, `:3317`). (H)
43. `acExporter.lua:10036` — "index through pcall" but there is no pcall. (H)
44. `acExporter.lua:8373` "fourteen CVT steps" and `:8529` "fourteen steps" vs `:4207` "thirteen of them". (M)
45. `acExporter.lua:7849` — PrettyToken example says "Semi Slick" but `TyreType_SemiSlick_Name` becomes
    "SemiSlick" (no underscore between words to replace). (H)
46. `acExporter.lua:5816-5817` / `:9210-9212` — say suspensions.ini gets the rake offset; nothing in
    BuildSuspensionsIni reads `RakeSliderHeight` (any use must be DLL-side via BASEY). (M)
47. `acExporter.lua:4497-4515` — InertiaBox's mass-vector explanation is interleaved with
    BodyDimensions' header, so the tensor comment sits above the wrong function. (L)
48. `acExporter.lua:9385-9397` duplicates the FuelKmPerLitre rationale at `:8027-8039` verbatim-ish. (L)
49. `acExporter.lua:8784-8788` — duplicated comment and a second `local frontSpring/rearSpring`
    re-declaration identical to `:8675-8679` (shadowing, harmless). (H)
50. `acExporter.lua:4870` — `WATTS_PER_KW_TO_BHP` is misnamed (it is bhp per kW); also `WATTS_PER_BHP`
    at `:7107` is used for the same conversion in ui_car (1000/745.7 = 1.341), so two constants for one
    factor. (L)

### Magic numbers with thin provenance
51. `RAKE_CM_PER_UNIT = 1.4` (`:5818`) — calibrated by eye on one truck; 8/11 cars cannot test it. (M)
52. `ACTIVE_AERO_CORNER_FRACTION = 0.45`, `FILTER = 0.93`, and the 10/30 angle scale (`:7237-7250`,
    `:7535`) — judgement, only one active-aero car (GR3) ever tested. (M)
53. Exterior sound anchor 0.47 / floor 0.60 (`:11024-11030`) — three cars. Interior ladder values
    (`:10966-10986`) — judgement. (L)
54. Handbrake margin 1.25, AxlePressure ×11 / ±6 psi, WheelInertia 0.60/0.85 shape factors, icX = −3 m,
    inner pivots 0.22/0.20, ball joints +0.09/−0.10, WBCAR z ±0.10/±0.12, BUMPSTOP_DN 0.07, AI hints,
    steer ratio 14 and the 32°→22° tyre-width rule, TRACK_PACE_FACTOR 3.0 — stated as conventions/
    judgement, not measured. (L)
55. `DOWNFORCE_REFERENCE_SPEED = 200 km/h` (`:7124`) is inferred, and the active-aero probe comment
    (`:10264-10278`) suspects `Results.Front/RearDownForce` are the ACTIVE curves (GR3 ratio 1.635),
    meaning resting downforce may be overstated and then scaled again for braking — open question. (M)

## The DLL, dllmain.cpp and ExportManager.cpp lines 1-7200

### Bugs and likely bugs
- **[FIXED 2026-09-16]** **EM:1908**: `values[key + "_COUNT"] = number((float)0)` always writes 0, never the device count. Any aero.ini use of FRONT_AERO_COUNT/REAR_AERO_COUNT gets 0. (H that it is always 0; M that it matters)
  *The real count is written.* Nothing reads `_COUNT` - nor `_Z` - so it was a wrong value rather than a wrong car.
- **[FIXED 2026-09-16]** **EM:1868-1869, 1886, 1904**: The aero front/rear split (`centreZ > 0`) and `_Z` use body-raw Z without adding `m_Geometry.bodyShiftZ`, although the file states every consumer of body space must add it (EM:12222). A car with an off-centre wheelbase (e.g. 10 cm on the Group C car) gets its aero centres, and possibly its front/rear classification, shifted. (M-H)
  *The front/rear test now adds `bodyShiftZ`, as the report's own listing of the same boxes already did.* Confirmed by reading: two consumers of one set of boxes, only one shifted. But checked against both Group C exports and nothing sits in the 10 cm band where it flips - the DAW's side skirts, the likely case, are 3 mm forward of the true middle either way - so no current car changes.
- **EM:1265-1266, 1287-1289**: The exhaust direction sign test assumes "the shift has put the wheelbase midpoint on z=0", but bodyShiftZ is not applied to vertices at this point (it is only a geometry value added by consumers). A pipe whose centre lies between the raw origin and the true midpoint can be flipped. (M)
- **[FIXED 2026-09-16]** **EM:4099-4121 (HolesPerRepeat)**: `prevDark` starts true, so a run beginning at pixel 0 is never counted. The `firstDark && lastDark` decrement then removes another. Every row that starts dark undercounts by 1, which scales the grille repeat (`holes x HOLE_PITCH`) too small. (M-H)
  *`prevDark` now starts false.* Tested by lifting the function out of the old and new source into a harness with tileable patterns of 1, 2, 4 and 7 holes at five seam positions: old code wrong on 9 of 20, new on none. Narrower than stated - single-hole grids were never affected, because a line counting zero is dropped. Multi-hole ones rendered their holes too small: a two-hole pattern at half size, a seven-hole honeycomb at 86%.
- **[FIXED 2026-11-30]** **EH:167-168 vs EM:12814**: `m_AlignmentPlaces` and `m_AlignmentListHasPositions` are never assigned anywhere in EM. The report always prints "0 mesh placements kept, list positions MISSING", which is exactly the misleading diagnostic their comment was meant to prevent. (H)
- **EM:5612, 5636, EH:156-160**: `m_AlignmentResidual` is documented as the average matched-pair distance in cm, but it is set to the vertical datum lift (EM:5247) and exported as `datumGap`. On the type-sequence fallback path it is 0, so prop and steer pivots get a zero datum gap without warning. (M)
- **[fixed 2026-09-13, not yet checked in game]** **Missing stale-file cleanup**: `data/mirrors.ini` (EM:6878), `data/digital_instruments.ini` (EM:6301) and `extension/dash.lua` (EM:6104) are written only conditionally but are not in FlushPendingFiles' delete list (EM:2212-2220). A re-export after removing a mirror or screen leaves the old file behind: the same class of bug the flames.ini comment describes. (M-H)
- **EM:2229 vs Lua names**: The conditional-delete test compares `L"data/drs.ini"` with forward slashes against the names the script handed over. If the script ever uses a backslash or different case, a produced file gets deleted. (L-M)
- **EM:4441-4459**: Two contradictory comment blocks sit back to back ("AUTOMATION'S OWN HOLE SIZE, KEPT ... hole count cancels out, only for the report" vs "A FIXED HOLE PITCH"). The code uses the fixed pitch, and the hole count DOES scale the repeat, so the first block is stale. (H)
- **EM:4278 vs EM:4346**: The grain pre-pass excludes `DiffuseIsArtwork` materials, but the per-part decision marks any normal-map-only material as kind 2 without the artwork test. A no-diffuse material with an opacity map or a Custom_Image name gets re-projected using a per-part density instead of being left alone. (M)
- **EM:4287 vs 4434-4437**: `grainRepeat` only collects parts with p90 >= 5, but brushed finishes are re-projected regardless of p90. Brushed parts on a material with no qualifying part each use their own `sqrt(mu*mv)`, re-creating the per-part size mismatch the pre-pass was written to prevent. (M)
- **EM:138-141 (Init Mesh Detail)**: Any value starting with '0' that is below 0.05 mm (e.g. "0.02") disables simplification entirely rather than clamping or keeping the default. "0.04" silently turns the pass off. (M)
- **[FIXED 2026-11-30 - decoded with MultiByteToWideChar(CP_UTF8); the script is pure ASCII anyway and test_version.py keeps it so]** **DM:833-836 (GetLuaFile)**: `stringBuffer[i] = data[i]` sign-extends `char`. Any non-ASCII UTF-8 byte in the embedded Lua (e.g. a degree sign or dash in a comment or string) becomes U+FFxx garbage in the script Automation runs. (M)
- **[FIXED 2026-11-30 - too small, or FileNum != 0, now returns UnknownError]** **DM:831-843**: If the buffer is too small, GetLuaFile silently returns Success with nothing copied. It also ignores `FileNum`. (L)
- **[FIXED 2026-09-16]** **DM:472-474, EM:3903**: `AddEngineSamples` dereferences `AuExpManager::Instance()` without a null check. InitSteamData proved Automation calls undeclared entry points before BeginExport; if AddEngineSamples ever does, the game crashes (same failure as the recorded InitSteamData crash). (M)
  *Guarded.* It was the only undeclared export still dereferencing the manager unchecked. All 34 export reports to date say "engine samples offered by Automation: 0 (not called)", so this was latent. **OPEN, and a licensing question rather than a crash:** if Automation ever does call it, `CaptureEngineSamples` still writes Automation's own engine audio into the export as `sfx-samples/*.wav` - the route that was closed because those samples may only be used in Automation and BeamNG. Nothing has been written so far. Removing the export would close it for good; that is the user's call, not made here.
- **EM:6642**: The mirrored-twin test searches the raw list line for `" M "`. BuildFixtureAlignment instead parses `token[1] == "M"` (EM:5159). A line `KIND M` with no position, or tab separators, would disagree between the two. (L)
- **EM:6809-6810**: `namedGlass` matches any material name containing "Mirror" or "MIRROR", which is broader than `MASTER_FixtureMirror`. A housing or bezel material named e.g. `FixtureMirror_Housing` would outrank the actual glass (rank 2). (L-M)
- **EM:5526, 6148, 6184, 6455, 6808**: `m_Model.materials[part.material]` is indexed without the `material >= 0 && < size` guard used elsewhere (EM:4255-4256). A part with material -1 would read out of bounds. (L)
- **EM:3869-3870 (AuExpWriteWav)**: Fine for count <= 50M, but `u32(rate * 4)` and `count*4` are unsigned-int maths with no overflow guard if the plausibility band is ever widened. (L)
- **EM:3829-3830**: `out->data[out->count - 1]` is evaluated before the plausibility check. With count 0 it reads index 0xFFFFFFFF; SEH catches it, but the probe then reports false rather than "implausible". (L)
- **EM:3125-3130 (CopyDonorSound)**: If the global `content\sfx\GUIDs.txt` cannot be opened, it returns true with the new bank copied but no GUIDs.txt written. Any GUIDs.txt from a previous export (possibly a different donor) stays and mismatches the bank. (M)
- **EM:3203-3220**: If one GUID appears on two map lines, the second line finds 0 byte hits (already replaced) and falls back to the donor GUID, so map and bank disagree for that entry. (L)
- **EM:3042**: In the best-fit scan with `needRpm == 0` (limiter unknown), every car qualifies and the LOWEST-revving (possibly an unreadable-curve 0 rpm) car is chosen. (L-M)
- **[FIXED 2026-11-30 - this car's installed pose first, then ks_mazda_mx5_nd / abarth500 / bmw_m3_e30, then the first car NOT made by this exporter]** **EM:3264-3368 (CopyDriverPose)**: Copies the first `driver_base_pos.knh` in directory enumeration order from whatever car comes first. The pose source is arbitrary (e.g. a formula car's pose in a saloon); no car-type matching. (M, by design but worth documenting)
- **[FIXED 2026-09-16]** **EM:2335, 3321**: `std::wstring(path.begin(), path.end())` widens UTF-8 bytes one by one, so Steam library paths with non-ASCII characters (e.g. user names with accents) break. (M)
  *Both copies now decode UTF-8 through `FromUtf8`, the inverse of `ToUtf8`.* Reproduced on a real folder named with an o-umlaut: the old byte-by-byte widening gave 18 characters and missed it, the new decoding gave the exact 17-character name and found it. The duplicated vdf reader (CopyDriverPose re-implementing FindAcRoots) is still duplicated.
- **EM:4596-4598**: The same narrow-to-wide byte widening for material names in the grain note (report only). (L)
- **[FIXED 2026-09-16]** **EM:1120-1123, 1188 (PlaceNormal)**: Normals are transformed by M, not by the inverse-transpose. Non-uniformly scaled fixtures (the rear wing has 0.9376 X scale) get skewed normals. This is inconsistent with `BodyUnrotateNormal`'s "right rather than nearly-right if a scale ever appears". (M)
  *Normals now use the inverse-transpose, built from cofactors, keeping the determinant's sign.* Tested on the real functions from both versions: a face at 45 degrees between X and Y on the 0.9376-scaled wing was 3.69 degrees off and is now exact; for a pure rotation old and new differ by exactly zero, so ordinary fixtures are unchanged.
- **EM:5570-5575**: `m_FixtureAlignment.find(m_SteerMeshIndex)` is evaluated inside the per-part loop, and `MirrorOfMesh` inside the per-part x per-slot loop (EM:5593). That is O(parts x slots x meshes) wasted work, and would be a correctness risk if the maps changed mid-loop. (L)
- **EM:5615, 5643**: Every sub-part of the steering fixture is renamed to the same `STEER_HR` (and props to the same object name), producing duplicate node names. This depends on the writer grouping them, and is inconsistent with the cited fleet practice of `STEER_HR_SUB5/6`. (L-M)
- **EM:5621-5623**: If a part is both a named prop and the steering mesh, the prop rename happens first and `m_SteerMeshFound` records the prop object name, then the name is overwritten to STEER_HR. (L)
- **EM:6962, 6984 (CaptureExhaustTip)**: The comparison uses `mesh->GetMin/GetMax` in whatever space the SDK reports (per CaptureExtraMesh, meshes are "in the mesh's own space and then placed by its own transform"), while path points are car space. If the box is local, the 25 cm gap test compares different spaces. (M, unverified)
- **EM:7003 vs EM:6903-6908**: CaptureExhaustPath states the last point is always the exit, while CaptureExhaustTip's comment says nothing guarantees path direction and one car had it reversed. A reversed path puts the flame tip at the manifold (only partly mitigated by DropExhaustPaths). (M)
- **EM:7024-7029**: The path-tip box extends +0.04 in Z (forward) regardless of the pipe direction, and DropExhaustPaths uses `minZ` as the tip Z. This is a small built-in bias for side and forward pipes. (L)
- **EM:3446**: The floor pan silently does nothing when nx or nz > 400 (a car longer than 12 m at a 3 cm cell). There is no report reason beyond quads = 0. (L)
- **EM:3585**: Wheel-well clearance uses the widest track and widest tyre of both axles for BOTH axles, so a car with a narrow front track loses floor near the front more than needed. (L)
- **EM:2780-2784**: When a silent bank exists and no donor is typed, CopyDonorSound overwrites it with a borrowed bank. That is intended (comment), but switching back to "auto" after "silent" silently changes licensing status. (L, a documentation point)

### Stale or misplaced comments
- **EM:689-697**: The PlaceFixtures doc ("choosing how to read matrices by fitting the result to the body") sits above MirrorMissingExhaustTip and contradicts the current fixed row-vector choice (EM:1051-1073). (H)
- **EM:2240-2279**: Orphan doc blocks for WriteCollidersIni, WriteLightsIni and CopyDriverPose stacked above FindAcRoots. (H)
- **EM:2431-2455**: The CopyDonorSound doc sits above LoadBinaryResource. (H)
- **EM:3371-3382**: The WriteExtConfig doc sits above BuildFloorPan. (H)
- **EM:3988-4008**: The MergeParts doc sits above DiffuseIsPerforationMask. (H)
- **EM:4143-4159**: The SquareUpPerforationUVs doc sits above MeasurePartUVs. (H)
- **EM:5028-5048**: A BuildFixtureAlignment doc describing "runs of one type ... placed proportionally" sits above MirrorOfMesh; neither function implements that. (H)
- **EM:6308-6332**: The WriteMirrorsIni doc sits above SetupInfotainment. (H)
- **EM:4264-4266**: A mis-indented parenthetical is spliced into the middle of another comment block. (L)
- **EM:5385-5388**: The comment says the `<n>` in fixture names "is neither a global index nor a per-type one". It is the DLL's own per-CaptureFixture counter `m_FixtureCount` (EM:9757-9766), so the comment's reasoning is stale. (M)
- **EH:220-223**: `m_SteerMeshIndex` is described as "an INSTANCE index matching the number in a fixture mesh name", but MergeParts uses it as a 1-based LIST POSITION looked up through `m_FixtureAlignment` (EM:5569-5572). (H)
- **EH:458-460**: "Defaults match GetRequiredBoolData" is false: `m_ExportExhaust` defaults false (UI true) and `m_MetalInPaintShop` defaults true (UI false). Only matters if Automation hands over fewer bools. Also, the comment is misplaced above `m_WheelMirrorFlags`. (H mismatch, L impact)
- **EH:472-474**: Two conflicting descriptions of `m_LightCounts` (the first says 2 entries). (L)
- **EH:520-523**: Dangling fragments ("Counted separately because...", "How far the rim had to move...") are detached from their members. (L)
- **EH:335**: FindAcRoots says "newest first", but the implementation (EM:2280-2348) does no sorting (Steam path first, then vdf order). (M)
- **EH:84-86**: "How long the SDK's buffers stay alive is not documented". The SDK README (lines 65-67) documents that they remain until FreeAllData. (L)
- **EM:6118-6120**: The comment says the LED sequence runs "green, yellow, red, blue", but `order[]` starts with `_White` (EM:6137). (L)
- **EM:2703 vs 2494**: Silent bank size "1.5 MB" vs "1.4 MB". (L)
- **DM:14-20**: EXPORT_GEOMETRY's comment says "physics files are the whole job for now". The model pipeline clearly exists and runs regardless; only the SDK sample dumps are gated. (M, a wording risk for docs)
- **EM:517-522**: The `Place` mirrorX comment describes applying mirroring, but `mirrorX` is always false now (EM:1087). (M)

### Dead code and duplication
- **EM:466-502, 536-562, 585-616**: The Transposed, TranslationOnly and EngineAxes readings, and ToEngineAxes/FromEngineAxes, are unreachable since `best` is hard-coded RowVector (EM:1071). (H)
- **EM:504-515 vs EM:1324-1326**: `ReadTranslation` auto-detects row vs column layout, but `m_MeshPlaces` reads `matrix[12..14]` directly. The two are inconsistent if a column-major matrix ever appears. (L-M)
- **EM:1026-1049**: The body sample vectors (bodyX..bodyNZ) are built and never used; it costs a pass over all body vertices. (H)
- **EM:1469-1560**: `MeasureUVStretch` has no caller in lines 1-7200 (grep for callers beyond the range is needed). (L, unverified)
- **[FIXED 2026-11-30 - CopyDriverPose calls FindAcRoots]** **EM:2280-2348 vs EM:3264-3323**: The Steam registry and libraryfolders.vdf parsing is duplicated verbatim in CopyDriverPose instead of calling FindAcRoots. (H)
- **EM:2547-2565 vs EM:3133-3151**: The UTF-8 and lower-case car-name conversion, and the GUIDs.txt line-rewriting loop (EM:2578-2619 vs 3172-3238), are duplicated between WriteSilentSound and CopyDonorSound. (H)
- **EM:832-844 vs EM:991-1003**: The mirror-a-part code (negate px, nx, tx, swap winding, `_MIRROR`) is duplicated within MirrorMissingExhaustTip, and per the comments also exists for rims and suspension elsewhere. (M)
- **EM:5815-5892 vs EM:6483-6541 vs EM:6712-6801**: The plane-frame and fill-ratio logic is triplicated across MeasureDashScreen, SetupInfotainment and WriteMirrorsIni. They also differ: the dash and mirrors sum normals without first-normal alignment, so a two-sided pane cancels to the fallback, while infotainment aligns. (M)
- **EM:5435-5463 vs EM:4996-5025**: The token scan is duplicated between the kind extraction and FixtureMeshIndex. (L)
- **EM:1674-1682 vs EM:1396**: The three-wheeler plane guard is repeated in HalfTrack and in the TRACK tokens; the comment admits the guard must be fixed everywhere. (M, maintenance)
- **DM:712-715**: `AddLuaFloatData` is a no-op. (L)
- **DM:566**: The debug dump name `L"suspension_"` for the rear should presumably be `suspension_rear`; only under EXPORT_GEOMETRY. (L)

### Magic numbers and risky assumptions
- **EM:749** `SAME_TIP = 0.17`, **EM:918-925** `OUTLET_REACH 0.35 / OFF_CENTRE 0.08 / PAIR_TOLERANCE 0.02`: tuned on one or two cars (Bweb, AVG MS5). (M)
- **EM:1287** 0.05 m centreline dead zone for the exhaust direction. (L)
- **EM:1566** floor band 0.02..0.5 vs **EM:12249** ground fallback band 0.02..0.35: the two bands for the same box minY disagree. (M)
- **EM:1610** `MIRROR_Y = eye + 0.12`; **EM:1760** nose camera 0.05 inside; **EM:1820** tank centre 0.15 above floor; **EM:1826** `MIN_HEIGHT = floor x 0.75`; **EM:1832** tank 0.30 ahead of rear axle; **EM:1751** fuel start 0.46 (fleet median, documented). (L-M)
- **EM:1655-1656** glow values 60/24 and lag 0.995/0.98 copied from stock cars. (L)
- **EM:3441** floor CELL 0.03, **EM:3531** +0.25 m low band, **EM:3585** 0.04 m wheel clearance. (L)
- **EM:4460** `HOLE_PITCH 0.02`, **EM:4484** `GRAIN_BIAS 2.0` (from one wood measurement), **EM:4522** `GRAIN_STRETCH 20`, **EM:4287/4434** stretch gate 5.0. (M, one-car tuning)
- **EM:4837** `OFF_SURFACE 0.00005` m: it must stay below the gap between layered fixtures, which is not measured per car. (M)
- **EM:4046, 4055** perforation mask thresholds 32/223 and 95%. (L)
- **EM:5227-5230, 5251** alignment tolerances 0.2 cm (tally) and 1.0 cm (fit), and the 0.1 cm bucket for the vertical lift. (M)
- **EM:5090** `MirrorOfMesh` threshold 1.0 cm: loose enough to pick a coincidental neighbour for fixtures near the centreline (the comment relies on the script excluding them). (L-M)
- **EM:5492** `VERTEX_CAP 60000` vs **EM:3679** 65000: inconsistent headroom. (L)
- **EM:5888-5891** dash canvas 512 x (96..1024); **EM:6595-6599** info canvas 1024 x (256..2048). (L)
- **EM:6274** LED ladder from 70% to 100% of the limiter; **EM:6282** emissive peak 50. (L)
- **EM:6455-6460** double-sided fill band 1.5..2.3 and pane band 0.5..1.5; **EM:6834** mirror facing `nz < -0.30`. (L-M)
- **EM:6962** exhaust tip radius 25 cm; **EM:7093** junction MARGIN 0.30 m. (L-M)
- **EM:2569** silent bank source car `tatuusfa1` is hard-coded. It must match the embedded GUIDs resource. (L)
- **EM:3909** engine sample count cap 4096; **EM:3795-3796** plausibility bands. (L)
- **EM:108** steering lock band 60..540; **EM:100** fuel 1..500; **EM:123** mesh detail 0.05..20. (L)
- **EM:6130** digital instruments require limiter >= 1000, else no file. (L)
- **DM:688** preview look-at lowered by 6% of the car height; **DM:676** fallback distance 3 x length. (L)

### Memory and bounds
- **EM:5253, 5269**: The alignment DP allocates F x M bytes plus (F+1)(M+1) ints. That is fine for hundreds of fixtures, but it grows quadratically with no cap. (L)
- **EM:4707-4779**: SimplifyParts uses `std::map<std::tuple>` and a `std::set<int>` per vertex. This is heavy for 91k-triangle parts and slow but correct. (L)
- **EM:646, 3659, 5763, 4968**: All index maths is `unsigned short`. A captured part with more than 65535 vertices (if CaptureMesh does not split) would wrap silently. (L-M, depends on CaptureMesh)
- **EM:82, 144**: `std::wstring = GetStringData(...)->Value` would crash if Automation returned a null Value pointer. The other fields are null-checked (EM:88, 97). (L)

## The DLL, ExportManager.cpp lines 7100-end

### Bugs / likely-wrong behaviour
- **[fixed 2026-09-13, not yet checked in game]** (now `x > 0`, matching Kunos' 250F) `ExportManager.cpp:7777` - `IS_LEFT = x < 0.0f ? 1 : 0` contradicts the file's own convention that +X is left
  (9803-9804, 10520) and WriteExtConfig's `x >= 0 -> LEFT` (8808); one of the two is inverted. [medium - depends on AC's
  IS_LEFT semantics]
- `ExportManager.cpp:11539-11542` - an out-of-range source index `continue`s without pushing an index, so `part.indices`
  stops being a multiple of 3 and every later triangle in the chunk is garbled; the face check at 11596-11598 then
  inspects a mixed triple. Only on bad SDK data. [medium]
- **[fixed 2026-09-13, not yet checked in game]** `ExportManager.cpp:9516,9525` - ambient_shadows.ini opened in TEXT mode but the string already contains `\r\n`, so
  Windows writes `\r\r\n`. AC's ini parser probably tolerates it. [high that bytes are doubled; low impact]
- **[fixed 2026-09-13, not yet checked in game]** (swept when not written) `ExportManager.cpp:7520-7523` - a non-electric car with no exhaust tips returns without deleting an old
  `data/flames.ini` from a previous export (the EV branch 7506 handles exactly this staleness, this branch does not); a
  stale flames.ini whose textures were copied earlier is harmless, but its positions would be wrong. [medium]
- **[fixed 2026-09-13, not yet checked in game]** (swept when not written) `ExportManager.cpp:9311-9314` - lights.ini is not written (and not deleted) when a car has no brake/head lamps, so a
  re-export after removing lamps keeps the old lights.ini naming meshes that no longer exist. [medium]
- **[fixed 2026-09-13, not yet checked in game]** (guard removed, always written) `ExportManager.cpp:8833-8838` - ext_config.ini early-return (no lamps + Driver ON) also skips the dash
  SCRIPTABLE_DISPLAY, Android Auto block and the acTweaker carry-over, and leaves any old ext_config.ini (with stale
  lamps) on disk; the comment says "anything that gives this file a reason to exist has to be named here" but the
  screen/infotainment/acTweaker conditions are not. [high]
- `ExportManager.cpp:10193-10199` - the "hub matrix" brake-anchor fallback needs `m_CornerMatrixKnown[axle][0]`, which is
  only set when a hub MESH was captured (10079-10091), in which case `an` is already > 0 from its vertices; the
  documented truck case (no hub, no disc) therefore never reaches it. Effectively dead code. [medium-high]
- `ExportManager.cpp:12003,12181-12184` - same limitation for the ground-datum route D and the wheel-plane hub check:
  `m_CornerMatrixKnown[0][0]` is only true if a hub mesh arrived, so the "custom suspension sends no brake meshes" case
  those comments describe cannot use the hub matrix either (unless CaptureWheels is called with a zero-vertex hub mesh -
  it `continue`s before recording, 10012). [medium]
- **[PARTLY FIXED 2026-09-16]** `ExportManager.cpp:12294` vs `9483` - RakeBody rotates only `m_Model.parts`; suspension arms (in `m_Model.susp`, which
  "hang off BODY", 8031-8034, 10759-10761) and fixtures captured later are not raked, so on a raked car the arms stay
  level relative to a tilted body. Fixture positions used for flames (m_ExhaustTips) are also pre-rake while lamp
  centroids (8773) are post-rake. [medium]
  *FLAMES FIXED, VERIFIED ON THE MODEL.* `RakeBody` now turns the stored exhaust tips and path tips, path tips about the same pivot written in the wheel matrices' space. On the truck (2.67 deg) its exported model.kn5 was searched for where the pipe geometry actually went: (-5, +2) cm for both side pipes and (-6, +3) for the stack, against a predicted (-4.8, +2.4) and (-5.6, +3.2). The mesh-tip pivot is measured; the path-tip pivot is reasoned only, as the truck uses mesh tips. *SUSPENSION ARMS NOT CHANGED, deliberately:* an arm joins a raked body to an unraked hub, so turning it opens the gap at the hub by as much as leaving it opens the gap at the body - neither is right without deforming the arm. **DECIDED 2026-09-16: arms stay unraked for now.** Only the truck (2.67 deg, about 8 cm at the axle) shows it; the other five raked cars are under half a degree. Revisit if a raked car's arms look wrong in game - the real fix is deforming the arm so its inboard end follows the body and its outboard end stays on the hub. *"Fixtures captured later" is not so:* every capture happens before EndExport, and RakeBody runs inside it, so all fixture parts are turned.
- `ExportManager.cpp:13649-13657` - the "datum from" line has no case for route A (placed tyre mesh, 11897-11901) and
  would print "the preview camera box" if that route ever fires. [low - route believed never to fire]
- `ExportManager.cpp:13184-13186` - "with the exhaust system switched off" is printed regardless of the Exhaust checkbox.
  [medium]
- **[fixed 2026-09-13, not yet checked in game]** `ExportManager.cpp:13236-13237` - "half-track used" prints Automation's reported track/2, not `HalfTrack(axle)` which is
  what is actually used (the 13169-13171 comment warns against exactly this kind of divergence). [high]
- **[fixed 2026-09-13, not yet checked in game]** `ExportManager.cpp:13243-13249` - report says the rim was "offset in X by rimMatrix.x - tyreMatrix.x ... from the two
  matrices", but CaptureWheels now aligns the rim's outboard edge from the MESH (10465-10495); the printed number is not
  what was applied. [high]
- **[fixed 2026-09-13, not yet checked in game]** `ExportManager.cpp:13746` - "accepted only within +/- the wheel radius of the origin" is stale: the window is
  max(wheel radius, car height) (11969-11974, 12023-12028). [high]
- `ExportManager.cpp:13620-13625` - camera report mixes spaces: Y has the ground lift but Z omits bodyShiftZ while the
  label says "body space"; `driverEye` (12279) includes the shift. [low]
- `ExportManager.cpp:9160-9162` - m_LightCounts mixes units (head = sides, indicators and reverse = meshes) under one
  "head lamps, indicators, reversing" line (13600-13602). [low]
- **[FIXED 2026-09-16]** `ExportManager.cpp:12426` - std::wofstream with the default "C" locale: any non-ASCII wide char (a material/fixture
  name via `%hs` at 12482, a donor path, `m_FlameNote`) sets failbit and silently truncates the rest of the report. [medium]
  *The report is now built in a `std::wostringstream` and written once as UTF-8, in text mode so it keeps its CRLF endings.* MEASURED, and narrower than stated above: MSVC's "C" locale encodes anything up to U+00FF, so an e-acute was kept - as a Latin-1 byte, not valid UTF-8, but kept. Characters ABOVE U+00FF did truncate the report at that point: Polish, Cyrillic and an em-dash each cut it off mid-line. All four now come through whole and correctly encoded. This mattered more once image failures started listing full paths.
- `ExportManager.cpp:9879,9894` - label widened byte-by-byte `std::wstring(label, label+strlen)`; fine for ASCII labels
  only. [low]
- `ExportManager.cpp:14233` - `..` anywhere in the name (e.g. `a..b.ini`) rejects the file silently; also absolute names
  are not rejected, only mangled. Sandbox is coarse but safe. [low]
- `ExportManager.cpp:14183` - `wcsstr(name, L"tyres.ini")` also matches any name ending in `tyres.ini` (e.g. a future
  `ai_tyres.ini` is caught earlier only because of the earlier check order). Fragile substring matching. [low]
- `ExportManager.cpp:13985-14164` - `wcsstr(name, L"driver3d.ini")` discards whatever the Lua put in driver3d.ini when
  the driver is off; fine by design, but also replaces a hypothetical `..._driver3d.ini`. [low]
- `ExportManager.cpp:11916` - ground datum from the brake hub only ever uses the FRONT axle; a car with front brake
  meshes missing but rear present falls through. [low]
- `ExportManager.cpp:9054-9058` - RearCameraPosition Y uses the preview box directly while the Z adds bodyShiftZ; box is
  ground-datum space (12235) so Y is right, but X/Z mixing box space and body shift is unverified. [low]

### Stale comments contradicting code / each other
- `ExportManager.cpp:8016-8028` - two overlapping explanations of CAR_PAINT (one says LOD D "comes out solid black", one
  mentions ksPerPixelMultiMap_AT against mat_N.dds); `8253-8256` says the right texture to name is `ac_maps_paint.dds`
  but the code names `car_paint.dds` (8274), which is correct per Kn5Writer.cpp:5604-5620. [high]
- `ExportManager.cpp:9396-9399` - comment for WriteAmbientShadowsIni sits orphaned above RakeHeight; `9900-9908`
  "The real rim, tyre and brakes for one axle" sits above SetCameras. [high]
- `ExportManager.cpp:7420-7424` - RayHitsWheel's header comment is glued onto the end of WriteFlamesIni's block comment.
  [high, cosmetic]
- `ExportManager.cpp:9185-9204` - "A BULB IS A LAMP TOO ... its POSITION decides" describes the old name-and-position
  rule; code uses material lightType only. [high]
- `ExportManager.cpp:9248-9258` and `12646` ("known to be unreliable") vs `11157` ("It was never junk") - contradictory
  conclusions about material light type. [high]
- `ExportManager.cpp:10443-10489` - three stacked, mutually contradictory comments about rim X offset (from matrices;
  NEGATED; dish is in the mesh). Only the last matches code. [high]
- `ExportManager.cpp:10531-10532` says "when they agree the right side is flipped"; code and 10537 flip the LEFT. [high]
- `ExportManager.cpp:11813-11819` ("THE CEILING SCALES WITH THE CAR", 8 m) vs `11822-11838` (no upper bound, 6.47 m) -
  superseded comment left in. [high]
- `ExportManager.cpp:11321` "ALL THIRTEEN" vs 11-element arrays (11329, 11344). [high]
- `ExportManager.cpp:11347-11358` - "(fromCC)"/"carbon takes the clear coat's normal" never happens: normalTexture is
  only the primary normal map (11290), so `otherTex[0]` always equals it and the `(fromCC)` branch is dead. [high]
- `ExportManager.cpp:11948-11959` / `12006-12021` - duplicated "AXLE has to be near the origin ... Same width" paragraphs,
  followed by "AND THE WINDOW IS THE CAR'S HEIGHT" which contradicts "Same width". [high]
- `ExportManager.cpp:12040-12061` - "old reasoning" block and "FRONT is left exactly where it was" describe the removed
  hub-based algorithm. [medium]
- `ExportManager.cpp:12283-12290` - five orphaned comment fragments ("Real geometry when Automation gave us any...",
  "Before the model is written, because it adds a mesh...") before RakeBody, not matching the calls that follow. [high]
- `ExportManager.cpp:12934` - "Automation gives no underside, so this is generated unless asked not to" sits above the
  sound block. [high]
- `ExportManager.cpp:13781-13787` - "the car ships without sound" contradicts the donor-bank default (12397-12416). [high]
- `ExportManager.cpp:14118-14143` - fallback comment says "The remaining route is shipping a genuine invisible driver
  model ... has to be built" right after the invisible.kn5 route that supersedes it. [high]
- `ExportManager.cpp:9087-9091` (DRIVER3D_HIDE "back on its own merits") vs `14126` (the same CSP hide listed as a
  failed approach on track). Unclear which is current truth. [medium]
- `ExportManager.cpp:10207-10210` - "X is deliberately zeroed" - it is subtracted with Y/Z (fine), but "put back in
  RebaseCorners" is only the shared inboard shift, not the hub's original X. [low]
- `ExportManager.cpp:7769-7772` - DIRECTION magnitude 0.5 vs fleet median 1.0; comment acknowledges; `7774` "Scaled off
  the pipe's own bore" but it is a binary 0.15/0.10 on box width. [low]
- `ExportManager.cpp:12433-12437` / `12326-12333` - list of twelve outputs ("sound bank AND the geometry report") is
  accurate-ish but omits dash/infotainment/LOD. [low]
- `ExportManager.h:62` and 11225 - "until EndExport" fine; header `ExportManager.h:78-80` still describes
  SavePlaceholderModel as "a box-shaped stand-in model plus its collider" while it is the full pipeline. [high]

### Dead code / unused
- `ExportManager.cpp:10686-10700` - `hubY`, `halfWheelbase`, `hubZ`, `ground` computed in RebaseCorners and never used.
  [high]
- `ExportManager.cpp:10643` - `const PlacementReading best = Placement_RowVector;` always row-vector; the fit-chosen
  reading used for fixtures is not applied to corner meshes (intentional?). [low]
- `ExportManager.cpp:11887-11902` - ground route A (placed tyre) documented as never firing. [medium]
- `ExportManager.cpp:13953` - SaveMesh OBJ debug dump; only called behind the `EXPORT_GEOMETRY` compile-time switch in
  dllmain.cpp (375, 393, 484, 522, 566-572, 583). Also dllmain.cpp:566 passes `L"suspension_"` for the rear axle
  (front is `suspension_front`) - naming typo. [high for the typo, harmless]
- `ExportManager.cpp:11409-11413` - UV scale/offset application is a documented no-op under PreScaleUVs. [high, harmless]
- `ExportManager.cpp:11312` - `otherMaps[0] = 0` "nothing reads these yet" but the report does (12585). [low]

### Duplicated logic
- **[FIXED 2026-11-30]** `ExportManager.cpp:3264-3300` (CopyDriverPose) re-implements FindAcRoots (2280) inline. [high]
- `ExportManager.cpp:13733,13742` - ground-route candidate arithmetic duplicated in the report instead of recorded. [low]
- `ExportManager.cpp:12854-12861` and `12882-12890` - identical "three nearest placements" formatting. [low]
- `ExportManager.cpp:10564-10576` and `11007-11019` - identical mirror-and-rewind loops. [low]
- `ExportManager.cpp:10851-10862` and `10891-10902` (and 10753-10755) - brake name test repeated three times. [low]
- `ExportManager.cpp:9281-9309` and `8871-8877` - two different lens/bulb tint selections for the same brake meshes in
  lights.ini vs ext_config.ini (the latter only per side). [low]
- `ExportManager.cpp:11179` - `matchTint` recomputed inside the material loop on every iteration. [low]

### Magic numbers (justified by fleet measurement in comments unless noted)
- `7093` MARGIN 0.30 m (junction test), unjustified beyond the note. [low]
- `7647` reach 0.6 m, yaw 0-70/10, pitch 0/15/30 - no measurement cited. [low]
- `7699` default half tyre width 0.12; `8591` shadow blob fallbacks 0.20/0.35; `8579-8580` tyre quad 0.50x0.90 (derived).
- `8441` SHADOW_MARGIN 1.12 and clamps 1.608/6.0/3.664/17.6 (clamps = 2x fleet ini range). [low]
- `9470` rake limit 0.14 rad. `9631` collider height 0.10, `9679` 0.95, `9690` 0.80 - partially justified (9633-9636).
- `11517` 65000 vertex cap (below 65536). `12152` 0.15 single-wheel threshold, `12168` 0.3..1.5, `12190` -0.12..+0.30,
  `12196` 0.7..1.33, `12228` +/-0.5 m midpoint - justified in comments.
- `8945` headlight 5.0, brake 3.0, turn 15, reverse emissive 8; lights.ini peaks 200/20/70 - justified by fleet stats.

### File-system risks
- `ExportManager.cpp:7385` - CopyFileW overwrite=FALSE replaces any hand-edited flame textures on every export. [low]
- `ExportManager.cpp:7506-7507` - deletes flames files (by exact name, EV only) - safe. [low]
- `ExportManager.cpp:9130-9158` - ext_config.ini fully regenerated; any user CSP edits outside the acTweaker markers are
  lost on re-export (by design, but user-visible). [medium]
- `ExportManager.cpp:14253` - every Lua file opened `wb` (truncate); no temp-file-then-rename, so a crash mid-export leaves
  half-written files. [low]
- `ExportManager.cpp:12315-12318` - if WriteCarModel fails part-way, the placeholder overwrites model.kn5 silently; the
  report does not say the placeholder was used. [medium]
- **[partly fixed 2026-09-13]** (data/ and extension/ files swept; texture/flames and sfx-samples still not) Stale files from earlier exports persist generally because the folder is never emptied (7492-7496); only flames (EV)
  and drs/ers/kers are cleaned. lights.ini, ext_config.ini, mirrors.ini, flames.ini, driver_base_pos.knh (Driver later
  turned off), texture/flames, sfx-samples can all go stale. [medium]

### Buffer / bounds risks
- `ExportManager.cpp:7757-7777` - `char block[512]` with sprintf_s: bounded, a failure invokes the invalid-parameter
  handler (process termination) rather than truncating; content is small. [low]
- **[FIXED 2026-09-16]** `ExportManager.cpp:8925, 9022-9025` - `buf[512]` with `MESHES=%s` of a mesh name; `9112` NAME; a very long merged mesh
  name would terminate the process under sprintf_s. [low]
  *These and every other `sprintf_s` carrying a mesh, material or typed name now go through `Format`/`FormatW`, which measure first and have no fixed buffer.* A full parse found 32 `sprintf_s` calls with a string argument; 20 take only literals or fixed tables and cannot overflow, 12 took external names and were converted. Truncating was not an option for the six that build ini sections - cutting a NAME= line also cuts the section terminator after it.
- **[FIXED 2026-09-16]** `ExportManager.cpp:9061-9074` - `block[1024]` holds the mesh name too. [low]
  *Fixed with the item above.*
- **[FIXED 2026-09-16]** `ExportManager.cpp:10588-10590` - `named[64]` fine. `11502,11530` - `partName[96]` with `%s_%u_%u` of a prefix up to 80+
  chars (`FX_%.80s_%u` = up to ~94 chars at 9757) -> `FX_<80>_<n>_<b>_<size>` can exceed 96 and sprintf_s would abort
  the export. [medium]
  *`partName` is gone; part names are built as `std::string`.* Tested with a prefix at its real 94-character maximum plus both numbers: 116 characters, where the buffer was 96.
- **[FIXED 2026-09-16]** `ExportManager.cpp:12480-12483` - `wchar_t line[160]` with `%-32hs` material name; long names (>~140 chars) abort. [low]
  *Fixed with the mesh-name buffers above.* Tested with a 400-character material name through `%-32hs`; short names still pad to the column.
- `ExportManager.cpp:12672` - `kLampNames` bounds-checked (`lt < 7`) but relies on the SDK enum order matching. [low]
- `ExportManager.cpp:13509-13516, 12790` - `m_FixtureKinds[it->first]` via operator[] on a non-const map inside the report
  (fine, key exists after count check). [low]
- `ExportManager.cpp:14275` - `TCHAR path[MAX_PATH]` passed to SHGetFolderPathW: compiles only as a Unicode build. [low]
- `ExportManager.cpp:13968` - `_itow_s` into `wchar_t buf[16]` - safe. [low]
- `ExportManager.cpp:11590` - `(unsigned short)remap[index]` safe given the 65000 cap. [low]

## The model writer (Kn5Writer, Image, Mesh)

### Bugs / behavioural inconsistencies
1. **[fixed 2026-09-13, not yet checked in game]** `Kn5Writer.cpp:5768` - `masksSomething` tests `maskSource != "none"`, but rejected stamps set "stampNA", "stampVsMap" or "stampGlassAll" (4732-4733) with no mask, so those materials still go out alpha-tested (ksPerPixelAT / MultiMap_AT alphaTested=1), which is exactly what the comment at 5757-5767 says to avoid (early-Z loss, CM LOD D deletion). Also blocks `chromeShader` (5852) for such chrome. [H]
2. **[fixed 2026-09-13, not yet checked in game]** (paths 1/2/2b now build pnm_ from the finished diffuse alpha) `Kn5Writer.cpp:5824` + `6161-6164` - MultiMap_AT alpha tests txNormal (per 5140-5144), but only path 3 builds the cutout-carrying `pnm_i`; a MultiMap-class material whose cut is in the DIFFUSE alpha (path 1 diffuse-alpha cut, path 2 diffuse+opacity, path 2b stamp bake - e.g. baked carbon or a textured metal grille) ships txNormal = nm_/ac_nm_flat, so its cut is never applied. Same failure the CarPaint_Grille comment at 3292-3300 describes, still reachable for carbon/metal. [M]
3. **[fixed 2026-09-13, not yet checked in game]** `Kn5Writer.h:340` / `Kn5Writer.cpp:4164` - writer uses a local `useStamp` vector and never sets `Material::useStamp`; ExportManager.cpp:12501 reports `mat.useStamp`, so "USES-STAMP" is never printed. [H]
4. **[fixed 2026-09-13, not yet checked in game]** (mostlyCutAway applied too) `Kn5Writer.cpp:7061-7063` and `7215-7217` - back copies of steering-wheel and prop meshes use `WriteRealMesh`'s default `castShadows=true`, contradicting the "back copy never casts a shadow" rule at 6667-6676 (shadow acne on two-sided wheels/needles). `mostlyCutAway` (6651) is also not applied to these nodes. [H]
5. `Kn5Writer.cpp:1614-1615` - flatness "across" is `min` of extents along an arbitrary perpendicular pair (u from `(-n1, n0, 0)`), not the middle principal extent; for a long, narrow needle the result depends on u's arbitrary orientation, so the mesh-normal snap may accept or reject inconsistently. [M]
6. **[CLOSED 2026-09-16 - brakes glow in game]** `Kn5Writer.cpp:5626` - `ac_brake_glow.dds` initialiser omits `a`, so the glow texture's alpha is 0 (all other placeholders set 255 or 86). Harmless if ksBrakeDisc ignores glow alpha, wrong if it multiplies by it. [M]
7. **[NOT A BUG - BY DESIGN]** `Kn5Writer.cpp:6975` - steering rake uses `fabsf(steerRake)`, discarding the sign; a negative rake from the fixture list tilts the same way as a positive one. [M]
  *Intentional and documented beside the code.* The column axis runs forward from the wheel, and a column that runs forward runs down, so the fixture list supplies only the magnitude. Using the sign would mean guessing Automation's rotation convention, and a wrong guess would flip the column on every normal car. The values cannot be surveyed - they travel in __exporter_geometry.ini, which is not kept. What would change this: an Automation car built with its steering wheel deliberately tilted the other way, checked in game.
8. `Kn5Writer.cpp:6959-6984` vs `7106-7129` - two different mechanisms for identity-basis (interior) fixtures: steering uses only a lateral rake from `steerRake`, props use the fitted 3-angle `TiltAxisByFixtureRotation`. A steering column with yaw/roll in the fixture list is ignored. Duplicated identity-matrix test too (6965-6970 vs 7106-7111). [M]
9. `Kn5Writer.cpp:7189` - `WriteKsAnim` return value ignored and `CreateDirectoryW` unchecked (7176); per the comment at 7166-7168 a wing_animations.ini naming a missing .ksanim stops the car loading, and the writer cannot tell the script it failed. [M]
10. `Kn5Writer.cpp:129-171` - quaternion convention of .ksanim (column-axis matrix -> quat) was inferred from unit-length checks on one file (62-66), not from a rotated rest pose; if AC expects the conjugate, the wing rests at the inverse of its basis. Unverified. [L]
11. `Kn5Writer.cpp:2377-2411`, `2832-2836`, `2913-2917` - stamp UV bounds, aspect and bake scan only `model.parts`; a material shared with a wheel/suspension mesh can get `useStamp=1`, while wheel/susp meshes always ship uv0 (6579, 6802, 6859, 6869) against a texture built for cropped uv1. [L]
12. `Kn5Writer.cpp:6417`, `6637`, `7051`, `7205` - `model.materials[part.material]` and `useStamp[part.material]` are indexed with no bounds check. [L]
13. `Kn5Writer.cpp:1154`, `2843-2845`, `2924-2929` - `part.vertices[part.indices[t]]` / `remap[...]` without checking index < vertices.size(). Depends entirely on capture being correct. [L]
14. `Kn5Writer.cpp:1258`, `1299` - no check that a part has <= 65536 vertices even though indices are written as 16-bit (h:212-214 relies on capture). [L]
15. `Kn5Writer.cpp:6557-6558` - BODY count is `parts + backs + susp - interiorTotal - steerOwed - propOwed`; a part that is both INTERIOR-named and a steer/prop part would be subtracted twice but written once (interior test runs after the steer/prop skip, 6630). Currently prevented only because the manager renames those fixtures. The whole tree has no self-check (count vs actually written). [L]
16. `Kn5Writer.cpp:5473` vs `5641` / `5667` - texture count adds all 7 placeholders and every pmaps entry unconditionally, but they are only written if `BuildDdsUncompressed` succeeds; a failure would corrupt every offset after it (cannot fail today with 4x4 input). [L]
17. `Kn5Writer.cpp:5722-5727` - unique name `"<name>_<index>"` can collide with a real material already called that. [L]
18. `Kn5Writer.cpp:4410-4413` - `sprintf_s` appends into `diffuseNote[96]`; sprintf_s does not truncate (invalid-parameter handler kills the process, as h:377-391 warns). Current strings are short, but this is the one unbounded write to that buffer (4475 correctly uses `_TRUNCATE`). [L]
19. `Kn5Writer.cpp:4719` - `maskTotalPixels = mask.size()` (whole stamp) while `maskCutPixels = local` (patch only), so the report ratio and `mostlyCutAway` (6651) mix a patch count with a whole-texture total; mostlyCutAway is effectively never true for stamped materials. [M]
20. `Kn5Writer.cpp:541-550` - points below the raised floor (`rawLo = bodyFloor`) get clamped into bin 0 and still widen it, and the level-0 band (644) still accepts them within half a rung - mudflaps can still widen the collider's bottom rung. [L]
21. `Kn5Writer.cpp:816-820` - caps are fans from ring vertex 0; a pinched (non-convex) section produces fan triangles outside the outline. [L]
22. `Kn5Writer.cpp:2194`, `2143` - DXT1 3-colour blocks decode with alpha 255, so BC1 punch-through cutouts in diffuse maps are silently lost (consistent with the AC-ignores-BC1 claim, but not documented at the decoder). DXT2/DXT4 premultiplied colour is not un-premultiplied. [L]
23. `Kn5Writer.cpp:3733-3735` - passthrough emits DXT2/DXT4 FourCCs; AC support for premultiplied FourCCs is unverified. [L]
24. `Kn5Writer.cpp:5323` - normal maps in DXT5 are passed through as-is; if Automation stores swizzled DXT5nm (xGxR), AC reads garbage normals. Unverified. [L]
25. `Kn5Writer.cpp:3590-3592` - BC3 flat colour encoder only tries endpoints {lo, lo+1}; interpolated entries use floor division, while some decoders round, so results can be off by 1-2 units (the "within about a unit" claim at 3571-3573). [L]
26. `Kn5Writer.cpp:3900`, `7285` - placeholder car and collider still embed a PNG ("placeholder.png"), which the DDS note (2549-2553) says the game does not load; harmless for the collider, may leave the placeholder body untextured in game. [L]
27. `Kn5Writer.cpp:5837-5838`, `6032-6035` - NMDetail (non-AT) gets fixed GT3-carbon property values whatever the class (paint/metal), and loses any cutout because the shader is not an _AT variant while `alphaTested` may still be 1. Rarely reachable. [L]
28. `Kn5Writer.cpp:6070-6097` - ksTyres materials can be written with alphaTested=1 (cutout is not excluded for tyres, unlike discs at 5770). [L]
29. `Kn5Writer.cpp:7011-7016` - steering pivot uses `steerMeshX/Y/Z` when `pivotIsMeshPlacement` is set per car; if the manager filled prop mesh placements but not steerMesh*, the wheel pivots at (0, -bodyOffsetY, -bodyShiftZ). Needs checking in ExportManager. [L]
30. `Kn5Writer.cpp:4598-4611` - stamp probe decodes the whole stamp (up to 4096^2) four times per stamped material, plus once more for the real mask - report-only work dominating export time. [L, perf]
31. `Kn5Writer.cpp:2717`, `2727` - `BuildDdsMipped` takes the level by value and stores another copy (~2x 16 MB for a 2048 bake). [L, perf]
32. `Mesh.cpp:38`, `Mesh.cpp:44` - OBJ `vt` and `vn` lines write `Position` instead of UV/normal (SDK sample bug); file opened "wt". Debug output only (ExportManager.cpp:13980). [H, low impact]
33. `Image.cpp:417` - `pitch == width` is used to detect greyscale; a GreyScale texture with a padded pitch is read as 32bpp and walks off the buffer. [L]
34. **[FIXED 2026-09-16]** `Image.cpp:462-490` - PNG save failure pops a modal MessageBox from inside the export and reports `GetLastError`, which is unrelated to the GDI+ `Status`. `LockBits` (413) and `GetEncoderClsid` (406) results unchecked. [M]
  *No dialog any more: failures are recorded and listed at the TOP of geometry_report.txt as "IMAGES THAT DID NOT SAVE", with the real GDI+ status.* Worse than stated: the unchecked `LockBits` was a CRASH, not just a missing check - the pixel loop writes through `Scan0`, which is only filled in on success. The JPEG preview writer had the same unchecked lock, and the livery and badge writers ignored their save result entirely. All four fixed. The one remaining MessageBox, for an export folder that cannot be created, was KEPT on purpose - it fires once, on a failure that ends the export anyway, and is the only place the failing path is ever shown - but forced to the front so it cannot hide behind the game. The failure path itself is compile-checked only; GDI+ could not be made to fail offline.
35. `Image.cpp:116-128` - `SampleBodyColour` assumes 0xAARRGGBB words regardless of format (red/blue swapped for A8B8G8R8 previews; compressed preview only guarded by the pitch test). [L]

### Stale / misleading comments
36. `Kn5Writer.h:15-20` - class doc still says the writer produces a PLACEHOLDER box; real geometry has been written for a long time. [H]
37. `Kn5Writer.h:35-42` - "six gauges, then six spinners of each kind" is right, but "a four-slot table with nothing to spare" is stale (table is 19). [H]
38. `Kn5Writer.h:296-298` - weaveTexture "goes in txNormalDetail": carbon no longer uses it (drawn weave; 5352-5358, 5834-5836). [H]
39. `Kn5Writer.h:332-335` - `stampPriority` "must be honoured": the writer never reads it (only the report does, ExportManager.cpp:12497); the opacity-map-beats-stamp rule at 4636-4639 replaced it. [H]
40. `Kn5Writer.h:365-366` - normal maps "go out untouched ... wrapped": BC5 ones are decoded and capped to 512 uncompressed (5329-5341). [H]
41. `Kn5Writer.h:442-444` says lightType is the ONLY dependable lamp source; writer's lens test uses material names (`IsLampMaterial`, 3206, 5707) and never reads lightType. [M]
42. `Kn5Writer.cpp:1810-1812` - orphaned "tiny solid-colour PNG" comment above `DecodeAlphaBlock` (belongs to `BuildSolidTexture` at 3768). [H]
43. `Kn5Writer.cpp:2221-2224` and `2250-2252` - say compressed opacity maps are not handled / only alpha is recoverable; code below (2255-2300) decodes colour channels. [H]
44. `Kn5Writer.cpp:2555-2561` - DDS overview lists "BC1 FLAT" as the cutout path; it is BC3 (3540-3551). `2573-2575` "one mip level throughout" - carbon is mipped (2716). [H]
45. `Kn5Writer.cpp:2457-2462` - "DXT1 texture whose width is not a multiple of four" (now DXT5/uncompressed). [L]
46. `Kn5Writer.cpp:3192-3200` - ShadeClassOf's header comment sits above `IsLampMaterial`; `3352-3358` (MultiMap rationale) sits above `ShopClassOf` instead of `UsesMultiMap`. [H]
47. `Kn5Writer.cpp:4062-4075` - WriteCarModel's comment and IsBrushedFinish's comment both sit above `IsMetalClass`. [H]
48. `Kn5Writer.cpp:4149-4151` - "One flat texture per material ... Real textures are the next step" is stale. `4154-4155` - "three txMaps, one flat normal, one detail" = 5 but `PLACEHOLDER_COUNT = 7` (4156). [H]
49. `Kn5Writer.cpp:4420-4430` - grain comment cites MI_CarbonFiber results; carbon never reaches this branch any more (drawn at 4313). [M]
50. `Kn5Writer.cpp:5008-5009` - "BuildDdsMipped clamps its taps": BuildDdsMipped has no taps (taps are in the bake); `5016-5021` mentions a "256 floor" that applies only inside the carbon branch. [H]
51. `Kn5Writer.cpp:5434` - orphan "MultiMap stand-ins are always written" line merged into the pmaps comment. [L]
52. `Kn5Writer.cpp:5573-5575` says mid-grey txDetail "would have halved brightness" while `5595-5599` says a detail overlay is neutral at mid grey and car_paint.dds IS mid grey; `5601` refers to "the note below about A8L8" which is above (5584-5586). Contradictory. [H]
53. `Kn5Writer.cpp:5784-5798` - three stacked historical comments ("Cutout materials only" then "No longer cutout-only") for one line. `5826-5836`, `6141` "Carbon adds a fifth" - carbon no longer uses NMDetail. [H]
54. `Kn5Writer.cpp:6245-6257` - the "DECIDED ONCE, HERE" wantsBack comment sits above the steering collection; `wantsBack` is computed at 6412. [H]
55. `Kn5Writer.cpp:6881-6888` - "No geometry hangs off it ... the wheel simply does not turn": steering parts now hang off STEER_HR and turn. [H]
56. `Kn5Writer.cpp:7299-7303` - collider comment says the car model carries the ground offset on its ROOT dummy; it is on BODY / COCKPIT_HR / turning nodes (6556-6559). [H]
57. `Kn5Writer.cpp:7187-7188` - "Sixteen frames over sixty degrees" - swing is per car (e.g. -10..+20 = 30 deg in h:123). [L]

### Dead / duplicated code
58. `Kn5Writer.cpp:4181-4201` - tint max/min/luminance/`lens` computed then `(void)`-discarded; the same lens test is recomputed at 5700-5707. [H]
59. `Kn5Writer.cpp:5225` - `textureCount++` per material is thrown away by `textureCount = 0` at 5348. [H]
60. `Kn5Writer.cpp:6755-6773` - `discKids`/`cornerKids` counted and unused in the HUB loop; the same lambdas and counts are re-declared at 6832-6851. [H]
61. `Kn5Writer.cpp:7102` - `if (!propParts[p].empty())` always true (checked at 7080). [H]
62. `Kn5Writer.cpp:226-247` (`halfTurn`) and `h:107` `steerSign` - no caller uses them now. [H]
63. `Kn5Writer.cpp:2772` - ORs in 0x20000 (MIPMAPCOUNT) that `BuildDdsHeader` already set (2586). [L]
64. `Kn5Writer.cpp:345` - `HullRing` arrays sized 16 for 10 radials. [L]
65. `Kn5Writer.cpp:4839-4866` and `3505-3537` - two copies of the 2x2 box-halving loop (lens cap vs `CapImage`). [L]
66. `Kn5Writer.cpp:3983-4060` vs `4092-4147` - wheel/axle fallback math and header writing duplicated between placeholder and real writer (the placeholder lacks the wheelPlane guard). [L]
67. `Kn5Writer.cpp:4311, 4898, 5022, 5098, 5355, 5838, 6168` - `ShadeClassOf` recomputed repeatedly per material (string lowercasing each time) although the result is stored only at 5780; comment 5245-5247 explains why it cannot read the stored field. [L, perf]
68. `Kn5Writer.cpp:5292-5402` - the whole weave-map (`wv_`) path now only fires for a material with a clear-coat weave map not named "Carbon", which per 3236-3242 does not occur in the measured fleet - near-dead. [M]

### Magic numbers worth a named constant (all intentional, documented inline)
Glass alpha clamp 8/250 and frosted 235 at width >= 64 (4225-4248); saturation 40 lens test (4198, 5707); grain meanSat 12 / mean 8 / tint 16 and 245 (4367-4418); lerp 0.85 / 0.001 / 0.99 (4494-4519); diffuse cut 1%..95% (4558); stamp barely cuts 10% (4701), glass over-cut 90% (4725); mostlyCutAway 50% (6652); ShrinkMask 2% floor 64 (5127); bake 512..2048, carbon aspect 1.02..8, floor 256, lens 512 (4992-5058); CapImage 512; datumGap tolerance 0.05 m (1734); snap cos45 0.7071 (1420); tilt 0.5 deg gate, flatness 0.7, 15 deg (1469, 1620); weld 1e4 (0.1 mm) (1132); FlipPart sink 1 mm (1212); bake bleed -0.002, taps cap 8 (2975, 3015); steering eye offsets 0.85 / -0.02 / +0.20 (6897-6900); wheelbase fallback 1.2 m, bounds * 0.68 / 0.44 (4119-4130); hull 8x5, band 0.75, bins 32, substantial 20% (333-334, 451, 524, 568); collider 0.92/0.95/0.12/0.2 (7250-7270); pi written as 3.14159265 in four places (120, 1475, 2688, 6975).

### Precision notes
- `Kn5Writer.cpp:1475` uses 3.14159265f while `120` uses 3.14159265358979f - fine in float, just inconsistent.
- `Kn5Writer.cpp:1601-1603` projects float positions through double n then casts to float - ok, but mixes precision within one comparison.
- `Kn5Writer.cpp:2855` - determinant epsilon 1e-12 on float uv differences is below float resolution for most inputs, so near-degenerate slivers produce huge ratios (median protects the result).
- `Kn5Writer.cpp:1274-1275`, `2904-2905` - crop span epsilon 1e-9f is effectively "exactly zero" in float.

## acTweaker and tools

### Bugs / behaviour
1. **[fixed 2026-09-13, not yet checked in game]** **run_tests.py:85, 163-197, 225-253 (via actweaker.py:278, 435)** - `run_window` builds CarPicker/PathsDialog with a fresh `{}` but `reorder()` and `PathsDialog.save()` call `save_settings`, which writes the REAL `acTweaker/settings.json`, wiping the user's `car`, `cars_root`, `library`, `exports` etc. every test run (current file holds only `{"sort": "recent"}`). - H
2. **[fixed 2026-09-13, not yet checked in game]** **actweaker.py:769-772, 1003** - The Recording folder box is never cleared when the picker changes car, and `run()` only recovers the folder when it is empty/missing, so "Install recording" after switching cars installs the PREVIOUS car's recording onto the new car. - H
3. **[fixed 2026-09-13, not yet checked in game]** (recordings now per car: '<car> (<engine>)') **enginesim.py:263-269, 363-365; esrecord.py:343** - Recordings are keyed by the engine model name, which is not unique across cars (staged engines show two "Qualibomb", two "Twincharged", "Mayonaise Road 5.7L" twice, two "Test"); cars sharing a name overwrite each other's recordings and `recording_for` can return another car's set. - H
4. **[fixed 2026-09-13, not yet checked in game]** **actweaker.py:799-801** - "Install recording" calls `enginesound.install` without `electric=True`, so re-installing an EV this way (e.g. after a re-export) drops the gear-sound mute; also "Open recorder"/`run()` recovery (actweaker.py:725-751, 773-776) will stage/look up the combustion engine.mr for an electric car. - H
5. **enginesound.py:1547** - `mirror_to_export` calls `enginesim.find_export(car)` without the user's configured `exports` path, so with a non-default export folder the block is silently never mirrored. - H
6. **enginesim.py:263, 365; esrecord.py:343** - Engine name from engine.mr is used verbatim as a folder and file prefix; characters illegal on Windows (`: / \ ? * " < > |`) in an Automation engine name would raise OSError mid-job. - M
7. **enginesound.py:474** - `read_interior` reads the first `VOLUME` of any section; it only works because the exporter writes `[INTERIOR]` before `[EXTERIOR]` (acExporter.lua:11143-11149). - M
8. **[FIXED 2026-09-16]** **enginesound.py:1293-1296** - If ext_config.ini contains the open marker but not the close marker (hand edit, truncated write), everything after the open marker is discarded, destroying user/exporter content. - M
    *Only our own orphaned [SCRIPT_...] section is dropped now; what follows it is kept.* Confirmed by running both versions: with the closing marker missing, the original lost the exporter's lamp and display sections and their comments in all three cases tried (orphan before our section, orphan straight onto the exporter's sections, orphan from the old acTuner name). `check_orphan_marker` in test_enginesound.py.
9. **[FIXED 2026-09-16]** **actweaker.py:83-94** - `load_settings` swallows JSON errors (a corrupt file becomes `{}` and is overwritten on next save); `save_settings` swallows write errors, is non-atomic and leaves the file handle to GC. - M
    *A file that exists but cannot be read is moved to settings.json.broken before defaults are used.* The save half was already atomic (temp file then os.replace) by the time this was looked at. Confirmed by running both versions: after one save, the original had destroyed the broken file's content entirely. It also returned a JSON list as if it were settings, which would have crashed on the first lookup; that now gives defaults too. `test_settings.py`, registered in run_tests.py.
10. **esrecord.py:145-146, 193-195** - `Recorder` does a process-wide `os.chdir` from a worker thread; any concurrent relative-path work (e.g. Package car with a typed relative path, Tk file dialogs) runs against the recorder folder. - L/M
11. **esrecord.py:361; actweaker.py:586-588** - Worker threads call `app.after()` (Tk) directly; Tkinter calls from non-main threads are not guaranteed thread-safe, contrary to the comment "it only queues". - L/M
12. **[FIXED 2026-09-16]** **packagecar.py:101** - Default zip output is `dirname(car)` = `content/cars` itself, dropping a zip among installed cars (and a re-package of a car whose folder contains an old zip would include it). - M
    *A car directly inside content/cars with no output folder given now packages to Downloads.* Reachable from the UI: the Package tab passes nothing when its folder box is empty, which it is on first use. A car anywhere else still packages beside itself. The log now says where the zip went. The second half of the claim is not so: the zip goes in the car's PARENT, never inside the car, so a re-package cannot include an old one. `check_default_folder` in test_packagecar.py; the original fails it.
13. **packagecar.py:138** - If the car already contains `README.txt`, the archive gets two entries with the same name (zipfile duplicate-name warning; extractors pick one). - L
14. **[NOT A LIVE PROBLEM - NOTED]** **packagecar.py:79-89, 144-147** - Any `sfx/*.bank` triggers the "Kunos content, not for redistribution" warning, including the exporter's own silent bank (`silent.bank`), contradicting archive/silent-bank.md. - M
    *Every exported car carries a BORROWED bank, so the warning is correct on all of them.* Measured: all 42 banks in our exports are 21 to 50 MB recordings; not one car uses the silent bank, which is parked and off by default (archive/silent-bank.md). And the fix proposed above cannot work as written: both banks are written under the SAME name, sfx/<car>.bank, so there is no silent.bank to skip. Size would mostly tell them apart (silent 1.44 MB, smallest real primary bank in the library 2.76 MB) but the library also holds near-empty stub banks, so it is a guess. When the silent-bank route resumes, have the DLL record which bank it wrote and let packaging read that.
15. **carlibrary.py:174** - `os.listdir(root)` in `discover` is unguarded; a permission error on a cars folder crashes the picker at startup. - L
16. **carlibrary.py:176-178** - De-duplication by folder name across roots hides a same-named car in a second AC install without notice. - L
17. **paths.py:152-154, 185-226** - Tool search stats drive roots C:\ D:\ E:\ F:\ to depth 2 at first panel build; can be slow or trigger removable/network drive delays on startup (cached afterwards). - L/M
18. **enginesim.py:200-201; actweaker.py:416** - "Assetto Corsa cars" path is validated only with isdir, so any folder saves (unlike the picker's own `resolve_root` correction). - L
19. **[FIXED 2026-09-16]** **propspanel.py:196, 306-328** - `settings` unused; the "This car" marker list is neither linked to the picked car nor persisted - closing the app loses it. - M
    *The list is saved now, as the markers' own text (settings.json, `prop_markers`), on every add, read, remove and clear, and comes back when acTweaker reopens. The list also shows each marker's text beside its description.* Deliberately NOT linked to the picked car: markers go into a car's description in Automation, before there is any AC car to pick. Checked in run_tests.py's window test: saved after adding, restored by a fresh panel, removal and clearing saved too.
20. **propmarkers.py:269** - `int(float(fields[0]))` silently truncates a fixture like `60.7` to 60 when reading a description. - L
21. **evsound.py:175** - `startswith('TYPE')` would match any key beginning with TYPE (e.g. `TYPE_X`) in [MOTOR]. - L
22. **enginesound.py:1454, 1499** - `flutter.wav` is copied into every turbo car even when SURGE==0 and the script never references it (dead weight in the car). - L
23. **enginesound.py:1653** - channels/rate come from the last file read; mixed-rate or mixed-channel sets are not detected and would be written with one header. - L
24. **test_esrecord.py:96-100, 164-174** - The live recording test compiles whatever car is currently staged in the bundled `main.mr`, so its pass/fail depends on the user's last staged engine. - M
25. **tools/revsweep.py:38-55** - Takes the FIRST 3-5 digit number as rpm, the exact "R271 Clone" bug fixed in `enginesound.sample_rpm`; ESRecorder sets with numbers in the engine name render wrongly. - H

### Stale docs vs code
26. **README.md:9-17** - Nested/unbalanced code fences: the run_tests block is inside the actweaker block. - H
27. **README.md:1-152** - Documents only Engine sound and "Driver pose, dashboards not built"; no mention of Package car, Prop markers, Flames retirement, Tyre sidewalls, EV route is there but Package/Prop are absent. - H
28. **README.md:98-100** - Says a re-export removes the block and you must re-run; code now mirrors the block into the export and the DLL carries it over (enginesound.py:1532-1567; ExportManager.cpp:9131-9132). - H
29. **actweaker.py:611, 741; enginesim.py:240, 332, 344** - Messages say "Use Locate tools..."; the button is "Paths...". - H
30. **actweaker.py:784; actweaker.py:514** - "press Prepare" / "Filled in for you by Prepare"; the button is "Open recorder". - H
31. **enginesim.py:331-333** - "Found neither ESRecorder nor engine-sim" ignores the bundled library that is the primary target. - M
32. **esrecord.py:139-140** - "Point acTweaker at ESRecorder" although the library is bundled; **test_esrecord.py:176-178** says "ESRecorder is not installed" when the bundled library is missing. - M
33. **enginesim.py:52 vs enginetools/README.md:44** - RECORDER_URL `github.com/DDev247/EngineSimRecorder` vs README/licence `github.com/DDev247/ESRecorder`. - M
34. **enginetools/README.md:21, 31-33** - Says five IRs named `mild_exhaust_0`, `mild_exhaust_0_reverb`, 256 KB, total 1.2 MB; actual files are `mild_exhaust.wav`, `mild_exhaust_reverb.wav` (as test_enginesim.py:95-97 expects) plus `generated_exhaust.wav`, `minimal_muffling_01_short.wav`, and `archive/`, `sharp/`, `smooth/` folders. - H
35. **enginesound.py:1571** - `install` docstring "Convert a BeamNG export's engine samples" describes the removed, licence-barred route. - H
36. **run_tests.py:5-13; run tests.bat:2** - "Three kinds of check", "a fake BeamNG export", "both headless suites" - there are nine suites plus the window, and no BeamNG export. - H
37. **actweaker.py:112-115** - CarPicker docstring says it "has to REFUSE work" for shadowed cars; nothing blocks a job on a non-editable car (only greyed in the list). - M
38. **actweaker.py:1023-1024** - Driver pose "Not built yet", but a CSP app `assettocorsa/apps/lua/acTweakerDriver/` (driver_base_pos.knh position editor, 2026-09-02) exists in the game install. - M
39. **acTweakerFlames/manifest.ini - FIXED 2026-09-16.** Both CSP apps are in the repo now, at `acApps/`, and are installed from there rather than living only in the AC install. The manifest no longer calls itself a read-only probe while saving flames.ini, and `tools/test_apps.py` now fails on that exact combination - a description claiming "read-only", "changes nothing" or "proof of concept" while the script calls `io.save`. Two real bugs came out of the same read: the flames editor wrote an EMPTY `[HEADER]` on a car that had no flames.ini (the defaults were filled in only after a file had been parsed, so the one case needing them missed out), and the pose editor's "Reload from file" reverted its own bone list while leaving the DRIVER where he had been dragged, so app and car disagreed until the next car reload. - H
40. **sounds/NOTICE.txt:1-26** - Covers only skid and wind; turbo/whine/whine_screw/whine_centrifugal/blowoff/flutter (from tools/makesound.py) are unmentioned, and buildsounds.py regenerates NOTICE.txt from its template so hand additions would be lost (buildsounds.py:155-161). - M
41. **flames.py:5-7** - Docstring calls it "the right first job for the model view"; the model view (carmodel.py) was retired (actweaker.py:1007-1010). - L
42. **test_packagecar.py / packagecar.py:47-49** - Archive README tells users the exporter has no bank of its own, but a silent bank exists and is selectable (archive/silent-bank.md:45-53). - L

### Dead code / unused
44. **enginesound.py:56-58** - `NAME` regex is no longer used (replaced by `sample_rpm`). - H
45. **enginesound.py:583, 1196-1258** - `diagnose` path unreachable from the UI (no caller passes it); likewise `ambient_sounds=True` has no UI (enginesound.py:1570, archive/silent-bank.md:51-53). - M (intentional, but undocumented to users)
46. **actweaker.py:463-466** - `PathRow` zip-file browse branch unreachable: both engine-sound rows use `pick_dir=True`, although `Source` supports zips. - M
47. **flames.py** - Not imported by the app; kept only for test_flames.py. - H (intentional per test_flames.py:1-6)
48. **packagecar.py:57** - `_wanted(root, names)` ignores `root`. - L
49. **propspanel.py:13 & 247** - Axis colours duplicated literally. - L
50. **enginesound.py:1417-1419** - `vgt` and `bearing` parsed but unused by build_lua. - L
51. **enginesound.py:1005** - `% (0.85 * 1.0)` magic multiplier left from tuning. - L
52. **actweaker.py:44-46** - `LOADED` staleness check omits evsound, propmarkers, propspanel, flames, theme, so edits to those are not flagged. - M

### Fragile paths / environment
**[FIXED 2026-11-30 - tools/localpaths.py]** 53. **tools/checksusp.py:16, constants.py:31, enginedyno.py:33-34, matdump.py:17-18, regen_mr.py:17-21, steergeom.py:21-22, trimap.py:22-23, vgeometry.py:25-26** - Hardcoded `<home>/...`, `D:/SteamLibrary/...`, and obsolete `storage-folder/esrecorder-0.1.1` / `engine-sim-build_0_1_11a` paths; `regen_mr.py` does not stage into the bundled `enginetools` the app now uses. - H
54. **tools/regen_mr.py:21** - `LUA` is relative to cwd (must run from EXPORTER/). - M
55. **acTweaker/enginetools/es/assets/engines/** (22 staged personal cars + probe_*), **es/assets/main.mr**, **es/error_log*.log** - user/runtime state written into the "bundled, nothing here is ours" folder; distributing acTweaker as-is ships them. - M
56. **tools/test_*.py** - No runner: `run_tests.py` covers only acTweaker suites, so exporter Lua regressions are only caught if each file is run by hand; all but test_scopes hard-require lupa. - M
57. **test_enginesound.py:396-400; test_propmarkers.py:155-160** - Without lupa the Lua execution checks are skipped yet the suite exits 0, so run_tests shows "ok" with the most important checks untested. - M
58. **enginesim.py:235-250** - Export lookup requires the content/cars folder name to equal the export folder name; renaming the installed car breaks Make engine sound (documented in comments, not in UI/README). - L
59. **README.md:19** - "Needs nothing but Python 3" understates: Windows, 64-bit Python 3.8+ and the VC++ x64 runtime are required for recording. - M

## Future work (not bugs)

These are not defects and nothing here is wrong today. Kept so the reasoning is not re-derived.

60. **COSMIC suspension, for the three types AC cannot express (noted 2026-09-15).** CSP adds a
    suspension `TYPE=COSMIC` that takes explicit rigid bodies, joints and sliders instead of a
    preset archetype, so any topology can be simulated. That retires the premise at
    `acExporter.lua:5334` ("Automation names eight types; AC models three ... AC has nothing
    nearer for them").

    Measured over 84 exported axles: 69 are already exact (57 DWB, 7 STRUT, 5 AXLE), and the
    approximations are 5 multilink, 4 pushrod and 2 torsion beam, plus 4 older exports that
    predate the `; automation:` comment.

    Ranked by what it would buy:
      * TORSION BEAM was the real one - **DONE 2026-09-15, not yet driven.** The beam's roll
        coupling is now added to `[ARB]` by `CACExporter.AxleARB`, at 0.096 of the axle's own
        spring roll stiffness (one ordinary rear bar, the fleet median over 121 cars). Covered
        by `tools/test_torsionbeam.py`. That removes most of the reason to want COSMIC here.
      * PUSHROD is a motion-ratio story and motion ratio is reachable inside DWB.
      * MULTILINK is kinematically wishbone-like; DWB is an honest model.

    Scope if it ever happens: THREE TEMPLATES, NOT 84 CARS - one topology per Automation type,
    scaled by track, wheelbase and roll centre exactly as `BuildWishboneCorner` already scales a
    wishbone from `carParameters.h_rf`/`h_rr`. We synthesise hardpoints today, so the absence of
    real pickup points is not the blocker it first appears to be.

    Costs: CSP becomes mandatory (the user's call, 2026-09-15: acceptable, since CM users have
    it), CSP's own docs warn it is easy to crash the game with, and AC's physics rate punishes
    stiff linkages through ODE. Docs: https://cup.acstuff.club/docs/csp/cars/cosmic-suspension
    Only two cars in the readable library use it (`bstmm_alfa_156_2003`,
    `wsc_legends_alfa_romeo_tipo_33`), so there is little to copy from.

61. **The anti-roll bar figure was written in the wrong units - FIXED 2026-09-15, not yet
    driven.** `[ARB]` used to take `SuspensionDetails.*.ARBStiffness` verbatim. That figure is
    the twist rate of THE BAR in Nm/rad; AC wants the bar's contribution to ROLL stiffness.

    Two confirmations, neither a guess. Camshaft's BeamNG exporter states it outright ("the
    twist rate of the bar in nm/rad"), and the deep dump settles the scale: `ARBStiffness` is
    exactly `ARBFraction * 10000` and `SwayBars.WeightPerStiffness` is 10, so a full bar weighs
    10 kg - and a 10 kg steel anti-roll bar really does twist at about 7000-10000 Nm/rad.

    Now converted as a U-bar, `K = 4*C*b^2/a^2`, with links at `track/2 - 0.15`. The ARM is the
    one thing Automation does not export, so it is calibrated: **0.35 m**, which puts our bars
    at 0.250 of spring roll stiffness against the fleet's 0.252 AND our implied body roll at
    1.25 deg/g against the fleet's 1.28 - two figures agreeing on one constant, with nothing
    fitted to the second. It is also inside the real range for a bar arm, 0.2 to 0.35 m. The
    0.15 m in the BeamNG exporter is where their jbeam attaches, not a lever: it gives 5.4x
    stiffer bars, one car at 443991 Nm/rad where no AC car exceeds 24200, and 0.66 deg/g.

    **THE BAR TRAVELS AS A TOKEN, and the first attempt at this was wrong.** Sizing it in the
    Lua uses `GetCarParameters().*TrackWidth`, the track Automation REPORTS, and the exporter's
    own hub measurement disagrees - by 51 mm on a hot hatch, 425 mm on a lifted truck, and
    catastrophically on the three-wheeler, where Automation claims 1.32 m for two coincident
    rear wheels that measure 0.061 m apart. A single-wheel guard written against Automation's
    figure therefore never fired, and the re-export still carried a 15392 Nm rear bar. Since the
    bar goes as track SQUARED, this matters on ordinary cars too.

    Now `@@GEO:ARB_<axle>|<fallback>|<twist>|<beam>|<arm>|<inset>|<multiplier>|<step>@@`, the
    same trick `TYRE_FIT` uses for the tyre radius: the script sends the FORMULA and every
    constant, the DLL evaluates it against the measured track, and the fallback is the script's
    own answer so a car with no measured hub writes what it always did. `b` going negative IS
    the single-wheel test and needs no separate flag - a coincident pair puts the drop links
    inboard of the centreline, so that axle gets no bar and no beam either.

    The setup slider's ends are the SAME token at multipliers 0.4 and 2.0, because a range
    built from the script's number around a bar the DLL re-sized would open off-centre - the
    trap toe fell into.

    A dead axle therefore ships `[ARB_REAR] MIN=0 MAX=0`, which LOOKS wrong and is not: a
    zero-width slider is idiomatic AC, 13 sections across 5 readable cars, four of them
    `[WING_0] MIN=MAX=0` exactly. Leave it alone.

    Confirmed in the exported files 2026-09-15: the three-wheeler writes `FRONT=14048 REAR=0`
    with the front slider bracketing it at 5600-28100, and no token survives unresolved.

    Covered by `tools/test_arbscale.py`, which mirrors the DLL's arithmetic so the two cannot
    drift apart. **`ARB_ARM_LENGTH` is the one number to move if cars come out too stiff in
    roll**, and it moves everything by its square.

62. **Liveries, even if only on the main body (noted 2026-09-16).** Suggested by the user: a way to
    give an exported car a livery - a painted image, as AC skins usually carry - worth having even
    if it can only cover the body shell and not the fixtures.

    What is already there, so this is not re-derived: Automation's OWN decals and sponsors
    already export, as materials with their own opacity maps baked into the default skin (see the
    layered-decal fix). What is missing is a livery made OUTSIDE Automation, swapped per skin.

    The obstacle is the mapping, not the file. Body paint has no diffuse map today - each colour is
    a flat swatch shared by every material of that tint, which is what the CM paint shop recolours -
    and Automation's own UVs are pre-tiled (60-130 repeats per metre), stretched and rotated, so no
    image can be painted through them. AC also reads only one UV set, and the stamp cutouts already
    depend on it. So a livery needs a GENERATED layout for the body shell: the same move as the
    grille and grain re-projection, but one layout a person can paint on, such as side, top, front
    and back projections laid out on one sheet.

    Open questions before starting: whether a body with its own layout can still keep the stamp
    cutouts and the paint shop working, and how the exporter would supply a template image
    showing where each panel lands.

- **[FIXED 2026-09-16]** acTweaker prop markers: only "Copy all" could copy from the marker list, never a single marker. Added "Copy selected" (and Ctrl+C on the list), copying the picked markers in list order; checked on the real clipboard in run_tests.py's window test (none picked, one, two picked out of order).
