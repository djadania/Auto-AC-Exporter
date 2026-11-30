# Silent sound bank — parked

Parked 2026-09-05. Working, tested, and not in the default path. Nothing here is broken;
it was set aside because the borrowed bank is reliable today and this route costs a car its
tyres, wind, gear shifts and backfires until the CSP side is finished.

## What the problem was

Every exported car contains a ~37 MB FMOD bank copied out of the exporting machine's own
Assetto Corsa and renamed — on the Da Kar, the Lamborghini Countach's. Fine to drive, not the
exporter's to give away, and the car's own `License.txt` (written by Automation) claims
everything beside it came from Automation.

A car with **no** bank crashes Assetto Corsa, so it cannot simply be left out.

## What was built

A bank of our own containing nothing but silence, from the FMOD project Kunos ship in
`<AC>/sdk/audio/`. Proven end to end: a car loaded and drove on it with the engine still
playing from CSP loose files.

    tools/makebank.py        builds it, headless, ~20 seconds, no FMOD GUI
    tools/silentassets.py    mirrors the project's audio as silence

Three things in it were not obvious:

- **`-shared-audio-source-dir` does not override the project's assets.** The Assets folder
  has to be swapped outright, and `.cache` deleted, or the build re-uses previously encoded
  audio.
- **The bank is fixed-bitrate**, so its size follows total audio *duration*, not content.
  Full-length silence built to exactly the 33.7 MB the real audio did, which looked like the
  silencing had failed — it had not, it compressed to 0.1% against 95%. Truncating the silent
  sources to 0.2 s each is what makes it 1.44 MB.
- **Built as-is it declares the stock Tatuus's own GUIDs**, so both cars in one session
  collide. All 20 are regenerated. *The donor bank has this bug today and nobody has noticed,
  because nobody races a Countach alongside their own car.*

## What it costs, and why that decided it

CSP can reach 15 of the 16 events a car needs, so in principle everything is replaceable. Two
were built — wind and tyre noise, from CC0 recordings blended with generated noise
(`tools/buildsounds.py`, `acTweaker/sounds/`). Gear shifts, backfires, bodywork and horn were
not. Until they are, a silent-bank car is quieter than a borrowed-bank one.

## How to switch it on

Nothing needs rebuilding. It is already in the shipped plugin:

- Type **`silent`** or **`none`** in the exporter's sound donor box. Empty, or a car name,
  keeps the borrowed bank, which is the default.
- For the wind and tyre loops, call `enginesound.install(..., ambient_sounds=True)`. They are
  off by default because a car with a borrowed bank already has Kunos' recordings of both, and
  installing ours *replaces* them — a downgrade unless the bank is silent.

## How to resume

1. Source CC0 one-shots for gear shift, backfire, bodywork and horn. `tools/loopify.py`
   prepares anything downloaded; `door` has no CSP slot and stays silent.
2. Wire them into the generated script the way wind and skid already are.
3. Then `silent` costs nothing and can become the default.

## A correction worth keeping

The practical case for this was overstated when it was proposed: mod hosts were said to remove
cars containing Kunos assets, and there is no evidence for that. Borrowing a bank is standard
practice in AC modding — Content Manager ships a repair feature for exactly that workflow. The
distinction between owning a game and being licensed to distribute its files still stands, but
the enforcement risk attached to it did not.

The bank still wins on grounds that have nothing to do with licensing: 1.44 MB against 37, it
compresses to 19 KB in a package, it has no GUID collision, and export no longer needs to read
the machine's Assetto Corsa install at all.
