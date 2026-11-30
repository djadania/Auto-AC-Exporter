# Automation → Assetto Corsa exporter

An export plugin for [Automation](https://automationgame.com/) that writes a drivable Assetto
Corsa car: the model, the physics, the sounds and the CSP config.

## What is in here

| Folder | What it is |
| --- | --- |
| `acExporter/` | The export plugin. A C++ DLL that receives the car's meshes and textures and writes the kn5, and `Resources/acExporter.lua`, the script Automation runs, which writes the physics files. |
| `acTweaker/` | The companion app (Python/Tk): engine sounds, prop markers, packaging a car. Flames and driver pose used to live here and now point at `acApps/` instead. |
| `acApps/` | The two editors that run INSIDE Assetto Corsa, as CSP Lua apps: where the driver sits and where the exhaust flames are. Positional jobs belong where the car is already being drawn properly. |
| `tools/` | Offline checks for the generated physics — gearing, aspiration, springs, toe, scopes — plus the sound-building scripts. Each is run on its own with `python tools/<name>.py`. |
| `docs/` | `STATE.md` (where things stand - read this first after a break or on another machine), `HOW-IT-WORKS.md` (how the code fits together), `ISSUES.md` (leads found by reading the source), `GUIDE-DRAFT.md` (draft user guide). |

## Building the plugin

Needs Visual Studio Build Tools with the C++ toolset. From `acExporter/`:

```bash
MSBuild.exe acExporter.sln -p:Configuration=Release -p:Platform=x64 -p:PlatformToolset=v145
```

Then copy `Builds/Release/acExporter_x64.dll` into
`Automation/UE427/AutomationGame/Content/ExportPlugins/`.

## Running acTweaker

```bash
python acTweaker/actweaker.py
```

`python acTweaker/run_tests.py` runs its whole suite, including one that builds the window and
throws it away.

The in-game apps are checked separately, without launching AC:

```bash
python tools/test_apps.py
```

See `acApps/README.md` for how to install and use them.

## Things this repo deliberately does not carry

- Anything from Assetto Corsa, with one exception: `silent.bank`, a silent sound bank rebuilt
  from the FMOD project in AC's SDK, used only when `silent` is typed in the sound donor box.
  Real sound banks and the driver pose are copied out of your own install at export time,
  never redistributed here.
- Automation's generated engine audio, which may only be used in Automation and BeamNG.
- Build output, recorded samples, staged engine-sim engines, and `acTweaker/settings.json` —
  all machine-local, all rebuilt or re-recorded where they are needed.
