# How the exporter works

A walkthrough of the Automation → Assetto Corsa exporter as the code stood on 2026-09-13: the plugin
Automation loads, the Lua script inside it, the model writer, and acTweaker. It is written to be
learned from, so it explains *why* things are done the way they are as well as *what* happens, and
it points at the exact file and line so every claim can be checked.

Line numbers drift as the code changes. Treat them as "look around here", not as addresses.

Note: This document was assembled from a complete read of the source. It describes what the code
does; where the code and its own comments disagree, the code is what is described here. The
separate `ISSUES.md` lists everything that looked wrong during that read.

---

## The pieces

| Piece | Language | Where | Job |
|---|---|---|---|
| The plugin | C++ DLL | `acExporter/acExporter/*.cpp` | What Automation loads. Receives meshes, textures and the script's output, measures the car, writes the model and most visual files. |
| The script | Lua | `acExporter/acExporter/Resources/acExporter.lua` | Embedded in the DLL as a resource. Runs *inside Automation* with access to the car's data, and writes every physics file as text. |
| The model writer | C++ | `Kn5Writer.cpp` / `Kn5Writer.h` | Turns the captured geometry into `model.kn5` and `collider.kn5`: node tree, materials, shaders, textures. |
| acTweaker | Python + Tk | `acTweaker/` | A desktop tool for what an export cannot do from inside Automation: engine sound, packaging, prop markers. |
| Tools and tests | Python | `tools/`, `acTweaker/test_*.py` | Developer utilities, and tests that run the real Lua script offline through `lupa`. |

`ExportManager.cpp` (about 14,300 lines) holds the plugin's logic; `dllmain.cpp` is only the SDK
callback surface. `Image.cpp` and `Mesh.cpp` come from Camshaft's SDK sample and handle PNG/JPEG/DDS
and debug OBJ files.

### Why there are two halves

Automation gives a plugin two very different kinds of access, and the design follows that split:

- **The Lua script** can read Automation's whole car model — engine curves, suspension figures,
  tyre data, the fixture list, paint names, the car's description text — but it cannot see a single
  vertex. So it computes all the physics and writes it out as text.
- **The DLL** receives the geometry — body mesh, fixtures, wheels, exhaust, textures, camera
  positions — but almost none of the car's data. So it measures what it can see and writes the model.

The two halves meet in three places, all described below: a private "geometry channel" from the
script to the DLL, placeholders (tokens) in the script's files that the DLL fills in with measured
numbers, and a few named strings.

---

## One export, start to finish

```
Automation                      DLL (dllmain.cpp -> ExportManager)          Lua (acExporter.lua)
----------                      ----------------------------------          --------------------
show exporter options   ---->   GetRequiredStringData / BoolData
user presses Export     ---->   BeginExport -> Init (options, folder)
                                GetLuaFile  (hands over the script)  ---->  DoExport runs
                                SaveLuaFile  <----  Files table: data/*.ini, luts, ui, private channels
                                AddLuaStringData <- engine litres, rpm, cylinders...
geometry callbacks      ---->   SetStampTexture, AddBodyMesh, AddCameraPositions, AddChassis,
                                AddWheelPair x2, AddFixtureMeshes, AddEngineMesh(Instance),
                                AddExhaust, GetPreviewTransformData (car bounds), AddPreviewImage
EndExport               ---->   SaveImages, then SavePlaceholderModel = the whole build:
                                measure -> place fixtures -> ground datum -> rake -> floor ->
                                simplify -> merge -> model.kn5 -> ini files -> report ->
                                FlushPendingFiles (resolve tokens, write held-back files)
```

### 1. Options and the export folder

Automation asks the DLL for its options before anything else (`dllmain.cpp:86-296`). There are six
text boxes and eleven checkboxes; their exact meaning is in the guide. `BeginExport` creates the
manager singleton and calls `Init` (`ExportManager.cpp:69-217`), which reads the options, cleans the
folder name (`\/:*?"<>|` become `_`) and creates `Documents\Assetto Corsa Export\<Folder Name>`.

BeginExport also asks Automation not to atlas textures and to pre-scale UVs
(`dllmain.cpp:332`): atlased text decals came out garbled, and pre-scaled UVs mean the mesh UVs can
be used as they are.

### 2. The script runs

Automation takes the Lua script from the DLL (`GetLuaFile`, `dllmain.cpp:775-844`) and runs its
`DoExport(CarCalculator, CarFile)` (`acExporter.lua:8874`). DoExport builds every text file in this
order and returns them as a `Files` table plus a few `Data` strings:

| # | Builder | Produces |
|---|---|---|
| 1 | `BuildEngineIni` | `data/engine.ini`, `data/power.lut` |
| 2 | `BuildDrivetrainIni` | `data/drivetrain.ini` (and fills the shared `GEARING` table) |
| 3 | `BuildBrakesIni` | `data/brakes.ini` (with a `DISCS_GRAPHICS` token appended) |
| 4 | `BuildElectronicsIni` | `data/electronics.ini`, `abs.lut`, `traction_control.lut` |
| 5 | `BuildCarIni` | `data/car.ini` |
| 6 | `BuildSuspensionsIni` | `data/suspensions.ini` (and fills `ROD_LENGTH_METRES`) |
| 7 | `BuildTyresIni` | `tyres.ini`, thermal and wear luts, benchmark-tyre luts, `ai_tyres.ini` |
| 8 | `BuildAeroIni` | `data/aero.ini`, `aero_unit.lut`, active-aero luts |
| 9 | DRS | `data/drs.ini` (active-wing cars only, see ISSUES) |
| 10 | `PropMarkers` | `analog_instruments.ini`, `extra_animations.ini`, `wing_animations.ini` |
| 11 | electric only | `ers.ini`, `kers_coast.lut`, `kers_torque.lut`, `kers_gas.lut`, `ctrl_ers_0.ini` |
| 12-14 | fixed | `lods.ini`, `ai.ini` (via `BuildAiIni`) |
| 15 | `BuildSetupIni` | `data/setup.ini`, `gear<n>.rto`, `final.rto` |
| 16 | geometry channel | `__exporter_geometry.ini` (private, never written to disk) |
| 17 | `FixtureTypeList` | `__exporter_fixtures.ini` (private) |
| 18-22 | small files | `fuel_cons.ini`, `driver3d.ini`, `dash_cam.ini`, `proview_nodes.ini`, `skins/default/ui_skin.json` |
| 23 | `BuildUiCarJson` | `ui/ui_car.json` |
| 24 | | `<Platform> - <Trim>.car` (the source car file) |
| 25 | probes | `automation_api_dump.txt` |
| 26 | sound data | `extension/engine_sound.ini`, `engine-sim/engine.mr` |
| 27 | | `Data` strings for the DLL's sound-bank choice |

`colliders.ini` and `cameras.ini` are deliberately **not** written by the script: the DLL writes the
collider from measured geometry, and a generated cameras.ini broke camera behaviour in testing.

### 3. The DLL receives the script's files

Every file the script returns arrives at `SaveLuaFile` (`ExportManager.cpp:13985`), which routes it:

1. The name is recorded, so stale optional files can be deleted later.
2. `__exporter_fixtures` is parsed into `m_FixtureTypeList` and never written.
3. `__exporter_geometry` is parsed by `ReadGeometry` (`:278`) and never written.
4. `driver3d.ini` is replaced when the Driver checkbox is off (it names `invisible` if the user has
   `content\driver\invisible.kn5`, otherwise `__no_driver`).
5. With the Benchmark tyre checkbox off, the benchmark luts and `ai_tyres.ini` are dropped and
   `tyres.ini` is cut at the `; ==== standard benchmark compound` marker line.
6. Any file containing `@@GEO:` or `@@GEODIV:` is **held back** until the end of the export.
7. Everything else is written immediately.

### 4. Geometry arrives

The geometry callbacks only copy data into the manager's model (`m_Model`); nothing is built yet.
Texture pixels are not even valid until `EndExport`, which is why textures are kept as pointers.

- `AddBodyMesh` → `CaptureMesh(mesh, "BODY")`
- `AddFixtureMeshes` → `CaptureFixture` for every mesh (Automation calls it per mesh, not per fixture)
- `AddWheelPair` → `MeasureTyre`, then `CaptureWheels` if Detailed wheels is on
- `AddEngineMesh(Instance)`, `AddChassis` → `CaptureExtraMesh` when their checkbox is on
- `AddExhaust` → always records the exhaust **line** (`CaptureExhaustPath`); the meshes are kept whole
  or only their tips (`CaptureExhaustTip`) depending on the checkbox
- `AddCameraPositions` → driver eye and bonnet camera
- `GetPreviewTransformData` → `SetCarBounds`: the only place the car's overall bounding box reaches
  the plugin

### 5. EndExport: the build

`EndExport` (`dllmain.cpp:338`) calls `SaveImages` and then `SavePlaceholderModel`
(`ExportManager.cpp:11791`). The name is historical: early on it wrote a box. It is now the whole
build, about 2,000 lines, in this order:

| Phase | Steps | Why this order |
|---|---|---|
| Measure | wheelbase from the tyre matrices; per-axle tyre radius from the tyre meshes | every later step uses these numbers |
| Place | `PlaceFixtures` puts captured fixtures on the car; `MirrorMissingExhaustTip` | fixtures arrive in their own space |
| Datum | ground height (up to five routes, see below), wheel planes, body Z shift, driver eye | the model and every ini file must agree on where the road is |
| Attitude | `RakeBody` tilts the body; `RebaseCorners` moves brakes and suspension into place | before anything is merged |
| Mesh work | `BuildFloorPan`, `SquareUpPerforationUVs`, `SimplifyParts`, `MergeParts` | simplify while each part is still one fixture; merge last |
| Model | `WriteCarModel` → `model.kn5` (placeholder box on failure); `WriteCollider` → `collider.kn5` | |
| Visual files | colliders, lights, digital instruments + dash screen, CSP config, driver pose, sound bank, flames, mirrors, shadows, LOD config, paint shop | all need the merged mesh names |
| Report | `geometry_report.txt` | written *before* the tokens are resolved |
| Finish | `FlushPendingFiles`: resolve tokens and write the held-back script files, delete stale optional files; touch the folder date | |

---

## Coordinate spaces and datums

Most of the hard bugs in this project came from mixing up spaces. These are the facts the code relies
on; knowing them makes most of the rest readable.

- **Units.** Everything Automation hands over is in **centimetres**. The DLL stores metres.
- **AC's axes.** +Y is up, +Z is forward, and **+X is the car's left** (Kunos put `WHEEL_LF` at +X;
  left-hand-drive cars have their driver eye at +X).
- **Automation's fixture list** stores a position as (lateral, forward, **up**), while mesh matrices
  are (lateral, **up**, forward). The two also keep their heights against **different vertical
  datums**, a constant per car (15.7 cm on one car, 73.2 cm on another). `BuildFixtureAlignment`
  measures that offset instead of assuming it.
- **Matrices** are row-vector and row-major, with the translation in elements 12–14. A mirrored
  fixture carries its reflection inside its 3×3 (a negative determinant); the code does not mirror
  it again, it only repairs triangle winding (`FixWinding`).
- **Interior fixtures arrive with an identity matrix.** Automation conforms them before handing them
  over, so their orientation exists only in the fixture list's rotation fields. This is why the
  steering-wheel rake and tilted gauges need special handling.
- **Three different "ground" spaces.** The body mesh vertices have their own origin; the wheel
  matrices, the exhaust line and the preview camera box are ground-based. The ground datum
  `m_Geometry.groundY` is the road in vertex space, and "lift" (`-groundY`) moves vertex-space geometry
  onto the road. Anything that is already ground-based must *not* be lifted again — the flames that
  sat 30 cm too high were exactly this.
- **The wheelbase midpoint** is AC's model origin. `bodyShiftZ` moves the body so the axle midpoint
  lands on zero; every consumer of body-space positions has to add it.
- **16-bit indices.** kn5 meshes use 16-bit indices, so chunks are capped (65,000 vertices at capture,
  60,000 when merging).

### Finding the road

The ground datum is tried in order until one route works (`ExportManager.cpp:11887-12253`):

1. a tyre mesh that looks placed (in practice never fires),
2. the front brake hub centroid, one tyre radius below it,
3. the front tyre matrix,
4. the front hub matrix,
5. the preview camera box (`body mesh min Y - box min Y`).

The report's "Ground" section says which route was used and why the others failed.

---

## The Lua script

### Rules of the sandbox

The script runs in Automation's restricted Lua. Three facts shape everything in it
(`acExporter.lua:1-77`):

- **There is no `pcall` in the game.** `SafeCall(f, ...)` only protects against `f` being nil; in
  game it calls `f` directly, so *any* error kills the whole export and no files are written. The
  offline test harness does have `pcall`, which is why a crash can pass tests and fail in game. The
  file's rule: never call an engine method that has not been shown to work.
- **`Sub(parent, name)`** is the nil-safe way to index tables; it does not work on userdata.
- **`JoinLines`** writes every file with CRLF line endings.

Two builders pass results to later builders through globals, so their order in DoExport matters:
`GEARING` (drivetrain → setup gear sliders) and `ROD_LENGTH_METRES` (suspension → setup ride height).

### engine.ini and power.lut

- **Torque is at the wheels.** AC has no drivetrain-loss setting, so `power.lut` carries Automation's
  crank torque × drivetrain efficiency (`DrivetrainEfficiency`, `:236`). The efficiency is
  Automation's own overall figure (`Results.DriveTrainLosses`, which despite its name is an efficiency
  around 0.88–0.95), falling back to gearbox × differential, then 0.88.
- **Boost is divided out.** Automation's torque curve is already boosted, and AC multiplies by
  (1 + boost). So the script reads Automation's pressure map (`BoostCurve`), fits AC's turbo model
  `boost = peak × (rpm/REF)^GAMMA` by brute-force search (`FitTurbo`), and writes
  `power.lut = torque × efficiency / (1 + fitted boost)`. Because the same fit is used twice, full-
  throttle output matches Automation exactly whatever the fit quality; only spool feel changes.
- **Turbo lag** is chosen by charger kind: supercharger, VGT, journal bearing, ball bearing, plus a
  twin-scroll adjustment.
- **Engine braking** (`BuildCoastReference`) is the median friction slope from Automation's curve,
  clamped to the 10th–90th percentile of installed cars.
- **Engine inertia** is flywheel plus crank as discs.

Electric cars (marker `!ev!` or `!ev2!`) take a separate path: a normalised motor curve built from the
median of about ten performance EVs, a ceiling of roughly 10,000 rpm scaled from Automation's redline,
peak torque solved so peak power matches Automation, and regen through AC's ERS files.

### drivetrain.ini

- Gear ratios come from `GetRealGearRatios`; reverse copies first gear (Automation has none).
- **CVTs** arrive as a two-number span. `CvtRatios` fills it with 14 geometrically spaced steps that
  shift in 30 ms, with a 0.03 s throttle cut, and the automatic shifter holds the engine around peak
  power.
- **Electric cars** replace the gearbox: `!ev!` gets one gear sized to top speed, `!ev2!` adds a short
  gear 1.7× lower.
- **Differentials** come from a table keyed by Automation's differential name (`DIFF_SETTINGS`); AWD
  cars get an `[AWD]` section with front, centre and rear diffs, because AC ignores `[DIFFERENTIAL]`
  on AWD.
- **Gearbox kind** (`GearboxKindOf`) decides the H-pattern shifter, auto-blip, over-rev protection
  and throttle cut. Shift time is Automation's own `gearDelay`.
- Clutch and blip timings are fleet medians measured across installed cars.

### brakes.ini and electronics.ini

- Automation's braking torque is **per wheel**, so `MAX_TORQUE = front + rear` and
  `FRONT_SHARE = front / total`.
- The handbrake must lock a rear wheel: `max(2 × rear torque, 1.25 × the torque that locks a rear
  wheel at rest)`. That torque depends on the tyre radius, so it is sent as a `TYRE_FIT_REAR` token and
  finished by the DLL with the measured radius.
- Brake bias is cockpit-adjustable on every car.
- ABS and traction control are present or absent per Automation's assists, but every parameter is
  always written, because an absent value reads as zero if a player forces the assist on.

### car.ini

- `TOTALMASS` is Automation's total mass including driver.
- `GRAPHICS_OFFSET` puts AC's origin (the centre of gravity) under the model, using a centre-of-gravity
  height the script computes itself from Automation's point masses (`CentreOfGravityHeight`), because
  Automation's `h_cg` read 60–100 mm low.
- Inertia is a box the size of the real body (a DLL token).
- Driver eye, bonnet and bumper cameras are tokens the DLL fills from Automation's own cameras.
- Steering lock follows front tyre width unless the Steering Lock box is set.
- Fuel consumption is a log-log fit to power across 99 installed cars; electric cars burn nothing.

### suspensions.ini

Automation has no suspension geometry to export, so the script **synthesises** it:

- **Pickup points** are built in front view from Automation's roll-centre height, with the arms
  clamped to ±5°, and kingpin inclination, scrub radius and caster set to fleet medians
  (`BuildWishboneCorner`). Struts get strut points; solid axles get a four-link `[AXLE]` section.
- **Every chassis-side X coordinate is a `SUSPX` token**, because Automation's reported track is
  22–78 mm narrower than where the wheels really are. The DLL measures the real wheel plane and
  shifts the points.
- **Springs:** Automation's `SpringStiffness` is already a wheel rate — its own spring-frequency and
  critical-damping figures reproduce exactly with no motion ratio.
- **Ride height:** `BASEY = -(CG height - tyre radius)`, and `ROD_LENGTH = 1.11 × static sag` so the
  car settles at Automation's height. The 1.11 factor was measured on the Beret in AC's setup screen
  and is not explained.
- **Dampers** are scaled to a 0.67 damping ratio (the fleet median); bump stops are 5× the spring
  rate; packers sit at rod length + remaining travel.

### tyres.ini

- Each Automation compound maps to one of three classes (street, semi-slick, race), and each class is
  the median of stock cars of that kind (`TYRE_BASE`, `TYRE_COMPOUNDS`).
- The car supplies width, radius (a token for the measured radius), load, grip (`DX_REF = DY_REF` =
  Automation's longitudinal grip), rolling resistance and pressure.
- Wheel inertia is rim, tyre and disc as rings, finished with the measured radius (a token).
- Vertical rate and cooling come from fitted fleet formulas; cooling follows car mass unless the
  description contains `!classcooling!`.
- An optional "Standard Semi Slick" benchmark compound is identical on every car.

### aero.ini

- `WING_0` carries all the drag (Automation's effective frontal area). `WING_1` and `WING_2` carry
  front and rear downforce at the axles, so aero balance is a moment.
- Automation's downforce figures are read as **kilograms at 200 km/h** (two checks, one on the Bweb).
- Heights and wing size come from the aero fixtures the DLL measured (`FRONT_AERO_*` tokens; lift is
  divided by the real area with `@@GEODIV:`).
- Cars with an active wing get look-up tables and controllers for throttle, lateral g and brake.

### setup.ini

Every slider is built around the value the exporter wrote, so the car opens on its Automation
numbers: pressures, camber, toe, wheel rate, ride height, anti-roll bars, dampers, differential, brake
bias, fuel, rev limiter, and gear ratios. Gear sliders point at `.rto` files: each gear gets its own
list of ±12 steps of 2%, always containing the exact exported ratio; the final drive steps 2.5%. CVTs
get only the final-drive slider.

### Props: gauges, steering wheel, spinners, wing

Automation has no concept of a moving part. The exporter reads BeamNG-style markers from the car's
description text:

```
~prop:<fixture>,<function>,<rot x>,<rot y>,<rot z>,<move x>,<move y>,<move z>,<min>,<max>,<offset>,<multiplier>~
```

`PropMarkers` (`:2221`) parses them. The fixture number is the one Automation's fixture panel shows,
and the script adds 1 to get the list position. The largest rotation component gives the axis, sign
and degrees per unit. What happens next depends on the function:

- **Gauges** (`rpm`/`rpmTacho`, `wheelspeed`, `fuel`, `watertemp`, `oiltemp`, `turboBoost`) become
  `analog_instruments.ini` sections turning `ARROW_*` nodes. Units are converted from BeamNG's to AC's:
  m/s → km/h, psi → bar, and a fuel fraction → degrees per litre through `@@GEODIV:FUEL_MAX`. The boost
  gauge's zero is offset by one atmosphere.
- **The steering wheel** becomes `STEER_HR`.
- **Spinners** (`rpmspin`, `radiatorFanSpin`) become `extra_animations.ini` rotating objects at a
  constant rate; mirrored fixtures claim a second slot.
- **The active wing** (`WING`) becomes `ACTIVE_WING` with a keyframed `.ksanim`.

The script cannot map a list position to a mesh, so it sends positions; the DLL does the matching
(see "Fixture alignment").

### Paint names as switches

`PaintedFixturePositions` (`:1969`) finds every fixture wearing a paint with a given name:

- `AC_MIRROR` → the fixture becomes a live rear-view mirror (`MIRROR_FIXTURE_n` keys),
- `AC_INFO` → the fixture carries CSP's Android Auto head unit (`INFO_FIXTURE_n` keys).

### The geometry channel and tokens

The script tells the DLL things through `__exporter_geometry.ini` (`KEY=value` lines):

| Keys | Meaning |
|---|---|
| `ELECTRIC` | the car is electric (no flames, electric dash strip) |
| `WHEEL_RADIUS_*`, `TYRE_WIDTH_*`, `TRACK_*`, `AXLE_*`, `CG_HEIGHT`, `WHEELBASE`, `CAR_HEIGHT`, `RIDE_HEIGHT` | Automation's figures, as fallbacks and cross-checks |
| `RAKE_FRONT`, `RAKE_REAR`, `RAKE_OFFSET` | Advanced Trim ride-height sliders and the rake height they imply |
| `STEER_MESH`, `STEER_AXIS`, `STEER_SIGN`, `STEER_PX/PY/PZ`, `STEER_RAKE` | the steering wheel marker |
| `PROP_<slot>`, `_AXIS`, `_PX/PY/PZ`, `_RX/RY/RZ`, `_SWING`, `_REST`, `_MIRROR` | each prop marker: position, axis, pivot, fixture rotation, wing travel |
| `MIRROR_FIXTURE_n`, `INFO_FIXTURE_n` | fixtures painted `AC_MIRROR` / `AC_INFO` |

Tokens in the script's files are finished by the DLL (`ResolveGeometryTokens`,
`ExportManager.cpp:1574`; `ResolvePlainTokens`, `:1980`):

| Token | Filled with |
|---|---|
| `@@GEO:KEY\|fallback@@` | a measured value, or the fallback if none was measured |
| `@@GEODIV:KEY\|value@@` | `value / measured KEY` (wing lift over wing area; fuel needle step over tank litres) |
| `@@GEO:TYRE_FIT_<axle>\|fallback\|c0\|c1\|c2\|floor@@` | `max(floor, c0 + c1·r + c2·r²)` with the measured tyre radius (wheel inertia, handbrake) |
| `@@GEO:BASEY_<axle>\|fallback@@` | measured radius − CG height, per axle |
| `@@GEO:SUSPX_<axle>\|value\|coefficient@@` | `value + coefficient × (measured half-track − Automation's)` |
| `@@BRAND:model@@`, `@@RANGE:km/L@@` | in `ui_car.json`: the Brand option, and km/L × tank litres |

---

## The DLL

### Capturing meshes and materials

`CaptureMesh` (`ExportManager.cpp:11042`) turns each SDK mesh into kn5-sized chunks: one chunk per
material, split at 65,000 vertices, exact duplicate vertices welded, and coincident duplicate faces
dropped (Automation doubles rims). Materials are de-duplicated by a key made of name, textures, tint,
stamp channel **and light type** — including the light type is what made each lamp classifiable per
instance.

`CaptureFixture` (`:9728`) names each fixture mesh `FX_<type>_<counter>` and keeps its matrix;
`PlaceFixtures` (`:1019`) later places it onto the body. Each fixture's own axes are stored on its
parts for the prop code. `CaptureWheels` (`:9944`) records tyre and rim matrices, anchors the brakes
on the hub, clones the tyre carcass material (for `ksTyres`) and disc materials (for `ksBrakeDisc`),
measures the tyre radius, aligns the rim to the tyre, and mirrors one side.

### Fixture alignment

The script knows fixtures by **list position**; the DLL knows meshes by **index**. A fixture can make
one, two or four meshes, so counting cannot bridge them — three attempts at counting failed.
`BuildFixtureAlignment` (`:5093`) matches them instead on **where they sit**:

1. It finds the vertical datum offset between the two lists as the most common height difference
   among pairs that already agree sideways and fore-aft.
2. It marks every (fixture, mesh) pair within 1 cm in all three axes.
3. It takes the **longest order-preserving set** of matching pairs (a longest-common-subsequence
   style dynamic programme), because both lists run in the same order. A greedy match got 220 of 351
   on a big car; this gets 348 of 351.

The result, `m_FixtureAlignment`, is used by props, the steering wheel, mirrors and infotainment. For
a mirrored fixture it names one of the two meshes; `MirrorOfMesh` (`:5056`) finds the twin at the
reflected position. Without positions in the list, the old walk-by-type fallback is used.

### Mesh processing

- **UV repairs** (`SquareUpPerforationUVs`, `:4235`): perforated grille masks and grainy textures
  whose UVs Automation stretched are re-projected.
- **Mesh detail** (`SimplifyParts`, `:4676`): welds away detail finer than the Mesh Detail option.
  Merges only connected surface within a grid cell, so a thin fixture's front and back never fuse,
  and refuses any merge that would move a vertex more than 0.05 mm off its own surface (this stopped
  z-fighting between layered fixtures). Text, number plates and interior fixtures are skipped unless
  the option ends in `!`.
- **Merging** (`MergeParts`, `:5380`): groups parts by material (interior separately) into chunks under
  60,000 vertices. Kept apart, because something names them one at a time: lamps (by the SDK light
  type), mirrors (by type or `AC_MIRROR` paint), the steering wheel (renamed `STEER_HR`), named props
  (renamed `ARROW_*`, `SPIN_*`, `ACTIVE_WING`), and transparent materials.

### Lights

Two files, both keyed off the SDK's per-material light type, never off names or positions:

- `data/lights.ini` (vanilla AC) — which meshes glow: brake lamps on the brake channel; headlights,
  tail lights and running lights on the headlight channel. A white bulb behind a red lens takes the
  lens's colour, so the lamp doesn't glow pink.
- `extension/ext_config.ini` (CSP) — actual light sources: one headlight source per side (headlight
  meshes only, colour from the least saturated mesh, i.e. the bulb), brake and reversing sources,
  indicator emissives with their side taken from mesh X.

`ext_config.ini` also carries the dashboard's scriptable display (`dash.lua`), the Android Auto head
unit for `AC_INFO`, driver-hiding lines when the Driver checkbox is off, and — carried over from the
previous file — acTweaker's engine-sound block. The rest of the file is regenerated on every export.

### Mirrors, dash screen, infotainment

- **Mirrors** (`WriteMirrorsIni`, `:6656`): candidate fixtures are the ones painted `AC_MIRROR`
  (resolved before the merge by `ResolveMirrorFixtures`) or, on unpainted cars, `EFT_MIRROR` fixtures.
  Within each fixture the glass is chosen by rank: a material named "Mirror", then a rear-facing flat
  pane, then the largest surface. Flatness is measured as real triangle area over bounding-box face
  area — glass comes out near 0.8–0.95, a bezel ring near 0.35.
- **Dash screen** (`WriteDigitalInstruments`, `:6126`): the largest mesh whose material name contains
  "screen" gets a CSP Lua display with a rev bar, gear, speed and lap times; LED materials become shift
  lights.
- **Infotainment** (`SetupInfotainment`, `:6355`): in the `AC_INFO` fixture, the flattest pane gets
  fresh 0–1 UVs and its own `AC_INFO_DISPLAY` material, and CSP's Android Auto config is included for
  it.

### Flames, sound, shadows, and the rest

- **Flames** (`WriteFlamesIni`, `:7481`): one flame per exhaust fixture, or per exhaust line end when a
  car has no exhaust fixture (after dropping line ends that stop inside the system). Direction follows
  the pipe and is steered outboard or upward to clear a wheel; the flame is recessed 10 cm up the pipe.
  Flame textures are copied from the user's own AC install. Electric cars get no flames.
- **Sound bank** (`CopyDonorSound`, `:2741`): Automation's engine audio cannot be used, so an installed
  AC car's FMOD bank is copied from the user's own install. It is chosen by cylinder count, aspiration
  and rev range, or named in the Sound Donor box. Its GUIDs are regenerated so it does not collide
  with the donor car. `silent` or `none` writes an embedded silent bank instead.
- **Shadows** (`WriteShadowTextures`, `:8409`): the body's plan-view silhouette rasterised and blurred,
  plus tyre blobs.
- **Colliders** (`WriteCollidersIni`, `:9532`): a thin box on the measured floor; `collider.kn5` is a
  lofted hull (see the model writer).
- **Content Manager helpers**: `ui/cm_paintshop.json` (paint and metal swatches) and
  `ui/cm_lods_generation.json`. CM does not read the LOD file; it is kept as a reference of good
  settings to paste into CM's LOD dialog.

### The geometry report

`geometry_report.txt` is the first place to look when an export looks wrong. It is written after the
model and before the tokens are resolved, and covers, in order:

- **Materials:** one line per material, with tint, cutout source, stamp use, UV stretch, shading
  class and textures.
- **Lamps and exhaust:** every lamp and how it was typed; exhaust tip candidates.
- **Fixture alignment:** the fixture list, mesh placements, and for every prop the mesh it matched,
  its rotation and turning axis, and the nearest competing candidates.
- **Output files:** sound donor choice, mirrors, dash and infotainment, flames, merge and simplify
  results.
- **Wheels and brakes:** wheels, brakes, suspension and raw matrices.
- **Ground and physics:** the ground datum and rake, and what the physics expects.

---

## The model writer

### The file

`WriteCarModel` (`Kn5Writer.cpp:4092`) assembles the whole `model.kn5` in memory and writes it once.
The format was recovered from community readers and verified by parsing real files to zero bytes
remaining:

- a header `sc6969`, version 6,
- a textures block (complete `.dds` files embedded),
- a materials block (name, shader, blend and alpha-test flags, float properties, texture slots),
- a node tree of dummies (a 4×4 matrix) and meshes (44-byte vertices: position, normal, UV,
  tangent; 16-bit indices; bounding sphere).

### The node tree

```
FBX: model.fbx
 ├─ BODY              every exterior part, plus suspension arms
 ├─ COCKPIT_HR        every part whose name contains INTERIOR (sibling of BODY, as on stock cars)
 ├─ HUB_LF … HUB_RR   └─ WHEEL_xx   tyre and rim
 ├─ DISC_LF … DISC_RR brake discs (top level: AC writes absolute transforms to these)
 ├─ SUSP_LF … SUSP_RR hub and caliper
 ├─ STEER_HR, STEER_LR   the steering wheel, rotated so its local Z is the column
 └─ ARROW_* / SPIN_* / ACTIVE_WING   one node per prop, local Z = turning axis
```

The names are contracts: AC binds wheels and steering by name, `analog_instruments.ini` and
`extra_animations.ini` name `ARROW_*` and `SPIN_*`, and CM's LOD rules look for `COCKPIT_HR`,
`DISC_xx`, `ksTyres` and `car_paint.dds`.

### Materials and shaders

`ShadeClassOf` (`:3215`) sorts each material into a class, in this order:

1. glass — Automation's transparent flag,
2. carbon — named Carbon and has a weave map,
3. paint — Automation's paint flags or names, and no diffuse map,
4. chrome, brushed, bright or plain metal — by name,
5. matte — rubber, matte, Alcantara, vinyl or plastic,
6. default.

The class sets the lighting values (ambient, diffuse, specular, exponent, fresnel). The shader is
picked by precedence:

| Condition | Shader |
|---|---|
| brake disc | `ksBrakeDisc` |
| tyre carcass | `ksTyres` |
| glass, or chrome without a cutout | `ksPerPixelReflection` |
| paint, carbon, metal | `ksPerPixelMultiMap_AT` (with `txMaps`, `txDetail`) |
| has a cutout | `ksPerPixelAT` / `ksPerPixelAT_NM` |
| otherwise | `ksPerPixel` / `ksPerPixelNM` |

Paint and metal get a per-group `pmaps_n.dds`, which Content Manager's paint shop writes into.

### Textures and cutouts

Automation hands over textures in several formats (32-bit, greyscale, DXT1–5, BC4, BC5); the writer
decodes them all to RGBA. The awkward part is **cutouts**: every hole a fixture cuts in a panel lives
in one car-wide *stamp texture*, a layer per channel, addressed by the second UV set.

For each material the writer picks one cutout source, in order: the diffuse alpha, the stamp layer,
or an opacity map. It then either:

- **bakes** the tiled pattern into the cropped stamp area (`BakeIntoStampSpace`, supersampled), or
- writes a **flat colour with a cutout** as DXT5 (`BuildDdsBc3Flat`).

AC ignores DXT1's one-bit transparency, which is why cutouts are DXT5. The flat encoder chooses
endpoints around the target colour so dark greys don't turn green.

Carbon fibre gets a drawn 2/2 twill texture, since Automation's weave is a shader effect.

### Turning parts

For each prop and the steering wheel:

1. **Map the marker axis to the car** (`MarkerAxisToCar`, `:1349`): marker X → left, Y → rear,
   Z → up.
2. **Tilt it onto the fixture:**
   - an exterior fixture snaps the axis to its own nearest axis (`SnapAxisToFixture`),
   - an interior fixture (identity matrix) uses the fixture list's rotation
     (`TiltAxisByFixtureRotation`, `:1466`). The convention for that rotation was fitted against
     measured needles: field 5 about X, then field 6 about Z, then field 7 about −Y. For needles and
     spinners the axis finally snaps to the mesh's own flattest direction.
3. **Build the node** (`FrameAboutZ`): the turning axis becomes local Z.
4. **Rebase the geometry into that frame** (`RebaseIntoFrame`), pivoted on Automation's fixture
   placement.

The steering wheel's rake uses a simpler, older route (see ISSUES).

### The collider

`WriteCollider` (`:7225`) lofts a hull through the body: 8 stations along the car, 5 height levels,
symmetric, ignoring aerials and mudflaps. It is lifted onto the road datum, with a box fallback.

---

## acTweaker

### What each module does

| Module | Responsibility |
|---|---|
| `actweaker.py` | the window: sidebar of jobs, shared car picker, Paths dialog, Engine sound and Package tabs, settings in `settings.json` |
| `carlibrary.py` | finds cars, marks exporter cars, tells editable cars from ones shadowed by `data.acd` |
| `paths.py` | finds Documents, Steam libraries, AC installs and tools |
| `enginesim.py` | maps a car to its export and `engine.mr`, stages it into the recorder, finds tools |
| `esrecord.py` | ctypes binding to the bundled ESRecorder library |
| `enginesound.py` | reads samples, trims loops, writes `engine.lua`, the ext_config block, charger layers; verifies |
| `evsound.py` | synthesises an electric motor sample set |
| `packagecar.py` | a Content Manager-installable zip with a README |
| `propmarkers.py`, `propspanel.py` | the `~prop:` marker rules, the panel and its animated preview |
| `run_tests.py` | runs every suite and drives the real window |

### Engine sound

Automation's per-engine audio is licensed for Automation and BeamNG only, so it is never used. The
sound is synthesised instead:

1. The exporter writes the engine as an Engine Simulator script (`engine-sim/engine.mr`): bore,
   stroke, firing order, cams, intake, exhaust and muffling.
2. acTweaker stages that script into the bundled recorder and checks the engine actually makes torque.
3. It records 20 rpm points at closed and full throttle (40 samples, four sims in parallel).
4. It installs them into the car: normalised and trimmed to whole engine cycles, plus a generated
   CSP `engine.lua` that crossfades them by rpm and throttle, adds turbo, blow-off and supercharger
   layers, and mutes the donor bank's engine events.

The block is mirrored into the export folder, so re-exporting keeps it.

Electric cars skip recording: `evsound.py` synthesises motor-pole and gear-mesh tones.

### Tests

`run_tests.py` covers acTweaker:

- the paths, car library and flames file format,
- engine and EV sound (the generated Lua is executed with CSP stubs when `lupa` is installed),
- staging, the recorder and packaging,
- prop markers (checked against real working markers and against the exporter's own parser).

It then drives the real window hidden.

The exporter's own Lua tests live in `tools/test_*.py` and run the real script under `lupa`: active
aero, aspiration, boost fit, drivetrain efficiency, electric cars, fuel gauge, gearbox and CVT, gear
setup, handbrake, spring rate, toe, and a static scan for variables read outside their scope. They
have no runner and must be run one by one.

---

## Where to start looking for problems

`ISSUES.md` has the full list found during the read (about 270 items, each with its line). The ones
most likely to matter:

- **Stale files survive a re-export.** The folder is never emptied, and only a few optional files are
  cleaned up. Old `lights.ini`, `flames.ini`, `mirrors.ini`, `digital_instruments.ini`, `dash.lua`,
  flame textures and the driver pose can stay behind after the thing that produced them is gone.
- **`ext_config.ini` can be skipped entirely** on a car with no lamps and the Driver checkbox on, which
  also drops the dash screen, Android Auto and the acTweaker sound block
  (`ExportManager.cpp:8833`).
- **An error in the Lua script loses the whole export**, and the diagnostic dump and probes run on
  every export, calling engine methods blind (`acExporter.lua:9510-10933`).
- **The flames' `IS_LEFT`** is set for negative X, the opposite of the +X = left rule used everywhere
  else (`ExportManager.cpp:7777`) — worth checking against what AC means by it.
- **Cutouts can be lost or wasted:** materials whose stamp was rejected are still alpha-tested
  (`Kn5Writer.cpp:5768`), and baked carbon or textured metal cutouts never reach the normal map that
  their shader tests (`Kn5Writer.cpp:5824`).
- **Back faces of the steering wheel and gauges cast shadows**, against the rule used for every other
  back face (`Kn5Writer.cpp:7061`, `7215`).
- **acTweaker's tests overwrite your real `settings.json`**, and "Install recording" after switching
  cars can install the previous car's recording.
- **The report sometimes prints a number other than the one used** (half-track, rim offset, ground
  window), which makes it mislead exactly when it is most needed.
- **Many comments contradict the code** — often an older theory left above a newer fix. When the two
  disagree, trust the code and the tests.
