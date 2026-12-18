# Where things stand

Written 2026-09-20; last updated for the dash rebuild. This is the handover note between machines: what is done,
what has never been looked at in game, what is still broken, and how to pick any of it up. Update
it at the end of a session rather than trusting it to stay true.

---

## RELEASED: 0.2.0 is public (2026-11-30)

The exporter is out: https://github.com/djadania/Auto-AC-Exporter, release `v0.2.0` with
`acExporter-0.2.0.zip` (the plugin DLLs, the two in-game apps, acTweaker.exe with Python inside
it, Install.bat / Uninstall.bat, LICENSE and LICENSES/). Licence GPL-3.0. Everything about how it
was prepared, what ships, and how to make the next release is in `docs/RELEASE.md` section 9.

**What changes now:**
- Players' bug reports come in through GitHub Issues (and the user, from wherever it was shared).
  Ask for the car's `geometry_report.txt` - its first line names the exporter version.
- Fixes land on `main` as before. They reach players only with a NEW release (new version via
  `tools/set_version.py`, new zip, new tag) - the v0.2.0 zip and tag never change.
- README or doc fixes can go public between releases (`make_public_commit.py -m`, RELEASE.md 9).
- **0.2.1 (2026-12-01, tag `v0.2.1` = public `7a1795d`)** carries these fixes:
  - Custom image paints are image x colour - CONFIRMED in AC 2026-12-01 on the FoxWorks
    Aerovulpis (body built from fixtures, white image + blue base; came out grey before).
  - A solid FRONT axle is written as DWB - a player's truck would not load ("Cannot create
    suspension type: AXLE for wheel:0"; AC's AXLE is rear-only). Not yet seen in game.
  - Not a bug: hot pressures ~3 psi over PRESSURE_IDEAL at optimal temp. AC is ideal-gas on
    absolute pressure, and the Kunos semi-slick medians (27 cold, ideal +5) do the same. Offered
    to the user: default cold pressure chosen to hit ideal when warm - undecided.
  - Rebuilt textures (diffuse and normal maps, 256x256 and up) are written as DXT5 instead of
    raw RGBA - `BuildDdsBc3` in Kn5Writer.cpp, checked by `tools/test_bc3.py` (compiles the
    encoder alone, decodes its output; worst real texture 36.8 dB). Expected saving 20-110 MB
    per car (rebuilt RGBA was the biggest part of most kn5s). CONFIRMED in AC 2026-12-01 on the
    Aerovulpis: 433 -> 321.5 MB (textures 150 -> 39 MB), colour right, mask edges clean. Still
    worth a look on a decal/lettering-heavy car for small text.
  - The Aerovulpis's other ~280 MB is real geometry: 4.1M triangles, doubled to 8.1M by
    two-sided back copies. Its panels are open sheets, so no back copy can be dropped (measured:
    0% in sealed pieces). That one is the car's design - Mesh Detail 3-4 or Two-sided off.
- **0.2.2 (2026-12-01, tag `v0.2.2`)** carries these fixes:
  - NO ENGINE SOUND without acTweaker (players, 2026-12-01). The donor's event IDs were read only
    from AC's global content/sfx/GUIDs.txt, which lists Kunos cars alone; a mod donor (picked
    whenever the shortlist found nothing - missing DLC, high-revving engine) keeps its IDs in
    its own sfx/GUIDs.txt, so the map came out with no engine events. Now `DonorGuidSource`
    reads either, and a donor is only chosen if its engine_ext GUID is really in its bank.
    `tools/test_donorsound.py` checks it on the real install: the old lookup failed on 799 of
    976 banks, the new one resolves 960 and skips 16 whose map does not match their bank. The
    fallback search also skips cars this exporter wrote. Not yet heard in game.
    Workaround until 0.2.2: type a base-game car (ferrari_458, bmw_m3_e30) in Sound Donor.
  - Tyre sidewall lettering read backwards on one side (player, "GOODYEAR" -> "RAEYDOOG"):
    the left tyre was MIRRORED like the rim. Tyres are now turned half a turn about y instead
    (rims stay mirrored). Not yet seen in game.
- **SOLVED 2026-12-01 - no engine sound for every player without acTweaker.** Up to 0.2.1 the
  borrowed bank had its GUIDs swapped for fresh ones. On public CSP (reproduced on 0.2.11) and
  plain AC that bank loads and then FMOD_ERR_EVENT_NOTFOUND - no engine. The dev machine runs
  CSP 0.3.0-preview736, which resolves events another way, so it never showed. An untouched
  copy with the donor's own GUIDs played on 0.2.11. Now: the bank is copied byte for byte,
  events are written in both spellings (AC asks in lowercase), and a bank an older exporter
  renamed (engine GUID found nowhere else) is REPLACED on re-export rather than kept - all 29
  local exports qualify. Players must update and re-export. Workaround meanwhile: CM's sound
  swap, or name a donor in Sound Donor.
  The installed Aerovulpis now carries an untouched ferrari_458 bank (test); its original sfx
  folder is in the session scratchpad.
- **FIXED, not yet seen in game:** old-fixture colours (RenderedLiveryMaterial - an old fixture, not a livery editor; labelled
  A8B8G8R8 but B,G,R,A in memory) - stripes came out red/blue swapped, door blotchy (normal map).
  CONFIRMED end to end 2026-12-01: the Aerovulpis re-exported with the new plugin - report
  "REPLACED the bank already in sfx", fresh untouched 250F bank - has engine sound.
- **FIXED, not yet seen in game:** carbon PAINT (workshop M_AramidFibre, no picture) on a
  stamped panel streaked - its detail weave was tiled over the stamp's projected uv (x672 to
  x2148). Stamped carbon paint is now drawn as carbon and baked into stamp space like
  Automation's own carbon; unstamped carbon paint is unchanged.
- **Tyre grip slider in acTweaker (2026-12-04, unreleased, for 0.2.4).** Players said slicks feel
  low. Measured: at equal load our GT3 on Automation's hard race tyre has 15-20% less lateral grip
  than Kunos' AMG GT3 on its hardest slick (1.26 vs 1.49 at 4500 N); the fleet's slick median DY_REF
  is 1.56 against our 1.33-1.46. Thermal, pressure, falloff and slip angle are in line - the gap is
  Automation's u_x. User chose (option 3): keep Automation's figure, add a per-car percent in
  acTweaker (tyregrip.py / grippanel.py, -25..+30%): scales DX_REF/DY_REF/DX0/DY0 of every compound
  but the benchmark, keeps the exported values in a comment so 0% restores exactly, refuses a car
  shadowed by data.acd. test_gripadjust.py. Not tried in game yet.
- **RIM_RADIUS is nominal + 1 inch (2026-12-04, 9ff6f2e, unreleased).** A player's 18 inch wheels
  showed as 17: AC's convention (Kunos' comment, the SDK, the stock M4) adds an inch, readers take
  it off. Inertia still uses nominal.
- **Tyre rake from ground points, not radii (2026-12-17, unreleased).** The Void MK1 sat with its
  rear buried: rear tyres 9.75 cm bigger in radius, but Automation had already put the rear hubs
  9.74 cm higher, and the exporter added the difference again as 2.1 deg nose-down. The
  Aerovulpis had the same. TyreRakeHeight now uses (front hub - radius) - (rear hub - radius)
  when the radii differ by 5 mm or more, else 0 as before (matched tyres show 2-7 mm hub noise).
  R271/truck-style level hubs give the same answer as the old rule. CONFIRMED in game on
  the Void 2026-12-17 (fixture match and cameras too); Aerovulpis not yet re-checked.
  Void's "active wing" is not Automation active aero (ActiveWing = None), only a WING marker -
  user said to leave it. Open: test_caliperfit fails on the installed Envy Superduper Café, LF
  caliper 7 vertices inside the disc (pads already clear), unrelated to the rake change.
- **Fixture matcher fits a tilt (2026-12-17, unreleased).** Player report: no moving fixtures
  moved. The Void MK1 (2.1 deg rake, rear tyres 10 cm bigger) matched 1 of 193 fixtures at a
  datum of -32.9 cm: its fixture list comes over raked while the meshes are level. The vote now
  fits pitch + fore-aft + vertical offset: Void 185/193 at -2.25 deg, Envy Superduper Café 0 -> 14/14
  (0.7 cm fore-aft offset), Aerovulpis 75/75 unchanged. Cameras take the tilt too (the Void's had
  been dropped 33 cm). tools/test_alignment.py. The Void's wing marker names fixture 105, a
  mirrored 3D part beside the WING (104) - ask whether that is intended. UNTESTED IN GAME.
- **SDK interface 32 (2026-12-17, Automation update; unreleased, needs 0.2.4).** Automation
  refuses plugins not on the current interface, so 0.2.3 no longer loads. Headers updated from
  AutomationStaff/ExporterSDK b552dbe; export table now identical to BeamNG's (32 entries).
  New: GetDialogData asks "Overwrite this car?" when the folder exists, and mentions CM LODs if
  any *_lod_*.kn5 are there (wording is a draft). AddExhaust's endsInOutlet now decides which
  path ends are tailpipes; the geometric junction test is only the fallback. Glow is scaled by
  GetEmmissiveMultiplier (0 = off, clamped 8x). InitSteamData removed (BeamNG dropped it).
  IsHighResolution is printed in the report. UNTESTED IN GAME.
- **Accented car names audited (2026-12-04, 5d2159d, unreleased).** Plugin file calls are all
  wide, name conversions UTF-8, ui_car.json written as UTF-8 like Kunos'; acTweaker opens every
  text file with an explicit encoding; zips flag UTF-8 names. Fixed on the way: folder names
  ending in a space or dot (Windows trims them, the export path did not). CONFIRMED 2026-12-17: the
  Envy Superduper Café (accented folder, name UTF-8 in ui_car.json) loads fine in AC. Before that, no
  installed car had a non-ASCII folder, so whether AC itself loads one (and its FMOD sound
  bank) and whether Automation hands Lua UTF-8 names are unknown until one real export.
- **GitHub issue #1, "Make engine sound" fails at 800 rpm - FIXED on main 2026-12-02 (92e3391),
  not released yet (needs 0.2.4).** All 40 samples refused: the car folder had a "ç" and the
  recording library opens files with the narrow ANSI API, so UTF-8 paths broke. Now encoded in
  the code page, else recorded in temp and moved. Reproduced and verified here; the player has
  not confirmed. The issue is still open on GitHub.
- **Open player reports, waiting on files:**
  - Workshop material mods: a carbon mod comes out streaked; "CS MP Alcantara" on 3D
    moldings is invisible. Need the report/.car and the mod names.
  - Setup screen: compound selector overlaps the pressure boxes. Our setup.ini only puts the
    four pressures on TYRES - AC lays the selector out itself; compare with a Kunos car first.
  - "CS MP Alcantara" on 3D moldings with holes invisible - report geometry_report3 (0.2.0):
    candidates CS_suede_Inst / RB_RK_Alcantara_Master, both stamp-cut AND re-projected
    (unusable uvs). Likely the stamp removes the whole molding. Needs the .car + mod names.
- **Vertex AO - IN THE EXPORTER (2026-12-02), new box "Ambient occlusion (CSP)", default ON again (user, 2026-12-02) after the Longtail fix below; was off for a few hours.**
  acExporter/VaoBake.cpp bakes from the finished model.kn5 and writes **model.vao-patch beside
  it** - CONFIRMED in the CSP log that CSP reads a car's patch from the car folder (as for
  tracks), so it travels with the car; no AC folder needed. Box off = a stale patch is deleted.
  Format: zip (deflate, written as stored blocks) of Patch_v4.data + Config.ini; records name /
  int 1 then 3 / first vertex xyz as stored / count / one byte per vertex. 0.85 s for the
  Z-Line's 900k vertices, threaded; correlation 0.94 with the Python prototype
  (tools/vao/bake_vao.py). FIXES the prototype's cut-out bug: ksPerPixelMultiMap_AT cuts by the
  NORMAL map's alpha, which the prototype never read - stamp holes shaded as solid panel.
  tools/test_vaobake.py. Mean ~91-100 of 255 on our cars (prototype approved at ~100).
  VERIFIED from a real export (Z-Line, 2026-12-02): 442 meshes, 897k vertices, mean 91,
  70 cut-out + 13 glass materials left out, 1.5 s; user checked it in game and it looks right.
  **FIXED 2026-12-02, still default OFF until the user re-checks in game - Longtail's black doors
  and cabin side.** Two causes, found by rendering the patch (scratch tool, side view):
  (1) big panels on few vertices - fixture boxes and the body's 2.2 m door quad - were shaded
  from their corners alone, and those corners sit buried in or tucked against the body. Now
  every triangle with an edge over 8 cm adds face samples (up to 24 per edge), shared to its
  corners by barycentric weight. (2) the weld merged every vertex at a position whatever way it
  faced, so a door corner took the dark of the door-shut faces and the inward _BACK twin; now
  only normals within ~45 deg (dot > 0.7) weld. Z-Line barely moves (mean 91 -> 94); Longtail's
  shown side 140 -> 206. test_vaobake: buried-corner panel check (old 42, new 246).
  User re-export: "a bit better" - flat 4-vertex panels still one even grey with hard steps
  to the next panel. (3) occlusion now FADES on coarse vertices: x 0.25 / size above 25 cm,
  size = sqrt(2 x area) of the largest triangle the vertex sits on (area, not edge length, so
  long thin arch lips keep their shade). Longtail side 206 -> 222, Z-Line unchanged (223).
  CONFIRMED in game by the user on the Longtail re-export (2026-12-02): "looks fine".
- **Metallic paint (2026-12-02), tuned in game on the Z-Line, confirmed from a real export:** metallic >= 0.05 gets
  diffuse x (1 - 0.4m), specular x (1 + m), fresnelC / fresnelMaxLevel x (1 - 0.4m), and
  exponent sqrt(base x 50) with base = 2/r^2 - 2 from Automation's roughness (the middle of the
  broad metallic base and the sharp clear coat). Replaces 280e424's "keep the tight highlight on
  flake paints", which was backwards - the flake only showed with the highlight broadened.
  DEAD ENDS, tried: CSP's car-paint shader (smCarPaint, real clear coat) cannot alpha-test, so
  the stamp cut-outs vanish under it even with BLEND_MODE = ALPHA_TEST and car-paint mode off;
  sunSpecular (Kunos' sun-only second highlight) is ignored by ksPerPixelMultiMap_AT. So the
  shine of a real clear coat is out of reach while paint must cut. Scratchpad scripts:
  paint_patch.py, csp_paint_test.py, csp_props_test.py.
- **acTweaker auto-updater (2026-12-02, 706b060):** Updates tab + start-up check against the
  public repo's latest release; verifies the zip against acExporter-X.Y.Z.zip.sha256 (written by
  make_release.py - ATTACH BOTH to every release from 0.2.3), then runs the release's own
  install.ps1 -WaitPid -Relaunch. Players get it with 0.2.3; first real update is 0.2.3 -> 0.2.4.
- **Open, Z-Line front bumper (seen with AND without the patch):** blurry vertical light/dark
  bars on the upper band (reflection? normal map?) and jagged stair-step edges along its stamp
  cut-outs (mask resolution). Not the AO.
- **Found 2026-12-01:** the Z-Line's CS_suede_Inst / RB_RK_Alcantara_Master masks are 50-75%
  transparent (October export) - the "invisible Alcantara". Re-check on a fresh export.
- **Fixed on `main` after 0.2.2 (2026-12-01/02), Z-Line confirmed in game unless noted:**
  - Metallic paint colour x (1 - 0.33 x metallic) - white at 0.98 metallic reads silver (~172,
    Kunos silver liveries measure 168-176). Shine/reflection itself still flat - next.
  - Stamp kept off 3D and interior fixtures, per surface, before the merge (materials split):
    seats, Alcantara, leather back. FIELD 22 of a fixture = Automation's 2D/3D flag (true = 3D),
    CONFIRMED by a .car diff (aerial 2D->3D changes only field 22); passed as FREE_FIXTURE_n.
    A type whose every fixture is 3D is exempt without position matching. Safety net: a surface
    the stamp would cut >= 90% keeps no stamp. Rear wing flap and front carbon fin back.
  - Fixture alignment: a same-type 3 cm second pass for entries the 1 cm pass missed (+17 on the
    Z-Line, none moved). Automation's fixture panel numbers from 0, our list from 1.
  - (Fabric fuzz lift was tried and REVERTED - it made the seats worse; the dark part is behind
    the seats, material name still wanted from the user.)
- **Open:** a 2D fixture can be cut by its own hole on its stamp layer (safety net only); the
  Z-Line bumper's reflection bars and stair-stepped stamp edges; the dark surface behind the
  Z-Line's seats (needs its Automation material name).
- **Requests for later:** other materials looking "flat" beyond metallic paint; livery
  compatibility; show the steering ratio in the car's description. The AO box can replace
  "Detailed wheels" when that one goes (user, 2026-12-02).
- Not yet seen with players' setups: the installer on other machines, acTweaker.exe's jobs
  beyond its self-test (clicked through by nobody yet), CSP builds other than 0.3.0-preview736.

---

## Picking up on another machine

```
git pull
```

Everything needed is in the repo. Nothing machine-specific is, so these three are yours to set:

| What | Where | Note |
|---|---|---|
| Automation | `...\steamapps\common\Automation\UE427\AutomationGame\Content\ExportPlugins\` | where the built DLL is copied to |
| Assetto Corsa | `D:\SteamLibrary\steamapps\common\assettocorsa` on the desktop | several tools read the stock cars from here and skip their checks if it is absent |
| Exports | `C:\Users\<you>\OneDrive\Documents\Assetto Corsa Export\` | Automation writes each car here; the `.car` save and `automation_api_dump.txt` inside are often the only record of a fact |

The AC path is hard-coded in the tools that compare against Kunos cars (`matdump.py`,
`test_flakes.py`, `test_telltales.py` and others). On a machine without AC installed they print
"no Assetto Corsa install here" and skip, so they still run - they just prove less.

### Build, test, install

```
cd acExporter
MSBuild.exe acExporter.sln -p:Configuration=Release -p:Platform=x64 -p:PlatformToolset=v145
```

MSBuild lives under `Microsoft Visual Studio\<version>\BuildTools\MSBuild\Current\Bin\`. Copy
`Builds\Release\acExporter_x64.dll` into Automation's ExportPlugins folder **only if the build
succeeded** - a stale DLL that looks fresh has cost a whole round of testing before.

```
cd tools      && for each test_*.py: python <file>      (38 of them)
cd acTweaker  && python run_tests.py
```

Both suites pass at this commit. The tools tests are the exporter's only real safety net: most of
them read the stock Kunos cars and compare, so they catch a wrong assumption rather than a crash.

---

## What changed most recently, and why it matters

**A TESTER'S 8.8 TONNE BUS, and it is the most useful car anyone has exported.** It is the first
vehicle that is not a car, and every fault it found was a rule that is exactly right for the fleet
it was measured on and silently wrong outside it. The pattern is worth remembering before writing
the next fleet-median rule: ask what it does at ten times the mass, twice the length, or on a
fixture that is not square to the car.

- **It could not pass 36 km/h**, at full throttle, in any gear, below the limiter, no wheelspin.
  `ROLLING_RESISTANCE_0` is a COEFFICIENT in per mille, not a force in newtons: the library writes
  10 whether a car weighs 700 kg or 2850, and a force would have to grow with the load it opposes.
  We multiplied it by the corner load - unnoticed on a hatchback, read as Crr 0.15 on the bus, about
  12 kN of drag. CONFIRMED by the tester, who set it to 10 by hand and drove normally.
- **Its rear track was 30 cm narrow per side.** The measured wheel plane was rejected by a check
  against the brake hub, which assumes the hub sits just inboard of the wheel - true across 22 car
  axles, false on a bus axle. Automation states the same thing in two fields that touch no mesh
  (base track and wheel offset); over 19 axles the tyre matrix sits 3.6 to 11.5 cm outboard of
  their sum, so that is the second witness now. CONFIRMED in game.
- **Its tyres squashed 76 mm**, 42% of the sidewall. `RATE` was fitted to size alone, which tracks
  load well enough while everything weighs 215 to 2850 kg. Under the size formula now sits the
  fleet's own ceiling on static squash - 20 mm, which only 2 of 124 cars pass. CONFIRMED in game.
- **Its needles turned about a point 28 cm away, and its steering wheel 24.** A fixture's placement
  is in Automation's own space, the same as the fixture list, and the caller adds BODY's offsets to
  whichever is used - so subtracting them first dropped every pivot by the body lift and pushed it
  forward by `bodyShiftZ`. Two cars measure exactly that. CONFIRMED in game.
- **Its doors did not move at all.** `parkingbrake` is BeamNG's name for the lever, and the bus
  uses it on all six door leaves. AC has no channel for it, so each marked fixture gets a node and
  `extension/handbrake.lua` turns it from `car.handbrake`, as the dash lamps are driven.
- **THE AXIS A MARKER NAMES IS THE FIXTURE'S, NOT THE CAR'S** - and this cost three rounds of
  testing. The letter is picked off the coloured arrow in Automation's fixture editor, which is the
  fixture's own gizmo; this exporter maps it onto the CAR's axes, which the gauges settled and which
  is true only while a fixture is square to the car. A dashboard is; a door on the side of a bus is
  not, so the doors opened sideways with one letter and lay flat like a shelf with the other. A
  hinged panel is a flat rectangle hung on its LONG edge, which is measurable, owes nothing to how
  the fixture was built, and agrees with BeamNG on the tester's own unmodified markers
  (`HingeAxisOfPanel`). The marker's `move` fields are read for these too - a plug door draws
  inwards as it swings.

The sessions before that were a run of tester-reported visual bugs. Three of them were the same
shape of mistake - a thing written, pointed at, and never actually read by the game - so the tests
check the wiring as well as the thing.

- **Warning lamps.** Automation ships NO artwork for them: a 2x2 black texture, every other map
  slot empty. So the exporter draws the symbols itself (`BuildTellTaleAtlas` and the `IconArt`
  rasteriser in Kn5Writer.cpp), into one sheet laid out by the lamps' own uvs, and the materials
  are alpha tested against it. `python tools/iconpreview.py` compiles that drawing code and shows
  you the symbols as a PNG - use it before shipping any change to them.
  Failed approaches, so they are not tried again: switching emissive on the black texture (black
  boxes), on a white one (white boxes), and a scriptable display drawing CSP's own icon set, which
  a display script cannot reach - `ui.drawIcon` printed the icon's NAME on the panel instead.
- **Paint and flake.** The colour now lives in a per-paint tiled detail map (`car_paint.dds` for
  the biggest group, `car_paint_<owner>.dds` for the rest), its flake in that map's alpha, with a
  neutral grey swatch and an empty mask behind it. That is the arrangement every paint-shop car in
  the fleet uses, and Content Manager's own generated skins prove the colour goes in one for one -
  see `aston_martin_v12_2010/skins/*/cm_skin.json` beside the texture it produced.
  The diffuse alpha is the detail map's MASK and masks it OUT: black passes the whole flake, white
  hides it. Getting that backwards is why two exports in a row had no flake at all.
- **Rain**, the **infotainment screen** and the **mirrors** are confirmed working in game.

---

## Fixed 2026-09-22, not yet checked in game

- **Modded materials that glow.** Reported: they reach BeamNG and not us. Nothing was missing from
  Automation - the BeamNG exporter installed beside ours reports the same SDK interface version,
  29, and our header IS that interface. The glow arrives as `GetEmmissiveTint()`, which the
  exporter has read into the material since the report was written and never used. One material in
  2618 across the exported cars carries one (a modded `WhiteLED` at FFFFFF), which is why it took
  modded parts to notice. It now goes into ksEmissive's vec3 slot in its own colour at 2.5, the
  median peak of Kunos' 131 glowing materials. `GetClearCoatRoughness` is read too, as a paint's
  own gloss. **test_sdk.py lists every SDK getter nothing reads, with a reason each** - a new
  Automation field fails that test instead of going unnoticed for a year.
- **Brake discs did not spin about their centre.** Every car: the rotor's centre sits 1.6 to 4.7 mm
  off the wheel's axis, a steady 2.5% of its own radius, always the same way. The tyre and rim are
  at dead zero, so the wheel node is right, and the hub and caliper are off by the same amount but
  never turn. Each corner's rotor is put back on the axle in RebaseCorners. test_brakedisc.py
  measures every installed export and starts checking cars exported after the fix.

Nothing here has been heard or seen yet - the day was spent on things that could be measured
without Automation or AC running. Every one of them needs a re-export to judge.

- **Each paint's own shine.** Every paint was written with one exponent, Kunos' fleet median of 50,
  so a satin and a mirror finish came out identical. Automation keeps `Base Shininess` on every
  paint and `editable_Roughness` on the ones offering the slider; the script now carries both by
  tint, the same join the flake uses (`PaintShine`). Roughness converts absolutely, 2/r^2 - 2 -
  which reproduces Kunos' own exponents at believable roughnesses - and shininess only moves a
  paint RELATIVE to the other paints on the same car, since nothing here knows its scale. The
  geometry report prints the raw numbers, and the api dump now reaches them: read them off the
  next export and the relative rule can become an absolute one. Also the paint's gloss map was
  measured from the ten maps a DXT-only reader could decode; over all 125 in the ks_ fleet,
  24-bit raw included, the median is 128/255/128 rather than 111/255/100. test_paintgloss.py.
- **Every dash panel gets a display.** A second instrument panel was found, measured against and
  left dark, and a numbered copy of one material (`abscreen_race_57`) counted as a separate panel.
  Grouped by material with the copy number stripped now. No exported car has two, so this is a gap
  closed rather than a fault fixed.
- **THE SOUND SIDE, which is where most of the day went.** All of it measured against engine-sim's
  own part library and against the simulator itself, through acTweaker's headless recorder -
  tools/regen_mr.py rebuilds a car's engine.mr from its api dump, which is how any of this can be
  checked without Automation.
  - **Muffling was read off the muffler's NAME**, and Automation's absorption silencer is called
    `Muffler_Confused_Name`, which matched nothing: it scored the same as no muffler at all. Six of
    them across five cars, and the Mars LXS has two - it was written with a completely open
    exhaust. Every muffler carries `BestNoiseloss` (1.00 none, 0.75 straight, 0.65 absorption, 0.60
    reverse) and that is what decides now.
  - **The intake ignored the manifold Automation names.** 8 of 22 injected cars run individual
    throttle bodies and one carburetted car runs eight carburettors; all were written as a single
    throttle on a shared plenum. Per-cylinder now gets almost no plenum and short runners.
  - **The plenum mouth was 8-20 cm2 whatever the engine** (engine-sim's own library says 100 cm2 on
    a 7.44 L), and **the flow had no reference to the engine's demand** - the bus at 214 CFM when it
    swallows 452. Demand is litres x rpm / 2 / 28.32; the headroom over it was measured by sweeping
    the multiple and recording torque, and the knee moves with CYLINDER COUNT (a four wants 1.8x, a
    sixteen is past its best at 1.2), so the multiple is 1 + 3.2/N.
  - **Idle air was zero on every car ever exported** and there was no throttle curve at all. Both
    are engine-sim's own now (0.134 CFM per litre, gamma 2.0). The throttle PLATE stays at our
    0.9965: measured, engine-sim's 0.975 leaves a 1.4 L four making +23 Nm at a shut throttle, and
    those are the off-throttle samples.
  - **velocity_decay was never written**, so a race intake rammed exactly like an economy one; and
    a carburettor now runs with more cycle-to-cycle jitter than injection, which is the lumpiness
    people mean by a carburetted engine. Injected cars keep exactly the jitter they had.
  - **The exhaust could be smaller than the engine breathes.** The outlet was 150 CFM per inch of
    pipe and nothing else; five cars sat far under their own demand and the bus's exhaust was
    holding it to a THIRD of its torque in the simulator (395 Nm against 1170 with a floor in,
    where Automation says 925). Floored at the demand now; cars already above it are untouched.
  - **The bus itself is honest.** No muffler in Automation, a correct I6 firing order 1-5-3-6-2-4,
    and the open-exhaust impulse response is the right one for it. Its fixed 3.85 kHz and 6.6 kHz
    tones are that response's own resonances - an impulse response does not move with rpm, which is
    exactly what was measured. What was wrong was that it could not breathe out.
- Tests: test_paintgloss.py, test_intake.py, test_exhaust.py, test_cabingrain.py are new;
  test_dash.py gained the multi-panel checks.

---

## Fixed 2026-09-21, not yet checked in game

- **FORCE FEEDBACK ON THE BUS INJURED THE PERSON DRIVING IT.** Severe oscillation. FFMULT was a
  flat 2.0 (the stock median) and the bus carries 4144 kg on its front axle against a median
  car's 522, so the wheel was asked for about eight times the force, clipped, and slammed side to
  side. `FfbGain` in the Lua now follows the fleet's own falloff with front-axle load (log-log
  slope -0.48 over 123 cars) up to its heaviest front axle, and past the fleet holds the rim force
  at that car's level instead of extrapolating: the bus gets 0.44. Every car up to a median load
  is unchanged. The installed copy of the bus was patched by hand to 0.44 so it can be checked
  without a re-export. **Check with the global gain turned down first.** `tools/test_ffb.py`.
- **Mirrors reflecting on their frame, on six cars.** The Lyft, both AVG GR3 GT3s and the showcar,
  the BASEDWORKS and the R271 - twelve mirrors. On those fixtures the glass is a patch of a chrome
  mesh that also carries the cap and trim, so whole-mesh picking fell to the bezel ring, which an
  angled mirror makes look like a plate on the car's axes. A winner with under 10% of its area in
  its own middle is now taken for a ring, and the glass is cut out of whichever mesh fills its
  hole, chrome preferred (the BASEDWORKS has a steel backing plate behind its glass).
  `tools/test_mirrorring.py` measures all 61 installed mirrors: 49 unchanged, 12 rings, 12 cut.
- **Carbon PAINT, "completely broken" on the Z-Performance.** It was never a carbon material: the
  builder painted ~20 m2 (diffuser, lip, vents, wing) with Automation's fibre paint, which arrives
  as `M_AramidFibre` - fibre colour as tint, base as second tint, no picture (Automation projects
  the weave in world space). It came out a flat swatch, and three of its four materials are stamped
  (whole-car uvs, 0.04-0.13 units/m). Now: classed as paint (clear coated), the carbon twill in its
  detail map, and each material's detailUVMultiplier = 87.5 repeats/m / its measured uv density on
  the uvs as written (x2148 down to x0.8 on that car). Kept out of CM's paint shop and off
  car_paint.dds. Whether Automation's STOCK carbon paint uses the same material is unverified - no
  export here uses it. `tools/test_fibrepaint.py`.
- **Carbon too light and too even ("a grey basket weave") - CONFIRMED FIXED in game 2026-10-24** (Z-Line Zperformance: "looks much better now"). The drawn twill used Automation's carbon
  tint's brightness (464648 / 6C6C70), which Automation renders near black. Now the tint sets only
  the hue: brightness is Kunos' MAT_Carbon.dds (median 20) and the tow shading is squared so crowns
  stand out as theirs do. `tools/test_carbonweave.py` compiles the real BuildCarbonWeave and holds it
  to Kunos' texture decoded from the abarth; it writes carbonweave.png side by side.
- **Bus doors stood in the doorway** instead of reaching the frame. BeamNG turns the leaves in place
  too; its MOVE, applied in the part's own turning frame, carries them apart to the frame. Ours pushed
  inward in the car's fixed axes. Now outward along the face, turned with the leaf by the same
  Rodrigues turn in extension/handbrake.lua. The installed bus's handbrake.lua was patched by hand to
  match. test_handbrakeprop.py drives a pair open and checks they separate.
- **Split dash pieces.** They frame cells of the SAME 2:1 layout (the Lyft's two sit on the gear and
  speed cells), so the rebuilt dash serves them; what broke them was the canvas falling back to
  the panel's shape when `abscreen_race` arrives without its artwork. It now always gets 1024x512,
  and the display lists every mesh on the dash material.
- **Interior materials much worse than Automation** (tester's bus, then the 1000R showcar). 83% of
  the 1000R's cabin was a flat swatch on ksPerPixel/AT: one colour, a weak broad highlight. Kunos
  cabins are MultiMap with a tiled grain detail map. Flat-tint plastic / rubber / matte, fabric
  (alcantara, suede, carpet, cloth, felt) and leather / vinyl now go on ksPerPixelMultiMap_AT with a
  drawn grain (`cabin_plastic/fabric/leather.dds`, BuildCabinGrain) held to the statistics of Kunos'
  PlasticDetail / alcnt / leather, tiled per material from measured uv density (28 / 16 / 12 per
  metre), gloss from Kunos' cabin medians, txMaps `ac_maps_cabin.dds` (84/255/85). Swatch keeps its
  colour with alpha 0 (the detail mask open). Textured materials, tyres and warning lamps are left
  alone. Baked occlusion, which Kunos cabins also lean on, is NOT attempted. test_cabingrain.py.
  Needs the 1000R re-exported to see it.

## Tyre quality and grip - looked at 2026-09-23, question left open

Testers report that raising a tyre's QUALITY in Automation has strange effects on grip.

- **The exporter never reads quality.** It reads Automation's own coefficient (`u_xf`, `u_xr`) and
  writes it as DX_REF/DY_REF. test_tyregrip.py builds one car twice with only that figure changed
  and proves nothing else moves with it: FZ0, RATE, both pressures, LS_EXPX/Y, the inertia, the
  rolling resistance and the legacy slope are all identical. So the strangeness is not in the
  mapping; it is in what quality does to Automation's own number, or in how AC responds to it.
- **It cannot be answered from outside Automation.** The tyre parameters exist only while the game
  is running - they are not in the api dump, the game's scripts (`Content/bscripts/escripts.zlua`)
  are encrypted, and no two exported cars differ by quality alone.
- **So the export writes them down.** Every numeric field of each axle's parameter table, sorted,
  with the quality setting beside it, as comments at the top of `tyres.ini`. TO ANSWER THIS: export
  one car twice, at two tyre qualities, and diff those lines.
- **Checked and sound:** the legacy DX0/DX1 pair matches the stock fleet (DX0/DX_REF median 1.001
  over 439 stock axles; DX1 median -0.046 against our -0.047, and it does NOT track grip, so a
  constant is right); the cold-to-ideal pressure gap is a class constant; no car ships the
  benchmark compound (it is behind a checkbox).
- **AND THE GRIP LEVEL ITSELF, which went the other way from what was expected.** The testers say
  the cars have TOO MUCH grip. Measured, our tyres are in fact less grippy than AC's own of the
  same class - Automation's coefficients are honest and Kunos' are generous:

  | class | AC fleet DX_REF (p10 / median / p90) | ours (min / median / max) |
  |---|---|---|
  | slick / race | 1.30 / 1.48 / 1.80 | 0.97 / 1.37 / 1.48 |
  | semi / sport | 1.51 / 1.53 / 1.82 | 1.07 / 1.21 / 1.24 |
  | street | 1.19 / 1.26 / 1.31 | 0.92 / 0.93 / 0.95 |

  A road car arrives about a quarter DOWN on any Kunos road car. So "too much grip" is not the
  export inflating the level: asked 2026-09-23, the judgement was to leave it alone - most AC
  tyres sit on the sporty end anyway, and the cars in question were built with very grippy tyres
  in Automation. DO NOT rescale the classes without asking again.

- **The one place we DO add grip over Automation's own figures** is lateral: `DY_REF = DX_REF`,
  where Automation puts u_y at 0.82 of u_x. That was measured - every one of the 86 stock v10 cars
  sits between 0.966 and 1.056, median exactly 1.000, so Automation's pair is plainly normalised
  differently - but it does mean cornering grip is written about a fifth above what Automation
  states. If "too much grip" is specifically about CORNERING, this is the line to question first.

## 2026-09-26 - first in-game look at the 2026-09-22 batch, and what it turned up

Seen on a 1000R exported with part of the body cut away (SHOWCAR - Bweb 1000r SUSPENSION TEST).

- **The seat is white again** - CONFIRMED.
- **The suspension swings** - CONFIRMED, but the spring and damper moved with the arm instead of
  compressing. FIXED BLIND (4549f69): SplitCoilover takes the coilover out of the swinging half into
  COILTOP/COILBOT/SPRING nodes; the script aims the halves at each other from where the arm's own
  matrix says the eye is, and scales the spring. test_coilover.py drives it on real geometry. Not
  seen in game yet. On the GT3 and Da Kar the top half is empty (perch welded to the damper body,
  so it all rides with the bottom); at full bump the damper body's top reaches the top mount.
- **The first export CRASHED Automation** - my report line overflowed a fixed buffer (see "Things
  that have caught us out"). FIXED (00b998e) and test_buffers.py added.
- **Brake disc clipping the caliper** - FIXED, CONFIRMED in game 2026-10-22 (9711a9a): no longer
  clips. Still OPEN, user's call to leave for now: (1) the disc still LOOKS like it spins off
  balance, although the in-game probe proved AC turns it exactly about its own axis and the rotor
  is round, flat and centred to 0.1 mm - leads not yet chased: its vanes are irregularly spaced
  (vertex count per 5 degrees varies 11 to 45, so the vent pattern itself is lopsided), and the
  ksBrakeDisc blur/glow textures; (2) the opened caliper looks a bit strange - the inboard half
  moves up to 15.5 mm on the 1000R and up to 24 mm on thick discs, and the bridge stretches.
  The hub turning with the disc (121d0e4) shipped in the same export.
- **Bus FFB** - CONFIRMED fine in game 2026-10-22.
- **Bus doors - FIXED, CONFIRMED in game 2026-10-24** (b5d1f8d). They had stopped short of the frame. Each leaf pivoted at
  its middle and slid the marker's 0.2 m, ending 0.23 m short, half outside the body. The user's
  BeamNG screenshot (2026-10-22): leaves end square to the bus at the edge of their own frames,
  from the skin inward. FIXED BLIND: handbrake.lua now turns each leaf, the same way round, about
  a point HALF ITS MEASURED WIDTH INSIDE the car level with its middle - which lands it exactly
  there. Replayed on all six real leaves: at their frame edges within the leaf's thickness, skin
  to 0.9 m in. The marker's slide is read and reported but no longer moves anything. Mid-swing a
  free edge pokes out past the skin by up to 0.19 m. The installed bus's handbrake.lua was
  patched to match (old copy kept in the session scratchpad); a re-export writes the same.
- **4x4 checked 2026-10-22, correct.** AC's drivetrain.ini FRONT_SHARE is a PERCENTAGE (reference
  cars installed: 15, 34, 40, 50; a FRONT_SHARE=1 seen under TYPE=AWD2 is ignored by AWD2).
  Automation's Gearbox.PowerDistribution is a fraction; we write it x100 (Z-Line: 0.45 -> 45) and
  the AWD_FRONT_TORQUE_DISTRIBUTION slider is in percent too (20-65). brakes.ini's own FRONT_SHARE
  is brake bias, a 0-1 fraction, and is written as one. The installed 180STR, SHOWCAR 180STR and
  Malevolent still read the old fixed 40 - exported 09-02 to 09-12, before 85d3260 (09-17).
- **Pushrod corners get no compressing coilover - by design.** Z-Line Zperformance re-export
  2026-10-24: coilovers on the 2 front corners only. Its rear is Suspend_Pushrod: the damper lies
  ACROSS the car inboard (yellow sleeve axis x), no spring helix in the corner, so SplitCoilover
  correctly finds nothing to compress and the inboard unit swings rigidly with the arm (close to
  the pivot, so it moves little). Animating a rocker is not built. The same export: AWD read as
  Advanced (FRONT_SHARE 45, electronic-LSD centre), calipers opened (out 5.3 / in 22.9 mm). This
  car's discs are MI_BrakeRotor_Carbon WITH a 1024 diffuse map, unlike the 1000R's flat grey.
- **Locked 4x4 exported as RWD - AGAIN (2026-10-24, the Lyft).** The 09-17 fallback read
  Gearbox.DriveType.Name, which only ever existed in test_awd's stand-in: the Lyft's save says
  DriveType_FLong4x4_Name but no drive type name is anywhere in its dump. FIXED BLIND: DriveTypeOf
  now also reads GetCarParameters (an old probe printed CenterDiff=VISCOUS DrivenWheels=ALL off the
  180STR) and treats a recognised CENTRE DIFFERENTIAL - on DriveType or in the parameters - as all
  four driven; named wheels still win. A locked 4x4 with PowerDistribution 0 writes 50/50 and a
  fully locked centre. The dump now prints Gearbox.DriveType and those parameters, and what
  DriveTypeOf decided, so the next Lyft export shows exactly which field answered. ui_car.json's
  awd/rwd tag uses the same answer.
  THEN THE DUMP SPOKE (re-export 13:27): the Lyft has DriveType.DrivenWheels REAR and CenterDiff
  4X4 - Automation names the PRIMARY axle on a locked 4x4. The centre-diff fallback never ran,
  because REAR answered first; test_awd even held this exact shape expecting RWD. Now a LOCKED
  centre overrides a named axle (REAR or FRONT); other centres beside a named axle - never seen -
  still defer to it. Needs one more Lyft re-export to confirm in drivetrain.ini.
- **Warning lamps CONFIRMED working 2026-10-24** (Lyft), but dim: lit at a 2.2 peak, the bottom of
  what installed cars' cluster lamps use (textured 2-7, LEDs 30-60). Now x4 via a BRIGHTNESS line
  at the top of each car's telltales.lua, tunable per car. CONFIRMED fine in game 2026-10-28.
- **Materials audit 2026-10-28 - what Automation hands over that we ignore.** The SDK's per-slot
  Multiplier IS the PBR value: matched name by name against the user's BeamNG export of the Yugi Oh
  (BeamNG roughnessFactor = our xrough, metallicFactor = xmetal, normalMapStrength = xnm). We used
  none of them - only opacity's. Consequences seen in the four newest reports: textured carpet and
  suede (rough 1.0) fall to the glossy "default" row; leather (rough 0.85, normal 0.4) gets a
  medium highlight and a FULL-strength normal map; vinyl (0.55) is shaded the same as leather.
  Also unused: roughness/metallic/AO TEXTURES, Automation's own detail maps and their UV scale,
  the secondary tint. sRGB flags are fine (one modded baked texture is the only linear colour map).
  Rough 0 with no texture (gauges, lamps, M_BlackRubber, Black) reads as "not authored".
  BUILT 2026-10-28 at the user's go (1 and 2 of the proposal), not yet seen in game:
  (1) for materials whose class was a guess from the name (plastic, fabric, leather, matte,
  default, metal, brightmetal; not glass/tyre/disc/lamps), an AUTHORED roughness sets the exponent
  to 16/r - that one curve runs through the Kunos medians at Automation's roughness for each class
  (steel 0.2->80, plastic 0.4->40, leather 0.85->19, fabric 1.0->16) - and, for non-metals, the
  specular down the same medians (0.30 / 0.20 / 0.15 / 0.08). Carpet and suede go 0.30/58 ->
  0.08/16; vinyl 0.15/20 -> 0.18/29; plastics unchanged; leather's sheen was already right.
  (2) normal maps at Automation's strength (leather 0.4); strength 0 drops the map. Each material's
  report line notes "Automation r.. m..: spec a->b exp c->d". tools/test_surface.py compiles the
  writer's own code. Remaining from the audit: roughness/metal/AO textures, Automation's detail maps
  and their scale, the secondary tint.
  TEXTURES, same day: a fleet tally of every report found NO material with Automation's own
  detail map or detail normal (so nothing to build), roughness maps on 14 (chrome fixtures,
  grilles, plates, brushed steel, alcantara, carpet, suede), metallic maps on 7, AO on 4 (one
  modded cabin pack: CS_ carpet, suede, two plastics), specular maps on none. BUILT: a mapped
  roughness/metalness is the map's channel average x its scalar (as BeamNG/Unreal combine them)
  and feeds the surface code - alcantara's x2 and carpet's x1-over-a-map finally mean something;
  report shows r..(map). The SDK's channel defaults to A, and single-channel maps decode with
  alpha 255, so a blank alpha falls back to R. AO is baked into the colour at HALF depth x its
  multiplier (Unreal shades only ambient with it; AC's cabin rows split ambient/diffuse 0.34/
  0.36), after grain and lerp, re-encoded. NOT built: per-pixel gloss (txMaps from the roughness
  map) - only alcantara and brushed steel are on MultiMap with a map, and it rests on how AC's
  shader reads each txMaps channel, unverifiable offline. Secondary tint not touched.
- **Lyft side by side with Automation, 2026-11-29** (user screenshots, exterior + interior):
  - FLOOR nearly white - CS_Carpet_Inst is tint 000000 over a map averaging B0B0B0, and black tints
    skipped the grain step, so the map shipped at its own brightness. FIXED BLIND: black takes
    0D0D0D (Automation's darkest cabin colour) and the grain keeps the pile. CONFIRMED 2026-11-29:
    report grain->0C0C0C, floor dark in game.
  - MIRRORS broken inside - the fixture's glass is a RING with an empty middle; the glass was cut
    from the chrome cap's triangles facing EITHER way, so it took the curved back of the cap: 41 mm
    deep, 83% of the opening. FIXED BLIND: the ring's inner edge is traced and the glass built flat
    across it, 2 mm behind the bezel, facing -z; the cut is the fallback. On the Lyft's real ring:
    44 points, flat, 0.0226 m2 (the cut was 0.0191). tools/test_mirrorglass.py. CONFIRMED in game
    2026-11-29: both door mirrors show clean flat glass (user: "seems a little closer now").
  - PAINT chalky: E4D257 (H74 S.38 V.55) encodes to BBC39D correctly - NOT a double sRGB - but
    Automation reports this paint METALLIC 0.57, which in a PBR renderer takes 57% of the colour
    out of the diffuse and returns it through coloured reflections. We hand AC the full colour as
    diffuse. NOT BUILT: the user judges the difference to be mostly lighting - open sky in AC
    against Automation's indoor showroom - so leave paint colour alone unless it comes back.
  - HEADLINER / A-pillar "marble": rays from the driver's eye hit RB_RK_Alcantara_Master (front
    faces); its diffuse is smooth (9% variation) and its normal gentle (4.9 deg median), and no
    trim is within 4 mm of the body's back faces. No fault found; possibly AC's brighter daylight
    on that suede. Left alone pending a closer look from the user.
  - The black spike under the mirror in the exterior shot is a shadow (user).
- **The anti-roll bar sits still** while the arms move (it crosses the car, so the split leaves it
  on BODY). Offered: cut it at the centreline and turn each half with its arm, leaving a seam
  where a real bar twists. 2026-10-22 the user said KEEP IT AS IS for now - do not build unasked.
- **Modded glow** - PARKED 2026-10-22 as a mod issue. Two modded materials tried, neither glows,
  and the SDK hands both over with emissive tint 000000, no emissive map, ordinary multipliers and
  no light type. The user knows of no material that does glow to compare against. The emissive
  path itself (a material that DOES carry a tint, like the WhiteLED found on 09-22) is built but
  has never been seen in game.

## Moving suspension - BUILT 2026-09-22, swinging CONFIRMED 2026-09-26

The research below stands; this is what was done with it. Each corner's suspension now swings with
its wheel, and the whole thing needs a re-export and a drive before it can be believed.

- **The split.** Welding the vertices and walking the triangles turns a corner into 37-42 real
  parts. On every installed export, 35-40 of them lie within 0.49 m of the hub and exactly TWO
  reach past 0.78 m - the anti-roll bar and a bracket at its end, which cross the car - with 0.3 m
  of clear air between the groups. The cut is at 0.6 m: the corner's own parts go under a new node
  `SUSPARM_<corner>` standing at the assembly's inboard edge, the bar stays on BODY.
- **The turn.** `extension/suspension.lua` turns each node about the car's fore-aft axis by
  `asin(travel / reach)`, where reach is that assembly's outboard distance from the axis, written
  into the script at export. Travel is the wheel's height along the CAR'S OWN up vector, measured
  against the first frame - not `suspensionTravel`, whose sign nothing here can check.
- **What was verified without the game:** the arm follows the wheel to within a millimetre at
  every travel, the pivot cannot move (the geometry is rebased onto it), lifting the whole car
  turns nothing, travel past the arm's own length clamps at 35 degrees, and the rule leaves clear
  air between what swings and what stays on all four cars measured. test_suspension.py.
- **What could still be wrong in game:** the spring and damper swing with the arm instead of
  compressing, because a node can turn but not stretch; the assembly's inboard bushes rotate a
  little where a real one has several pivots; and if AC moves the wheel node in a way that does
  not show up in `wheel.position`, nothing will move at all. The first thing to look at is whether
  the arms move AND stay attached at the chassis end.

## The research behind it - 2026-09-22

Asked whether it is possible. It is, and AC has a first-class mechanism for it that we do not use.

- **What we ship today:** the hub and the caliper hang on `SUSP_xx`, which AC moves with the wheel.
  The ARMS - `F_SUSP_0_LF` and the rest, 10 to 13 chunks a car, 0.24 to 0.73 m long - are parented
  to BODY and never move at all. So at travel the arm-to-upright joint visibly separates.
- **What Kunos do:** `CAR_SUSP_LF.ksanim` and its three siblings, shipped by 71 installed cars.
  The format is simple and is decoded: int version (2), int node count, then per node a name, a
  frame count (100 on the GT40) and that many frames of quaternion + position + scale, each the
  node's LOCAL transform. The GT40's file drives HUB_LF from y 0.219 to 0.388 - 169 mm of travel -
  and turns each arm through it.
  Their source scene is in the AC SDK: `sdk/dev/car_pipeline_2.0rev/Scene templates/` holds
  `GT40_animated_suspension_example` and `Costraint_suspension_Only.fbx`, whose nodes are
  `SUSP_LF`, `DIR_suspupLF`, `DIR_suspdwLF`, `g_Susp_ALever_Top_LF` and so on, rigged with
  `FbxConstraintAim` and baked to curves. Their own moving mesh is small (the MX5's is 190-377 mm -
  the upright), and CSP ships a config for the GT40 that HIDES its animated arms because they
  "break on replay", so this is not a solved problem even at Kunos.
- **What generating one would take:** each arm's inboard pivot and axis (inferable - the far end
  from the hub, and the direction its bushes spread in), the hub's travel range (we already write
  PACKER_RANGE), and a small binary writer. It can be checked without the game: the outboard end
  must track the hub to a millimetre over every frame and the inboard pivot must not move.
- **The risk** is that it is visual and unverifiable offline, and a wrong pivot looks worse than a
  static arm does. Decide before building.

## Never looked at in game

All of this is built, installed and believed correct, and nobody has driven it:

- **The bus's doors, past "they rotate the right way now".** Which way round each leaf swings is
  unconfirmed: each pair is opposite by construction, but if BOTH pairs open backwards it is one
  constant, `HANDBRAKE_TURN_SIGN` in ExportManager.cpp, and nothing else. The 0.2 m inward slide
  and the 0.25 s travel have not been seen either.
- **`data/cameras.ini`**, which we now ship for the first time - five views placed from the car's
  own body. AC's chase cameras are global (`system/cfg/chase_cam.ini`, 3.0 m and 3.9 m behind the
  origin) and sit inside anything long, which is what the view behind and above is for.
- **The bonnet camera on a body that has none.** Automation handed the bus `(0,0,0)` for it, so it
  fell back to a fixed 0.90 m - the middle of the cabin, below the floor. It comes off the driver's
  eye now, 0.94 m ahead and 0.37 below, where the library's 124 cars put theirs.
- Cockpit, dash and hood cameras
- 4x4: torque split, centre diffs, AWD setup sliders, and locked-4x4-exported-as-RWD - AWD DRIVEN and CONFIRMED 2026-10-24 on the Z-Line Zperformance (Advanced AWD, 45% front). A locked 4x4 is still undriven - and NO exported car is one (the 180STR is Viscous AWD; its installed copy predates the 09-17 fix and says VISCOUS is unknown, so a re-export would test the viscous centre). Mirrors CONFIRMED fine in game 2026-10-24.
- Fuel types - tank mass and consumption per fuel
- Carbon fibre tint (CONFIRMED 10-24), stamped normal maps, washed-out interior materials, see-through seats (CONFIRMED fixed 10-28)
- Needle maximums (user 10-28: "do read their max, if I'm not mistaken" - PROBABLY fine), and the boost needle resting at 0 rather than +15 psi (unchecked)
- The interior mirror picking glass rather than housing
- The 2026-09-13 batch: red headlights (CONFIRMED white 10-28), AC_MIRROR on mirrored fixtures
  (CONFIRMED 10-28), z-fighting from mesh welding (none seen 10-28), rake on staggered-tyre cars,
  adjustable gear ratios, green matte plastic, flame height
- The warning lamps and the paint layout above
- **The digital dash, rebuilt as Automation's own** (2026-09-20) - CONFIRMED WORKING in game 2026-09-21, on the PS Auris: layout, proportions, live lap time, tyre colours all as previewed. It copies the standard race dash
  as BeamNG shows it - rev bar, RPM, and the three by two grid - measured off the fixture's own
  2048x1024 artwork, which the screen samples whole; so the canvas now takes the ARTWORK's shape
  (1024x512) rather than the panel's (it was 512x135 on the PS Auris). `python
  tools/dashpreview.py` runs the real script against stubbed CSP calls and shows both the standing
  and at-speed frames. Choices made where the artwork leaves them open, all easy to change:
  VALUE1-3 are FUEL, WATER and OIL (what BeamNG shows); the green, red and blue bars are throttle,
  brake and clutch; the four tyre boxes colour against each tyre's own optimum temperature; SPLIT
  is the delta to the best lap; ESC is never lit because AC has no stability control. Not copied:
  the row of coloured shift-light dots on the older wheel-mounted dash - the newest artwork has
  none. Colours are real (nothing above 1) and the screen glows through its emissive, set once by
  the script at 2; the old dash drew at 2.4 and would have turned amber yellow on a clamping
  target. Screens that carry a blank 2x2 instead of the artwork get the same layout at the panel's
  own shape.

---

## Open, in the order worth taking them

1. ~~The bus's doors~~ - DONE, confirmed in game 2026-10-24 (b5d1f8d).
2. **DONE - the bus's sound CONFIRMED fine in game 2026-10-24** after re-export and re-record. Was: "sounds like a single cylinder" - a cause was found and fixed
   2026-09-22 (its exhaust was choking it to a third of its torque in the simulator; see above),
   but that needs a re-export, a re-record and an ear before it can be called answered. The
   original diagnosis follows.

   **Original notes.** The recording is NOT at fault: the
   samples measure a correct I6, fundamental dead on the firing frequency (20 Hz at 400 rpm, 110 at
   2200) with all six pulses within 4% of each other. Two things are odd and one of them is
   probably it. The rev range is 500 to 2200 rpm, so firing runs 25 to 110 Hz where every other car
   we have generated sits three to four times higher - at idle you are hearing separate pulses,
   which is what a diesel does. And the samples carry rpm-INDEPENDENT tones at ~3.85 kHz and
   6.6-6.9 kHz - the same frequencies at 570 and at 1400 rpm, so they come from the synthesis
   rather than the engine - where two other generated cars have essentially nothing above 1 kHz.
   Start by asking whether it reads as slow thumps or as a metallic buzz.
3. **Shine and colour read differently from Automation's own render.** Half answered 2026-09-22 -
   see above: each paint now carries its own shininess, and the gloss map was re-measured. What is
   left is the COLOUR half, and the next step is to read the shininess numbers off a fresh export's
   geometry report so the relative rule can become an absolute one.
4. **Interior materials "look much worse than Automation"** on a second tester bus (green/white),
   not on this machine. Our cabin coefficients are NOT low - ambient 0.34 / diffuse 0.30-0.36 against
   Kunos' INT_ medians 0.30 / 0.25 over 2550 materials - so the difference is elsewhere: Kunos bake
   occlusion into their cabin textures (INT_*_OCC), and Automation's gauges are backlit where ours are
   not. Needs that car's export to diagnose.
5. ~~A car with several dash panels lights one.~~ Fixed 2026-09-22, unverified - no exported car
   has two, so it stays here as the thing to watch if one ever does.
6. **`docs/ISSUES.md`** - several dozen unverified leads from reading the code, none reported by
   anyone. The three marked worth starting with - the alignment line, the script handover and the
   driver pose - were FIXED 2026-11-30 for the release (see docs/RELEASE.md section 6).

Closed as not ours: the MDR needles (the mod is not installed), emissive interior materials
(declared BeamNG-side), CSP's own YouTube/Web apps.

---

## Things that have caught us out

- **`ksEmissive` is not the leading float.** A kn5 property is a float, then a vec2, a vec3 and a
  vec4, and AC reads each property from the slot of its own type. A colour written into the first
  float reads as black. Stock cars keep theirs in the vec3 - abarth500's INT_Display has (3,3,3).
- **Content Manager's custom showroom runs no CSP script.** Car scripts and scriptable displays do
  not exist there, so anything driven by one has to be judged in game. What the showroom shows is
  the material's own texture, which is why the lamps' fallback texture matters.
- **acTweaker's headless-recorder test can time out** when run alongside everything else - it
  spawns engine-sim under a deadline. It failed once on 2026-09-21 with nothing changed and passed
  on a rerun. Rerun it on its own before believing it.
- **A display draws real colours; the glow is the material's.** Canvas values above 1 get
  clamped per channel on the way to the screen, which turns amber yellow and lime cream. Kunos
  draw true colours and light the display with ksEmissive - the dash script sets it on its own
  mesh at start, since the screen is chosen after the kn5 has been written.
- **Two lamps can share one uv tile.** The indicators are one tile used twice, mirrored by the
  quad's own winding, so anything that identifies a lamp by where it looks cannot tell them apart.
- **Heredocs eat a level of backslashes** in this environment. Patch scripts that contain `\r\n`
  or `\n` get silently corrupted; write the patch to a file first.
- **`o[0] += i32()`** in a hand-rolled reader loads the old offset before the call advances it.
  This quietly broke a kn5 parser in a test, which then passed while reading nothing.
- **A DESCRIPTION THAT WAS NOT SAVED COSTS A WHOLE ROUND.** An export ran on the previous markers,
  the axis in the report was the one the OLD marker asked for, and both of us reasoned from it as
  though it were new. The report now prints which coloured arrow each marker named - read that line
  first whenever a prop behaves exactly as it did before the change.
- **A fleet median is a rule about the fleet, not about physics.** Every fault the bus found was
  one: rolling resistance written as a force, tyre rate from size alone, a wheel plane vouched for
  by a brake hub, camera positions as constants. None of them was wrong on the 124 cars they were
  measured on, and all four broke at 8.8 tonnes and 12 metres.
- **The repo stores `.cpp` files with LF**, and `.gitattributes` says `* -text`, so git converts
  nothing. A patch script that writes a file back as CRLF turns the whole file into one diff -
  check `git diff --stat` after any scripted edit and expect a few hundred lines, not eight
  thousand.
- **Measuring a part's extents needs the PART's own directions.** Taking its longest axis and then
  measuring across that along any convenient perpendicular pair is right only while the part lies
  square to them: a door mounted at 45 degrees measured 0.67 by 0.67 instead of 0.91 by 0.04 and
  was refused for not being flat. One decomposition, all three directions out of it.
- **The `_s` string functions end the process on overflow; they do not truncate.** swprintf_s,
  sprintf_s, strcpy_s and strcat_s call the invalid-parameter handler, which inside Automation is
  "SECURE CRT: Invalid parameter detected" and the game closing. The suspension report line (230
  characters into 220) crashed the first export that reached it, 2026-09-26 - and the report only
  runs inside Automation, so nothing offline saw it. Report text uses the `_TRUNCATE` forms, and
  `tools/test_buffers.py` measures every fixed buffer against its worst-case format.
