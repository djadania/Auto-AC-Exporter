# Automation → Assetto Corsa exporter

An export plugin for [Automation](https://automationgame.com/) that turns your car into a complete,
drivable Assetto Corsa car: the model, the physics, a full setup screen, the lights and the dash,
plus **acTweaker**, a companion app that gives the car an engine sound made from its own engine.

**[Download the latest release](https://github.com/djadania/Auto-AC-Exporter/releases/latest)**

## What you get

- **The model:** body, fixtures, glass, detailed wheels, brakes and moving suspension, with
  materials set up for AC.
- **Physics from the car's own Automation data:** engine and turbo, gearbox (CVTs and electric cars
  too), differentials, brakes, ABS and traction control, suspension, tyres, aero and fuel.
- **A setup screen** that opens on the car's own values: pressures, alignment, springs, ride height,
  anti-roll bars, dampers, differential, brake bias, gear ratios and more.
- **With Custom Shaders Patch:** working headlights, brake and reversing lights, indicators, a live
  digital dash, mirrors, glowing brake discs and exhaust flames.
- **Engine sound:** a sound borrowed from a car you own on export, or one synthesised from your
  car's real engine with acTweaker.

## What you need

- **Automation** (Steam)
- **Assetto Corsa** with **[Custom Shaders Patch](https://acstuff.club/patch/)** — tested on CSP
  0.3.0-preview736. Without CSP the car drives, but lights, the dash and the engine sound won't work.
- **[Content Manager](https://acstuff.club/app/)** is recommended for installing cars and making LODs.

## Installing

1. Download `acExporter-<version>.zip` from the
   [releases page](https://github.com/djadania/Auto-AC-Exporter/releases) and unzip it.
2. Close Automation's **export menu** if the game is open (the plugin file is locked while it is).
3. Run **`Install.bat`**. It finds your Steam games by itself and asks for a folder only if it
   can't.

Windows may warn "Windows protected your PC", because the files aren't code-signed. Click
**More info → Run anyway**.

**What the installer does** — nothing more than these copies, which you can also do by hand:

| From the zip | To |
| --- | --- |
| `plugin\` (both DLLs) | `Automation\UE427\AutomationGame\Content\ExportPlugins\` |
| `acApps\` (both folders) | `assettocorsa\apps\lua\` |
| `acTweaker\` | `%LOCALAPPDATA%\acExporter\acTweaker\`, plus a Start menu shortcut |

`install.ps1` is the script behind it; open it in Notepad to check. **`Uninstall.bat`** removes
everything again.

## Exporting a car

1. In Automation, open the export menu and choose **Assetto Corsa**.
2. Set the options (hover over each one for what it does) and export. The car is written to
   `Documents\Assetto Corsa Export\<folder name>\`.
3. Copy that folder into `assettocorsa\content\cars\`, or drag it into Content Manager.
   Keep the folder name: acTweaker finds the car's export by it.
4. Optional: open **acTweaker** from the Start menu, pick the car and press **Make engine sound**.

Every export writes `geometry_report.txt` into the car folder. If something looks wrong, that's the
first place to look.

The two in-game apps, **acTweaker Driver** and **acTweaker Flames**, let you move the driver and
the exhaust flames on the car itself in AC (Practice session, right-hand app bar).

## Sharing cars

An exported car contains a few files copied from **your own** Assetto Corsa install: the borrowed
sound bank, the flame textures and the driver pose. Those belong to Kunos (or the mod author of
the donor car). If you share a car, export it with the sound donor set to `silent` and use
acTweaker's engine sound instead. Automation's own engine sounds are never used.

## Known limitations

- The driver pose is borrowed from another car and usually needs adjusting with the Driver app.
- Spinning parts (fans, pulleys) turn at a constant speed.
- LODs aren't generated: use Content Manager.
- Damage visuals aren't exported.

Found a bug? Open an [issue](https://github.com/djadania/Auto-AC-Exporter/issues) and attach the
car's `geometry_report.txt`.

## Licence and credits

The exporter and acTweaker are released under the **GNU GPL v3** (`LICENSE`).

- Built on Camshaft Software's Automation exporter SDK (CC BY-SA 4.0). Thanks to Camshaft for the
  go-ahead to release it.
- Engine sounds are synthesised with [Engine Simulator](https://github.com/ange-yaghi/engine-sim)
  by AngeTheGreat (MIT) and ESRecorder by DDev247 (MIT).
- acTweaker ships with Python (PSF licence).

All licences are in the zip's `LICENSES` folder.

---

## For developers

| Folder | What it is |
| --- | --- |
| `acExporter/` | The export plugin. A C++ DLL that receives the car's meshes and textures and writes the kn5, and `Resources/acExporter.lua`, the script Automation runs, which writes the physics files. |
| `acTweaker/` | The companion app (Python/Tk): engine sounds, prop markers, packaging a car. |
| `acApps/` | The two editors that run inside Assetto Corsa, as CSP Lua apps: where the driver sits and where the exhaust flames are. |
| `installer/` | `Install.bat`, `Uninstall.bat` and `install.ps1`. |
| `tools/` | Offline checks for the generated physics, the sound-building scripts, and the release scripts. Each is run on its own with `python tools/<name>.py`. |
| `docs/` | `HOW-IT-WORKS.md` (how the code fits together), `GUIDE-DRAFT.md` (every option in detail), `ISSUES.md`, `STATE.md`, `RELEASE.md`. |

**Building the plugin** needs Visual Studio Build Tools with the C++ toolset. From `acExporter/`:

```bash
MSBuild.exe acExporter.sln -p:Configuration=Release -p:Platform=x64 -p:PlatformToolset=v145
```

**Running acTweaker from source:** `python acTweaker/actweaker.py`.
`python acTweaker/run_tests.py` runs its test suite; `python tools/test_apps.py` checks the in-game
apps without launching AC.

**Making a release:** `python tools/make_release.py` builds both DLLs and `acTweaker.exe`
(PyInstaller, see `tools/build_actweaker.py`), self-tests the exe and writes `dist/acExporter-<version>.zip`.
`python tools/set_version.py` sets the version everywhere.

**Not in this repo:** anything from Assetto Corsa except `silent.bank` (a silent sound bank rebuilt
from the FMOD project in AC's SDK, used only when `silent` is typed in the sound donor box);
Automation's engine audio, which may only be used in Automation and BeamNG; and build output.
