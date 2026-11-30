# Guide draft

A starting point for the user guide: every option, convention and method the exporter and acTweaker
support as of 2026-09-13, collected in one place. It is meant to be rewritten, so it favours complete
and exact over polished. Anything marked **Check** is worth confirming before it goes in the real
guide.

---

## What you get

Export a car from Automation and it arrives in Assetto Corsa as a complete, drivable car:

- **The model** — body, fixtures, glass, detailed wheels, brakes and suspension, with materials set
  up for AC's shaders, cutouts, a collider, shadows, and a floor under the car.
- **Physics** — engine and turbo, gearbox (including CVTs and electric cars), differentials, brakes,
  ABS and traction control, suspension, tyres, aero (including active wings), fuel, and AI settings.
  All from the car's own Automation data.
- **A full setup screen** built around the car's own values: pressures, alignment, springs, ride
  height, anti-roll bars, dampers, differential, brake bias, gear ratios, final drive, fuel, rev limit.
- **Custom Shaders Patch extras** — real headlight beams, brake and reversing lights, indicators, a
  working digital dash, live mirrors, an Android Auto head unit, brake-disc glow, and exhaust flames.
- **Moving parts** — gauge needles, the steering wheel, fans and pulleys, and an active rear wing,
  set up with markers in the car's description.
- **Engine sound** — a borrowed bank on export, and a sound synthesised from the car's own engine with
  acTweaker.

---

## Requirements

| For | You need |
|---|---|
| Exporting | Automation (Steam), with the exporter plugin installed |
| Driving | Assetto Corsa. **Custom Shaders Patch** is needed for lights, the dash screen, mirrors on painted fixtures, Android Auto and the generated engine sound. |
| Recommended | Content Manager — installing cars, the showroom, the paint shop, and generating LODs |
| acTweaker | Windows, 64-bit Python 3.8 or newer (tkinter included), and the Microsoft Visual C++ Redistributable (x64). Engine Simulator's recorder is bundled. |
| Optional | `pip install lupa` — only for acTweaker's self-tests |

---

## Installing the exporter

1. Copy `acExporter_x64.dll` into Automation's plugin folder:
   `…\steamapps\common\Automation\UE427\AutomationGame\Content\ExportPlugins\`
2. Start Automation. **Assetto Corsa** appears as an export target next to BeamNG.

Check: whether `acExporter_x86.dll` needs to ship as well (both are in the plugin folder today).

---

## Exporting a car

Choose Export → Assetto Corsa in Automation, set the options, and export. The car is written to
`Documents\Assetto Corsa Export\<Folder Name>\`. Copy that folder into
`<Assetto Corsa>\content\cars\`, or install it through Content Manager.

Keep the folder name the same when you copy it: acTweaker finds a car's export by that name.

### Text options

| Option | Default | What it does |
|---|---|---|
| **Brand** | `[PlayerName]` | The manufacturer AC groups the car under, and the name on its badge and in its description. Leave blank to take it from the car's name. |
| **Folder Name** | `[PlayerName] [PlatformName] [TrimName]` | The folder the car is written into. Characters Windows won't allow become `_`. |
| **Steering Lock** | `auto` | Degrees from centre to full lock — 450 is a road car with about two and a half turns lock to lock, 200 a single-seater. `auto` works it out from the front tyre width. Accepted range 60–540. |
| **Sound Donor Car** | `auto` | The folder name of an installed AC car whose engine sound to borrow (e.g. `ks_toyota_ae86`). `auto` picks by cylinder count, turbo and rev range. The donor must rev at least as high as this engine, otherwise the automatic choice is used and the report says why. Type `silent` or `none` for a silent bank instead. |
| **Mesh Detail** | `2` | The finest surface detail kept, in millimetres (0.05–20). `2` is invisible and takes about a third off a heavily decorated car; `3` is still safe on track; `0` turns it off. Text, number plates and interior fixtures are left alone — add `!` after the number (e.g. `2!`) to simplify those too. |
| **Fuel Tank (L)** | `75` | Tank size in litres (1–500). The car starts with a little under half a tank. |

Check: `silent`/`none` and the trailing `!` are not mentioned in the in-game tooltips.
Check: a value below 0.05 that starts with 0 (such as `0.02`) turns Mesh Detail off entirely.

### Checkboxes

| Option | Default | What it does |
|---|---|---|
| **Detailed wheels** | on | The rims, tyres and brakes as designed, instead of plain cylinders. |
| **Engine** | off | Export the engine. Only worth it if it can be seen. |
| **Exhaust system** | on | The full exhaust run. With it off, only the tailpipe tips are kept. |
| **Chassis** | off | The chassis structure — for an exposed spaceframe or a car without bodywork over it. |
| **Two-sided surfaces** | on | Draws panels Automation marks two-sided from both sides. Costs a second copy of those triangles; glass is never doubled. |
| **Generate a floor** | on | Closes the open underside of the body. Turn it off if the body already has one. |
| **Brakes** | on | Hub, disc and caliper. Discs glow under braking. |
| **Suspension** | on | The suspension arms, moving with the wheels. |
| **Metal in the paint shop** | off | Also offers the car's bare metal (rims, chrome, anodised trim) in Content Manager's paint shop. |
| **Benchmark tyre** | off | Adds a second compound, "Standard Semi Slick", identical on every car, for comparing cars without their tyres. Off by default because AI picks compounds at random. |
| **Driver** | off | Puts a driver in the car, with a pose copied from a car you already own (it rarely fits without adjusting). |

Check: the Driver tooltip says no `driver3d.ini` is written when it's off. The exporter actually
writes one that hides the driver: it uses `content\driver\invisible.kn5` if you have it, otherwise it
only hides the driver in the showroom.

---

## Setting a car up in Automation

Most things come across without any extra work. These are the conventions that switch on the rest.

### Description markers

Type these anywhere in the car's description (Car Designer → the trim's description text). Case
doesn't matter.

| Marker | Effect |
|---|---|
| `!ev!` | Electric car with one gear. The same marker Automation's BeamNG exporter uses. |
| `!ev2!` | Electric car with two gears (a short first gear 1.7× lower). BeamNG's exporter does not recognise it — use `!ev!` for a car meant for both. |
| `!classcooling!` | Tyre cooling follows the compound's class instead of the car's weight. |
| `~prop:…~` | Makes a fixture move. See "Moving parts". |

An electric car gets a motor instead of an engine, no fuel use, regenerative braking, no exhaust
flames, an electric dash strip, and a synthesised motor sound from acTweaker.

### Paint names

Create a paint with one of these **names** and apply it to a panel of a fixture. The paint's colour
doesn't matter.

| Paint name | Effect |
|---|---|
| `AC_MIRROR` | The fixture becomes a live rear-view mirror. Works on any fixture type; for a mirrored fixture, both sides become mirrors. The flattest pane in the fixture gets the reflection. |
| `AC_INFO` | The fixture's screen becomes CSP's Android Auto head unit (maps, music, rear camera). |

Watch: a fixture painted `AC_MIRROR` that is a single solid (a cube) reflects on every face — use a
flat panel for a proper mirror face.

### Moving parts

Moving parts are set with BeamNG-style markers in the description. The same marker works for both
the Assetto Corsa and the BeamNG exporter. The easiest way to write one is acTweaker's **Prop
markers** job; the format is:

```
~prop:<fixture>,<function>,<rot x>,<rot y>,<rot z>,<move x>,<move y>,<move z>,<min>,<max>,<offset>,<multiplier>~
```

| Field | Meaning |
|---|---|
| fixture | The number Automation's Fixtures panel shows for the part |
| function | What drives it (table below) |
| rot x/y/z | Degrees turned **per unit** of the function — the sweep divided by the range, not the total sweep |
| move x/y/z | Always 0 |
| min, max | The function's range, in BeamNG's units |
| offset | Added to the value; `-min` rests a needle on its first mark |
| multiplier | Always 1 |

| Function | Moves | Notes |
|---|---|---|
| `wheelspeed` | speedometer needle | range in m/s |
| `rpmTacho` (or `rpm`) | rev counter needle | |
| `watertemp`, `oiltemp` | temperature needles | °C |
| `fuel` | fuel needle | 0 to 1; follows the Fuel Tank option |
| `turboBoost` | boost needle | psi; the needle rests where it is modelled at no boost |
| `steering` | the steering wheel | degrees either way |
| `rpmspin` | an engine pulley or other spinning part | spins at a constant speed in AC |
| `radiatorFanSpin` | a radiator fan | spins at a constant speed in AC |
| `WING` | the active rear wing | Assetto Corsa only |

Gauge needles on angled dials (for example on an A-pillar) are supported: the needle turns about the
dial's own face.

---

## In Assetto Corsa

### Adjustable in the setup screen

Tyre pressures; camber and toe; wheel rate; ride height; anti-roll bars (if fitted); bump and rebound
damping; differential power and coast (if it's a limited-slip); brake bias; fuel; rev limiter
(combustion cars); each gear ratio and the final drive (CVTs: final drive only). Every slider opens on
the car's own exported value.

Brake bias can also be changed from the cockpit on every car.

### Custom Shaders Patch features

Everything in `extension\ext_config.ini` needs CSP:

- **Headlights** light the road, one beam per side, coloured like the bulb.
- **Brake and reversing lights** light up behind the car.
- **Indicators** flash, with front and rear pairs.
- **The digital dash:** a fixture with a screen shows a live display with a rev bar, gear, speed, fuel
  or battery, and lap times. LED fixtures work as shift lights.
- **Android Auto** runs on a fixture painted `AC_INFO`.
- **Brake discs** glow.

Check: the YouTube and Web apps in Android Auto stop on stock mod cars too — they are CSP's own, not
the exporter's.

### Flames

Exhaust flames come out of each exhaust tip, steered away from the wheels. The flame textures are
copied from a car in your own AC install. To adjust flames by hand, use the **acTweaker Flames** app
in AC (Practice session, right-hand app bar).

---

## acTweaker

Run `acTweaker.bat` (or `python actweaker.py`). Pick a car at the top; every job works on the picked
car.

### Car picker

- **Search** matches words in any order ("kar gto").
- **Sort** puts Automation cars first, or the most recently changed first.
- **Rescan** reloads the list.
- **Folder / All installs** chooses where to look. It normally finds every Steam AC install on its own.
- **Status** says whether a car can be edited. A car with a `data.acd` is packed, and edits to its
  `data` folder are ignored by AC.
- **Paths…** sets the recorder, ESRecorder, Engine Simulator, the Automation export folder and the AC
  cars folder by hand. Leave a box empty to find it automatically.

### Engine sound

Gives the car an engine note synthesised from its own engine: bore, stroke, cylinders, firing order,
cams, intake and exhaust.

1. Export the car and install it in AC, keeping the folder name.
2. Pick the car and press **Make engine sound**. It takes about a minute.
3. Load the car. The sound needs CSP.

Electric cars are detected automatically and get a synthesised motor whine instead; nothing needs
recording.

- **Install recording** puts an existing recording back, for example after re-exporting.
- **Open recorder** is the manual route: record in ESRecorder yourself, then press **Install
  recording**.

**Sample names.** If you bring your own samples, name them with the rpm near the end: `4000.wav`,
`EXH_4000.wav`, `EXH_4000_P.wav` (on throttle), `engine_4000_load.wav`, or ESRecorder's
`<engine>_<rpm>_<throttle>.wav`. At least 4 rpm points are needed.

Re-exporting keeps the engine sound: the exporter carries acTweaker's block over.

### Package car

Makes a zip Content Manager can install by drag and drop. It includes a README saying the car needs
CSP. If the car carries a borrowed sound bank, the zip says it isn't for redistribution.

### Prop markers

Builds the `~prop:` markers for moving parts.

1. Choose the **Part** and type its **Fixture number**.
2. Pick the **Rotation axis** by the colour of the arrow in Automation's fixture editor: Red, Green or
   Blue.
3. Pick the **Direction** the part turns as its reading rises (for the steering wheel: when steering
   right). Tick **Arrow points toward me** if the arrow points at you.
4. Enter the sweep and the scale printed on the dial, in its own unit (km/h or mph, psi, bar or kPa,
   °C or °F).
5. Copy the marker, or **Add to list** and **Copy all**, and paste into the car's description.

The preview shows what the marker will do, seen along the arrow. **Read a description** loads the
markers already in a car's description, so you can check or fix them.

---

## Re-exporting

- An export writes over the same folder. It doesn't empty it first, so a file from an earlier export
  can stay behind after the part that made it is gone — delete the folder for a completely clean
  export.
- The existing sound bank is kept unless you name a donor. Delete the car's `sfx` folder to have
  `auto` pick again.
- Everything in `extension\ext_config.ini` is regenerated, except acTweaker's engine-sound block.
  Hand edits elsewhere in that file are lost.

---

## Sharing a car

- A borrowed sound bank is Kunos' (or a mod author's) content from your own install. **Don't share a
  car that carries one.** Export with Sound Donor `silent`, or rely on acTweaker's engine sound.
- Automation's own engine sounds are never used: they are licensed for Automation and BeamNG only.
  The synthesised engine sound is made with Engine Simulator (MIT).
- The flame textures and driver pose are also copied from your own install.

Check: what exactly may ship, and in what form, before the guide promises anything.

---

## When something looks wrong

Every export writes `geometry_report.txt` into the car folder. It lists:

- every material and the shader it got,
- how each lamp was classified,
- which mesh each moving part matched,
- the chosen sound donor,
- mirrors, flames and the dash screen,
- the ground height, rake and wheel positions.

It is the fastest way to see why something came out as it did.

- **LODs:** generate them in Content Manager. `ui\cm_lods_generation.json` holds good settings to copy
  into CM's LOD dialog.
- **Car sits too high or low:** compare AC's setup-screen ride height with Automation's; the report's
  "What the physics expects" section shows the figures used.
- **A moving part doesn't move:** check the fixture number and the report's PROP section.

---

## Known limitations

- Spinning parts turn at a constant speed; AC can't tie them to engine revs.
- The driver pose is borrowed and rarely fits without adjusting.
- Tyre sidewall lettering isn't exported.
- Damage visuals aren't exported (panel cutouts only work in the showroom).
- A few effects look different in the showroom than on track, for example a faint indicator pattern
  over a round headlight.
