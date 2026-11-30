# acApps — the two editors that run inside Assetto Corsa

CSP Lua apps. They edit an exported car **on the car itself**, in the game, instead of by typing
coordinates into a window and re-exporting to find out where they landed.

    acTweakerDriver   where the driver sits — edits driver_base_pos.knh
    acTweakerFlames   where the exhaust flames are — edits data/flames.ini

## Installing

Copy each folder into Assetto Corsa's `apps/lua/`, keeping the folder name — CSP finds the
script by folder, so `acTweakerDriver/acTweakerDriver.lua` is the loader's rule and not a
convention:

    <Assetto Corsa>/apps/lua/acTweakerDriver/
    <Assetto Corsa>/apps/lua/acTweakerFlames/

Then enable them in Content Manager under Settings → Custom Shaders Patch → Lua apps.

## Using them

**Run them in a Practice session, not a showroom.** Content Manager's "Custom Showroom" is CM's
own renderer rather than Assetto Corsa, so it has no AC apps at all. In Practice the app sidebar
is on the right screen edge, and F7 gives a free camera to fly around the car with.

Both work the same way: click a marker to select it, then drag one of its coloured arrows to
move along that axis alone. Free dragging was tried first and rejected — you cannot nudge
something ten millimetres sideways without also moving it in two other axes.

The driver app **previews live**: bones are matched to the loaded car's nodes and moving one
writes straight into the scene, so the driver moves as you drag. Nothing reaches disk until
Save, and the original pose is kept as `driver_base_pos.knh.bak` before the first write.

The flames app needs a car reload before the flames themselves change; its markers update live.

## Why they are not in acTweaker

They were, and positional work was the wrong fit for an external window: it has to approximate a
car that AC already draws correctly for free. acTweaker keeps the jobs that do not need the car
on screen, like engine sound, and its Flames and Driver panels now point here.

## Checking them

    python tools/test_apps.py

No CSP outside the game, so nothing is executed — it compiles both scripts and checks what is
true on disk: that the folder and script names line up, that the manifest's `FUNCTION_MAIN`
exists, that the pose editor keeps a backup, and that a manifest does not claim to be read-only
while the script writes files. That last one is not hypothetical: the flames app shipped for a
week describing itself as "Read-only - it changes nothing" while saving `flames.ini` on every
press of its own Save button.

**One trap.** The checker runs whatever Lua `lupa` was built against and CSP runs LuaJIT. Lua
5.4 and newer make for-loop control variables const; LuaJIT does not. Code that compiles in game
can therefore be refused here, which is a difference in the checker rather than a fault in the
app.
