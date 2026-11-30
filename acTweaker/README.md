# acTweaker

The steps an Automation export cannot do for itself.

The exporter plugin runs inside Automation and only ever gets what Automation hands it. Some
things it never hands over — so those steps live out here, in a tool that can read whatever it
likes off disk.

```
python actweaker.py

To check the tool itself without opening it, or after changing anything in it:

```
python run_tests.py
```
```

Needs nothing but Python 3 (tkinter ships with it). `lupa` is optional and only used by the
self-test.

---

## Engine sound

Gives an exported car an engine note **synthesised from its own physics** - bore, stroke,
compression, cam profile, cylinder count, mufflers and exhaust, as Automation reports them.
Nothing is sampled from anything.

### Why it is not sampled

Automation generates real per-engine audio and hands it to the BeamNG exporter, and reading it
from a BeamNG export was how this worked at first. **That route is closed.** The Automation
developers confirmed those recordings are licensed for use **in Automation and BeamNG only**, so
it does not matter how they are obtained. The reader was *removed* rather than switched off,
because a path that must never be taken is better absent than tempting.

What replaces it is **AngeTheGreat's Engine Simulator** (MIT), which builds an engine note from
physics. It is bundled - see `enginetools/` - so there is nothing to install.

### Why it is not in the exporter

The exporter writes each car out as an engine-sim script, `engine-sim/engine.mr` beside the car.
Turning that into audio means running a simulator and recording about fifty seconds of it, which
a plugin living inside Automation cannot do. So the exporter states the engine and this states
the sound.

### Why there is no FMOD bank

Every account of AC engine audio says it needs a compiled `.bank`, and that a plugin cannot make
one. That is true of vanilla AC and false with CSP: `ac.AudioEvent.fromFile` plays a loose audio
file on a loop with `.pitch` and `.volume` writable every frame. An engine is then just one
looping event per recorded RPM, pitched to the RPM you actually want and crossfaded with its
neighbour. Proven in game.

### Electric cars are synthesised, not simulated

engine-sim models **combustion** - cylinders, bore, stroke, exhaust - and no arrangement of those
makes the noise of a motor. So an electric car takes a different route, and needs none of the
tools: press the same button and it skips staging, the simulator and the recorder entirely.

**A motor's sound is arithmetic, which is exactly why an engine's is not.** An engine is discrete
combustion events plus the resonance of the pipework carrying them away. A motor is a handful of
pure tones whose frequency is exactly proportional to shaft speed - the reduction gear's teeth
meshing, the motor's poles passing - over quiet broadband inverter and bearing noise.

Everything is expressed in **orders**, cycles per revolution of the shaft, because an order does
not change with speed: a 23-tooth pinion is order 23 at any rpm and the frequency is just
`rpm / 60 x order`. That is also what makes the loop seamless. Each file holds a **whole number
of revolutions**, so every integer order closes its own cycle exactly at the join - no crossfade,
no click, and no window that would dull the tone. The hiss is built from integer orders too,
rather than from a random generator, for the same reason: real noise would not loop.

It writes the same shape a recording session produces, so the whole delivery chain past that
point is shared - blending, volume, the `ext_config.ini` block.

**The donor bank's gear clunk is silenced too**, which is the one transient that is. Shift
sounds are normally left alone - a clunk from the wrong car beats silence, where a gearbox really
should be heard. A two-speed electric drive is silent when it changes, and the donor is usually a
manual, so its mechanical clack is exactly the sound that gives away what the car used to be.

**How it knows:** `extension/engine_sound.ini` carries a `[MOTOR] TYPE=electric` line, which the
exporter writes when the car's Automation description contains `!ev!`. It is not guessed from the
physics; a one-gear car with a flat torque curve is a plausible guess, and a guess should not
decide whether a car gets combustion audio.

### What you do

1. Export the car to Assetto Corsa, as normal.
2. Run `actweaker.py`, pick the car, press **Make engine sound**.

That is the whole job in one press: it stages the script the exporter left beside the car, runs
and records it headlessly through `es/esrecord-lib.dll` - no window, nobody watching - and
installs the result. **Open recorder** and **Install recording** are the manual route, for
auditioning an engine in engine-sim before committing or recording an unusual set of rpm points
by hand.

**Run it again after every AC re-export.** The exporter rewrites `ext_config.ini`, which removes
the block that loads the script. The recordings live outside the car and survive, so
**Install recording** puts it back in seconds - there is no need to record again.

### What it writes

| path | what |
|---|---|
| `extension/engine/EXH_<rpm>[_P].wav` | the recorded set, 16-bit PCM |
| `extension/engine/*.wav` | the ambient and charger sounds it needs, from `sounds/` |
| `extension/engine.lua` | the CSP script that blends them |
| `extension/ext_config.ini` | a `[SCRIPT_...]` block, between two `acTweaker` markers |

Only the region between those markers is touched, so anything the exporter or you put in that
file survives, and installing twice replaces the block rather than stacking another one up.

### Three things that are easy to get wrong

**One gain for the whole set, never one per file.** The set is normalised to a single shared
peak (`TARGET_PEAK`, 0.89 - not 1.0, so four simultaneous events can sum without clipping). The
loudness difference between samples is the engine getting louder with revs, and normalising each
file on its own destroys exactly that. How loud the car then is overall comes from
`extension/engine_sound.ini`, which the exporter writes from Automation's own noise figures.

**The top of the rev range is pitched up.** The recording stops at its highest point and the
engine revs past it, so the last stretch is one sample pitched up. The ceiling is computed from
the car's own `LIMITER` in `data/engine.ini` and clamped, rather than fixed - a fixed figure is
wrong on both sides.

**The turbo is deliberately not in the samples.** Turbo noise tracks BOOST, which depends on load
and throttle history, so it cannot live in samples indexed by rpm - the same 4000 rpm sample
would have to serve both coasting and full throttle. It lives in the generated CSP script instead,
driven by AC's own boost simulation, which exposes it live.

The sound source position is read from the car's `flames.ini`, which the exporter measures off
the exhaust fixture, centred laterally so a single side pipe does not put the whole engine over
on one side.

### Checking it without launching the game

```
python test_enginesound.py [folder of sample WAVs]
```

Needs no argument: it synthesises its own samples, so it is portable and depends on nothing
licensed. Installs twice onto a throwaway car to prove it is repeatable, then runs the generated
Lua under a real Lua with the CSP objects stubbed and sweeps the rev range in 17 rpm steps,
looking for the faults that would be audible: a silent gap, more than four voices at once,
volumes that do not sum to one, or a pitch running away past the last sample.

---

## Driver pose, dashboards

Not built yet. Named in the interface so the shape of the tool is visible.
