# Release audit - 2026-11-30

What a release would contain, what each piece is licensed as, and what has to be decided before
anything goes public. Decisions are the user's; items marked **DECIDE** are waiting on one.

---

## 1. What would ship

| Piece | Source | Licence | Notes |
| --- | --- | --- | --- |
| `acExporter_x64.dll` | our C++ | GPL-3.0 (see 2a) | Built from `acExporter/`. Embeds three resources, below. |
| - embedded `acExporter.lua` | ours | GPL-3.0 | 573 KB, most of it design notes in comments. Anyone can pull it out of the DLL. |
| - embedded `silent.bank` + `silent_guids.txt` | built from Kunos' FMOD project in `<AC>/sdk/audio/` | kept as a backup (see 2b) | Off by default (`silent`/`none` in the donor box). |
| `AuCarExport.h`, `AuCarExportDLL.h` | Camshaft SDK | CC BY-SA 4.0 | Compiled in, not shipped as files. |
| `acTweaker/*.py`, `acTweaker.bat`, `theme.py` | ours | GPL-3.0 | Needs Python 3 with tkinter. **Standard library only** at run time - `lupa` is for two tests. |
| `acTweaker/sounds/*.wav` | BigSoundBank CC0 + generated | CC0 | `NOTICE.txt` already records it. |
| `acTweaker/enginetools/es/esrecord-lib.dll` | ESRecorder (DDev247) | MIT | Licence file present. Needs the MSVC runtime. |
| `acTweaker/enginetools/es/es/`, `part-library/` | engine-sim (AngeTheGreat) | MIT | Licence file present. |
| `acApps/acTweakerDriver`, `acTweakerFlames` | ours | GPL-3.0 | CSP Lua apps; manifests say VERSION 0.2, AUTHOR acTweaker. |

**Building the zip: `python tools/make_release.py --version X`** (DONE 2026-11-30). It rebuilds
both DLLs, then zips only git-TRACKED files from `acTweaker/` and `acApps/` (tests and
`test_fixtures/` left out) plus `LICENSES/`, and anything in `docs/release/` at the top level
(empty so far - the README and install notes are the user's to write). It refuses a DLL older
than the source and anything on a never-ship list. Output: `dist/` (gitignored), 75 files,
3.5 MB. Checked: the unpacked zip imports every acTweaker module from itself, and the bundled
recorder compiles the Lyft's engine from it alone.

Cleanup DONE 2026-11-30: the four `acExporter.lua.bak*` and the two first-output test kn5s are
out of git; `main.mr` is neutral and the zip always writes a neutral one; the 32-bit DLL builds
again (the last one was from 09-19). test_esrecord.py now stages its own engine
(`acTweaker/test_fixtures/engine.mr`) instead of whatever was last staged on this machine.

## 2. Licensing - decided 2026-11-30

**a. The exporter's own licence - DONE 2026-11-30: GPL-3.0.** The user asked for open source and
picked GPL-3.0. Camshaft's SDK headers and the example the plugin grew from are CC BY-SA 4.0
(`acExporter/acExporter/License.txt`), and Creative Commons lists GPLv3 as a compatible licence
for BY-SA 4.0 adaptations (one way: BY-SA material into a GPLv3 work). `LICENSE` at the repo root
is the FSF's text, downloaded from gnu.org with the user's go-ahead (35149 bytes, 674 lines,
sha256 3972dc97...6986); the zip carries it as `LICENSE.txt` at the top, with Camshaft's
licence and credit kept in `LICENSES/`. Not legal advice - Camshaft can still be asked, since
they decide what export plugins may do.

**b. The silent bank.** It is silence, but it is Kunos' FMOD project rebuilt, and it still names
the Tatuus's events (`event:/cars/tatuusfa1/...`). Mods commonly ship banks built from that
project, but the project rule is that nothing Kunos-derived ships. Options: leave it in; or strip
it from the release build (the `silent` option then has to go too, or say it is unavailable).
It is off by default, so stripping it costs nothing today.
DECIDED 2026-11-30: KEEP IT, as a backup (user: most people won't access it anyway). It stays
embedded and reachable by typing `silent` or `none` in the sound donor box; nothing changes.

**c. What an exported car contains** - relevant to the guide's "Sharing a car" section, not to
the download itself. Copied from the exporting machine's own AC install at export time:

- `sfx/<car>.bank` - a Kunos car's recorded sound bank, ~20-50 MB. It also keeps the donor's own
  GUIDs, so a car and its donor in the same session collide (archive/silent-bank.md).
- `texture/flames/*.dds` - eleven Kunos flame textures.
- `driver_base_pos.knh` - a Kunos driver pose, when one is copied.

And `License.txt`, written by Automation, says everything in the folder was produced by Automation
and licenses it CC BY-NC-SA 4.0 - which is not true of the three items above. Anyone sharing an
exported car is handing out Kunos files under a licence that is not theirs to give.

**d. Credits** the release must carry: Camshaft (SDK), engine-sim (MIT), ESRecorder (MIT),
BigSoundBank (CC0, courtesy only).

## 3. What every export writes besides the car

| File | Size (Lyft) | Purpose | Suggestion |
| --- | --- | --- | --- |
| `geometry_report.txt` | 208 KB | Our diagnosis of the export | **Keep** - it is how other people's bug reports get read. |
| `automation_api_dump.txt` | 640 KB | Raw dump of everything Automation hands over | Keep or move behind a checkbox; useful for bug reports, noise for everyone else. |
| Method probes in the dump | - | Only with `!probe!` in the description | Already opt-in. |
| `engine-sim/engine.mr` | 10 KB | Input for acTweaker's sound | Needed. |
| `StampTexture.png`, `.car`, `License.txt` | - | Written by Automation, not us | Not ours to change. |

Every written ini already has `DEBUG=0` / `DEBUG_LOG=0`; no generated CSP script calls `ac.debug`.
The in-game suspension probe from October is gone.

**Car size.** The Lyft's `model.kn5` is 221 MB (textures go in uncompressed). That is a lot to
share and to load; worth deciding whether it matters before strangers start posting cars.

## 4. Version number - DONE 2026-11-30, starting at 0.2.0

The September tester pack counts as 0.1, and the acApps manifests already said 0.2.
`acExporter/acExporter/Version.h` is the one source; `python tools/set_version.py X.Y.Z` writes
it there, in `acTweaker/version.py` and in both acApps manifests, and `tools/test_version.py`
fails if they disagree. `make_release.py` takes its version from there and refuses to package
while they disagree. Where it shows:

- Automation's exporter list: `GetExporterVersion` takes a NUMBER, so it is
  MAJOR*10000 + MINOR*100 + PATCH - 0.2.0 shows as **200**.
- The geometry report's first line: `Automation -> Assetto Corsa exporter 0.2.0`.
- Every generated file's `; Generated by the Automation Assetto Corsa exporter 0.2.0` line
  (23 written by the script, 6 by the C++), and engine.mr's header. The script gets it through
  the `@@EXPORTER_VERSION@@` token, replaced in dllmain.cpp's `LuaSource` as the script is handed
  to Automation - length and text both come from the replaced script. Checked on the built DLL
  through ctypes: 200, no token left, length 15 shorter than the source.
- acTweaker's window title.

`ui_car.json` is left alone on purpose: its `version` is the CAR's, shown by Content Manager,
and belongs to whoever publishes the car; its `author` is player-facing text.

## 5. Personal details in what would ship

Clean. Nothing has an email or a machine path. "Djadania" appears once in a code comment
(`Image.cpp:222`, compiled away) and not at all in the embedded Lua; the acTweaker tests and
`main.mr` name your cars but none of those would ship. Your name appears as the author only
where you choose to put it.

## 6. Robustness on other machines - DONE 2026-11-30 (built and installed, not yet seen in game)

- **The script handover.** GetLuaFile widened each byte to a wchar_t, sign-extending anything
  past ASCII. It turned out NOT to touch car or company names - those come from Automation at run
  time, never through GetLuaFile - and the script holds no non-ASCII at all, so nothing was being
  mangled. Fixed anyway (decoded as UTF-8), test_version.py now fails on any non-ASCII in the
  script, and a too-small buffer or a FileNum other than 0 returns an error instead of Success.
  Checked through ctypes on the built DLL.
- **The driver pose** was the first car folder with one - on this machine the mod
  `2010_fit_rs_honda`, and as easily one of our own exports. Now: this car's own installed pose
  (keeps a pose set with the acTweaker Driver app across re-exports), else ks_mazda_mx5_nd /
  abarth500 / bmw_m3_e30, else the first car this exporter did NOT write. Uses FindAcRoots
  instead of its own copy of the Steam lookup. The report says which of the three it was, and
  says "the Driver box was off" when it was - 26 reports had claimed no AC install was found.
- **The alignment fallback line** now prints the two guard values it was written to show.
- `test_buffers.py` already guards the fixed-buffer crash class that took Automation down in October.

Worth a beta check: an export with an accented car or company name (the names travel through
Automation's Lua and our file writer, which this never touched).

## 8. Git history and CSP - checked 2026-11-30

**Camshaft** were asked by the user and are fine with the release.

**History (93 commits, `main` only, no tags).** Nothing Kunos-derived was ever committed beyond
the silent bank (kept, 2b); every wav was added once and never replaced (CC0 + engine-sim); the
only deleted files are the .bak Lua copies and our own two test kn5s. No email address, token or
key in any file of any commit. Found:

- **Commit author addresses in `main`:** two different ones (84 commits and 7). Both would
  become public with the repo. (Addresses are deliberately not written here: this file ships
  in the public repository.)
- **The first two commits were rewritten earlier** (filter-branch) from a third, private
  address. The originals survive locally in `refs/original/`, and the remote-tracking backup
  shows they WERE pushed to GitHub before the rewrite - GitHub can keep such commits reachable
  by their hash. Turning THIS repo public could expose them; pushing `main` to a NEW repo cannot.

**DECIDED 2026-11-30: a NEW public repository, one commit per release** - see
`tools/make_public_commit.py`. Its first commit is `main`'s tree at 0.2.0 without Camshaft's
SDK README and example plugin (no licence file of its own), authored by the usual git
identity; the private history never reaches it.
- **The Windows user name** sat in hard-coded paths in 9 dev tools. Fixed in the current tree
  (`tools/localpaths.py`); older commits still have it.

**CSP.** Tested only on 0.3.0-preview736 (build 4271). The cars use car scripts
(`[SCRIPT_n]`: suspension, tell-tales, bus doors), a `[SCRIPTABLE_DISPLAY]` for the dash with
DWrite text (both function spellings handled), the extra light sections and rain occlusion. The
SDK's own version notes cover none of the functions used, so no exact minimum can be derived
here. Ask the beta testers which CSP they ran - any public build that worked sets the floor.

## 7. What was left - mostly done by the release

- README: a player README (what you get, requirements, install, exporting, sharing, limitations,
  credits) went up right after the release, as its own commit. Still a first version, to polish.
- Requirements: CSP 0.3.0-preview736 is stated as "tested on"; no minimum found yet (ask the
  testers). Python is no longer one - acTweaker ships as acTweaker.exe.
- Closed beta: done by the user with a few people before the release.
- Open: the full guide (GUIDE-DRAFT.md is the raw material); install notes inside the zip
  (`docs/release/` is still empty, so the zip has none - the README and release notes carry them).

## 9. RELEASED - 0.2.0 on 2026-11-30

- **Repository:** https://github.com/djadania/Auto-AC-Exporter (public). Local remote name
  `public-repo`; built on the local `public` branch.
- **Commits there:** `9e201b3` "acExporter 0.2.0" (tag `v0.2.0`, the zip's code), then `7098d86`
  "README for players". The tag stays on `9e201b3`.
- **Release:** https://github.com/djadania/Auto-AC-Exporter/releases/tag/v0.2.0, "Version 0.2.0",
  marked Latest (not pre-release). Asset `acExporter-0.2.0.zip`, 16,528,419 bytes, SHA-256
  `865afbcd532ca97b1d58e0bfb48be2f76152566f9ccf84cf67ae97ade6a74cff` (quoted in the notes).
  The notes cover requirements, Install.bat as optional, SmartScreen, the manual route via the
  README, and the sharing rule. Bug reports go to GitHub Issues with `geometry_report.txt`.
- **Install route:** Install.bat / install.ps1 kept (the user weighed it: a readable script beats
  an unsigned installer exe), with the manual three-folder copy documented beside it.

**0.2.1 - 2026-12-01.** Public commit `7a1795d`, tag `v0.2.1`. Zip `acExporter-0.2.1.zip`,
16,534,293 bytes, SHA-256 `1ea0d21408e9ddf78010163e4c4f64200db55c3c899ae3c0e92a86661bd306ac`.
Fixes: custom image paint colour, solid front axle (AC's AXLE is rear-only), rebuilt textures
as DXT5 (roughly a quarter of their old size). See STATE.md.

**0.2.2 - 2026-12-01.** Public commit `2c9de33`, tag `v0.2.2`. Zip `acExporter-0.2.2.zip`,
16,555,159 bytes, SHA-256 `837cf035becc0657e0923b6c7594cc54c1224dc240718b146e42e484d7a09f24`.
Fixes: engine sound on public CSP (donor bank copied untouched; old renamed banks replaced on
re-export; events in both spellings), mod-car sound donors, old-fixture (RenderedLiveryMaterial) colours, mirrored
tyre lettering, carbon paint on stamped panels. See STATE.md.

**0.2.3 - 2026-12-02.** Public commit `413a88b`, tag `v0.2.3`. Zip `acExporter-0.2.3.zip`,
16,678,148 bytes, SHA-256 `9af345ac5bd6b694ffc5caba6b26a4dff9399d4c4ba865aa1afe0024f204f309`, with
`acExporter-0.2.3.zip.sha256` attached beside it (acTweaker's updater refuses a release without it).
New: vertex AO for CSP (default on), acTweaker Updates tab; metallic paint from Automation's
metal/roughness; 3D and interior fixtures no longer cut by the body stamp. The first release the
updater can install; 0.2.2 users still update by hand once. See STATE.md.

**Publishing a change between releases** (README, docs):

```
python tools/make_public_commit.py -m "what changed"
git push public-repo public:main
```

**The next release:** fix on `main` -> `python tools/set_version.py 0.2.1` (or 0.3.0) ->
`python tools/make_release.py` (builds, self-tests acTweaker.exe, writes `dist/`) ->
`python tools/make_public_commit.py` (tags the new version) ->
`git push public-repo public:main v0.2.1` -> a GitHub release on that tag with the zip attached.
Never delete or rebuild the `public` branch now that it is pushed, and never move a published tag.
