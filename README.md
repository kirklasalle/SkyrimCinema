# Skyrim Cinema

This project is the beginning of a Skyrim filmmaking and replay mod. The intended
workflow and development gates are in [ROADMAP.md](ROADMAP.md); see
"Production process: front to back" there for the stage-by-stage filmmaker flow.
Living R&D architecture decisions (SKSE ABI, coordinate conventions, SLERP,
thread ownership, and Phase 1D animation strategy) live in
[RD_ARCHITECTURE_DECISIONS.md](documents/RD_ARCHITECTURE_DECISIONS.md).
Project licensing and dependency attributions are in [LICENSE](LICENSE) and
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## What exists today

The project contains a standalone C++ replay-buffer prototype, a profile
persistence/validation tool, preflight/capture-clock and non-destructive NLE
cores (supporting trims, razor splits, duplicates, speed/gain controls,
transitions, and `.scproj.json` persistence), a J/K/L shuttle transport +
hotkey/INI settings layer, a live Skyrim `ControlMap` assigned-key conflict
engine (`KeyConflictEngine`), a disk storage budget watchdog (`StorageBudget`),
a 28-command non-destructive `scc` console command library (`scchelp`), and an
opt-in SKSE plugin with a DirectX 11 Dear ImGui Director NLE Panel
(`Shift+F8` toggle; `Shift+F6` Start Rec, `Shift+F7` Pause/Resume,
`Shift+F10` Stop Rec).
The buffer stores up to four actors' basic transforms in a bounded, rolling
20-minute timeline and supports timestamped lookup and interpolation. The
SKSE plugin opens the DirectInput-responsive translucent Director NLE overlay
(`Record`, `Edit (NLE)` with Media Bin drag-and-drop, sizable/pop-out GPU
Video Monitor decoding real H.264 `.mp4` frames with live transition
compositing, and graphical V1/A1 Timeline, `Export` rendering real H.264 `.mp4`
and lossless `.png` sequences via Windows Media Foundation/WIC, `Settings` Key
Conflict Studio) plus real DX11 swapchain-to-MP4 capture (`Shift+F6`/`F7`/`F10`),
game-only WASAPI Process Loopback audio capture & 48 kHz AAC muxing, real
extracted `A1` waveform peaks + transition-faded audio mixing on export,
non-clobbering export auto-numbering (`Name (1).mp4`), clean `WM_CLOSE`/`WM_DESTROY`
worker shutdown before DLL unload, gameplay HUD status/storage alerts (`[REC]`,
`[PAUSED]`, `[LOW STORAGE]`, `[STORAGE FULL]`), multi-take management
(`.mp4`/`.sctake.json`), and J/K/L transport; live Phase 1C Skyrim actor
skeleton sampling remains pending.

The [roadmap](ROADMAP.md) now specifies a rebindable hotkey and reusable
Director's Slate item with shared preflight, a default timed 20-minute take
(optional rolling mode), persistent scene camera arrays, and six built-in
camera profiles with custom editing/import/export. Profile JSON files and their
command-line editor workflow now exist; in-game activation, rig rendering,
scene-array persistence, and the profile UI do not. It also explains why
storing numerical state as text is easier than faithfully acquiring and
replaying all of Skyrim's state.

Capture and timeline tests use synthetic data; profile tests also exercise
actual temporary-file persistence. Passing them does not establish Skyrim engine
compatibility or real-time performance. No game files are modified by this
project's build or tests.

## Build and test on Windows

Open an x64 Visual Studio developer command prompt with CMake and Ninja
available. Build and test the standalone buffer without third-party
dependencies:

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

To build the SKSE bootstrap for the verified Steam runtime **1.7.104**, use
x64 Visual Studio Build Tools, CMake, and the existing vcpkg installation.
Set `VCPKG_ROOT` to your vcpkg folder first:

```powershell
$env:VCPKG_ROOT = "D:\vcpkg"
cmake -S . -B build\skse -G Ninja `
  -DCMAKE_BUILD_TYPE=Debug `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT\scripts\buildsystems\vcpkg.cmake" `
  -DVCPKG_TARGET_TRIPLET=x64-windows-static `
  -DBUILD_SKSE_PLUGIN=ON
cmake --build build\skse --config Debug
```

vcpkg installs the pinned manifest dependencies (with `spdlog >= 1.15.2` to
remediate `CVE-2025-6140`), and CMake fetches the 1.7-compatible CommonLib
source at a pinned commit. [CMakePresets.json](CMakePresets.json) provides
reproducible presets (`standalone-debug`, `standalone-release`, `skse-debug`,
`skse-release`) with consistent static CRT (`/MT`/`/MTd`) across all targets.
The resulting DLL is staged under `build\skse\test-profile\Data\SKSE\Plugins`
and its PDB symbols separately under `build\skse\test-profile\symbols`. This
staging directory is **not** the Skyrim installation and is not automatically
installed to the game. The DLL accepts only runtime 1.7.104, validates the
Address Library V5 header relative to the executable before `SKSE::Init`,
and wraps all plugin entry points against uncaught exceptions. To check the
bootstrap, add only the staged DLL to the `SKSE\Plugins` directory of an
isolated mod-manager profile, launch Skyrim through SKSE, and check the active
profile's SKSE log for a `SkyrimCinema 0.1.0.0 loaded` message. Do not copy
the DLL into the everyday game installation for this test. The plugin has not
yet been loaded in-game, and actor recording is not implemented.

> **Artifact Warning:** Never commit, archive, or redistribute `out\bootstrap-test\`;
> it holds 13.56 GB of copied proprietary game files and local machine manifests.

## Isolated bootstrap test: prepared, launch blocked

On 2026-11-11, a separate local test installation was prepared under
`out\bootstrap-test` because the ordinary game has manually installed SKSE
plugins. A mod-manager profile alone would not exclude those physical files.

- `game`: 33 copied runtime/base-game files, 13.56 GB, hash-matched to the
  supplied installation. These are actual copies, not hardlinks or junctions.
  No loose mods, other SKSE plugins, Creation Club content, or ordinary saves
  were copied. The installed base assets were not verified against Steam.
- `manager`: portable [Mod Organizer 2.5.2](https://github.com/ModOrganizer2/modorganizer/releases/tag/v2.5.2),
  configured to manage that copy, not the Steam game directory.
- `manager\profiles\Cinema Bootstrap`: profile-local INIs and an empty
  `saves` folder, with 1280x720 windowed settings.
- Enabled mods: `Skyrim Cinema Bootstrap` and `Address Library 1.7.104`.
  The bootstrap is the rebuilt Release DLL; no recording hooks are installed.
- `protected-files-before.json`: SHA-256 baseline for the original game,
  ordinary saves/INIs, and existing plugin/load-order lists.
- `game-copy-manifest.json`: copied-file hashes. `verification-result.json`
  records the subsequent protection check and whether isolation was verified.

After the attempts, all 502 protected files retained their original hashes
and file membership, and all 33 copied game files remained byte-identical.
Both Release core tests passed. The native probe's missing-argument,
relative-path, and unvirtualized-execution rejection checks also passed.

The manager recognizes the copied game and Steam variant. However, its hooked
launch returned **Windows error 5 (`ERROR_ACCESS_DENIED`)** for both a PowerShell
probe and the native `cinema_isolation_probe`. Steam was also not running.
Follow-up diagnostics identified a process-job restriction in the tool session:
`IsProcessInJob` returned true, and `QueryInformationJobObject` reported
`LimitFlags=0x00002000` with neither `BREAKAWAY_OK` nor `SILENT_BREAKAWAY_OK`.
MO2 2.5.2's
[process launcher](https://github.com/ModOrganizer2/modorganizer/blob/v2.5.2/src/spawn.cpp)
explicitly uses `CREATE_BREAKAWAY_FROM_JOB`. This explains error 5 when MO2
launches a child from this session; it does not prove that a desktop launch
will pass all other checks. No elevation, ACL changes, antivirus exclusions,
job-limit changes, or other security changes were attempted.
All test-manager processes were closed. Skyrim was not launched, no disposable
save was created, and virtual INI/save isolation has **not** passed.

The native probe is built with `BUILD_SKSE_PLUGIN=ON`. It verifies that
`usvfs_x64.dll` is loaded, checks redirected INI settings, visible SKSE
plugins, and the matching Address Library before writing a uniquely identified
marker through the virtual save path (cleaning up the marker if report writing
fails). It rejects execution outside MO2 without writing a marker or success
report. This probes isolation, not Skyrim compatibility, rendering, or
animation fidelity.

To resume from an interactive Windows desktop:

1. Manually open `out\bootstrap-test\manager\ModOrganizer.exe` from Windows
   File Explorer, not from this assistant's terminal or a process it launches.
   The assistant cannot complete the MO2 launch from its restricted process job.
   Confirm the
   `Cinema Bootstrap` profile has local INIs and local saves enabled and the
   managed game path ends in `out\bootstrap-test\game`.
2. Run
   **Verify Cinema Isolation** from the manager. For this diagnostic only,
   MO2's Steam prompt may be declined using **Continue without starting Steam**.
   The probe does not run Skyrim. A completed report must not already exist;
   archive any previous report/marker before a repeat.
   If a desktop launch still returns error 5, stop and retain the new MO2 log;
   do not disable security protections or change permissions to force it.
3. Outside MO2, compare `token=` in `out\bootstrap-test\probe-result.txt`
   with the contents of
   `manager\profiles\Cinema Bootstrap\saves\SkyrimCinema-isolation-probe.txt`.
   They must match, and no marker may exist in the ordinary Documents save
   folder or its `__MO_Saves` / `__MOProfileSave__` sibling folders. Confirm the
   virtual DLL's source in MO2 is the test mod and its hash matches the staged
   Release DLL. Do not launch the game if any isolation check fails.
4. With Steam already running and signed in, choose **SKSE Cinema Bootstrap**.
   Verify the running executable is the test copy. Reach the main menu, start
   a new disposable game, save only to the local profile, and quit through the
   game menu. Do not use an ordinary save or allow a fallback to the Steam copy.
5. Check `Documents\My Games\Skyrim Special Edition\SKSE\SkyrimCinema.log`
   for this run's process ID, `loaded on Skyrim runtime 1.7.104.0`, and
   `Lifecycle: game data loaded.` Correlate with the SKSE log, the profile-local
   save, and a normal observed exit. Lifecycle messages alone do not prove
   clean shutdown or successful save loading. Archive logs before another run,
   because the plugin log is truncated on startup.
6. Recheck the protected-file baseline. Only after these checks pass should
   development move to the 60-second one-actor capture/replay spike.

MO2's local-save feature may create an empty `__MO_Saves` placeholder beside
the ordinary saves. SKSE logs use the normal Documents location and can be
updated by a real game launch; they are not profile-local. Local profiles
are not an OS sandbox, so the outside-process checks remain required.

## Live Desktop Launch Helper

[launch_and_test_skyrim_cinema.bat](launch_and_test_skyrim_cinema.bat) runs
local preflight checks (Skyrim `1.7.104.0`, SKSE `2.3.1`, Address Library V5
header validation, DLL SHA-256 sync, unit tests, and profile JSON validation),
launches Skyrim via `skse64_loader.exe`, and verifies `SkyrimCinema.log` and
`skse64.log` after exit. Pass `--check-only` to run preflight without
launching the game.

## Camera profile tools

Enable `BUILD_DIRECTOR_TOOLS` in a Windows vcpkg build to build the profile
library, `cinema_profiles.exe`, and director tests. This is independent of the
game; it does not install or activate cameras.

```powershell
cmake -S . -B build\skse-release -G Ninja `
  -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT\scripts\buildsystems\vcpkg.cmake" `
  -DVCPKG_TARGET_TRIPLET=x64-windows-static `
  -DBUILD_SKSE_PLUGIN=ON -DBUILD_DIRECTOR_TOOLS=ON
cmake --build build\skse-release
ctest --test-dir build\skse-release --output-on-failure
```

The [profiles](profiles) directory contains six built-in JSON templates and
[my-dialogue.json](profiles/my-dialogue.json), a custom example you can edit.
Built-ins are immutable templates: copy one with a new ID/name, then edit the
custom file in a text editor and validate it before applying it in future game
integration.

```powershell
.\build\skse-release\cinema_profiles.exe list
.\build\skse-release\cinema_profiles.exe copy `
  .\profiles\dialogue.json my-scene "My scene" .\profiles\my-scene.json
.\build\skse-release\cinema_profiles.exe validate .\profiles\my-scene.json
```

To export fresh built-ins to a new directory:

```powershell
.\build\skse-release\cinema_profiles.exe export-builtins .\out\profile-templates
```

Export/copy uses `SaveMode::create_new` (atomic rename without
`MOVEFILE_REPLACE_EXISTING`) and refuses to overwrite existing files, rolling
back partial multi-file exports on error. The persistence library validates
before writing and replaces a single file through a `BCryptGenRandom`-suffixed
temporary file, flushed write loop, and Windows rename; failed writes report
errors. This is not a multi-file transaction or a guarantee against every
power-loss/filesystem failure.

Schema version 1 uses right-handed Z-up Skyrim game-unit offsets (`+X` right,
`+Y` forward, `+Z` up; bounded to `[-1000000, 1000000]`) and rotation values
in degrees (`[pitch_x, roll_y, yaw_z]` matching `NiMatrix3::SetEulerAnglesXYZ`,
bounded to `[-360, 360]`). Editable fields are profile name/notes (validated
UTF-8 without unsafe control characters), rig role, anchor (`scene_origin`,
`player`, `actor_a`, `actor_b`), offset, rotation, horizontal FOV (1-179
degrees), and motion (`fixed`, `follow`, `dolly`, `orbit`). Each profile has
two through four distinct rig IDs. A file is limited to 1 MiB; unknown/duplicate
fields, invalid types, nonfinite/out-of-range transforms, unsafe control bytes,
and incompatible schemas are rejected.

Offsets are initial framing suggestions, not final cinematic positions or
physical lens calibrations. Scene-origin/actor anchor resolution, orientation
application, preview, paths, focus/DoF, and save-specific array placement still
require the camera adapter/UI. Editing a template does not change a running
game. No actor pointers or save-specific IDs are stored in these templates.

## Preflight and clock foundation

The standalone preflight function reports missing prerequisites (and populates
separate `warnings`, `estimated_storage_bytes`, and `recording_scope` metadata),
including an unverified capture adapter, unresolved anchors, actor-anchor
cardinality mismatches, unsupported motion, unavailable storage, invalid actor
selection, or another active operation. `PreflightReport` can only be marked
ready by `run_preflight()` and is single-use consumed by `CaptureClock::start()`.
Its conditions are supplied by the caller; it does not inspect Skyrim or disk
budgets itself. The future hotkey and Slate must both use this shared path with
real evidence.

The clock starts at zero only after a verified, unconsumed report, excludes
caller-supplied paused time, stops timed capture at 1,200 active seconds, and
exposes explicit `pending_finalization`, `interrupted_partial`, and
`failed_finalization` states. Rolling mode continues. Tests cover these rules,
but the clock is not yet connected to sampled frames or take-file writes. There
is no usable recording hotkey or inventory item in the current DLL.

## Minimal NLE foundation and planned interface

The standalone `EditSequence` core supports one 1x cut-only track: append
excerpts, trim source In/Out, reorder/remove occurrences, compute sequence
duration, and map sequence time back to a take and camera reference. Cuts use
exclusive Out boundaries, preserve source data, and reject invalid edits or
duration overflow. Tests exercise repeated references to one source take.
Source duration/identity is caller-supplied; the future media bin must resolve
and validate actual compatible take files.

This is not an in-game NLE yet. The [minimum NLE specification](ROADMAP.md)
defines the basic clip bin, preview, timeline, transport, project save/load,
and export panel. The roadmap also includes the suggested Record/Edit/Export
screens, shared camera drawer, contextual key bindings, input ownership, and
accessibility rules. These are design proposals, not available game controls.
Timeline project persistence, undo/redo, game preview/input
integration, actual compression, and movie export are not implemented. State
storage will use a lossless seekable format; rendered video/audio uses its
own encoder presets. No codec or compression ratio is claimed by the current
core.

## Prototype behavior

- Timestamps are non-negative microseconds supplied by the caller. The future
  Skyrim adapter must supply a monotonic timeline and choose when to pause it.
- Frames can contain zero through four distinct, nonzero take-scoped actor IDs.
  Their position, orientation, location ID, and discontinuity marker are
  recorded. Orientations are validated and normalized.
- Samples must be at least 33,333 microseconds apart. Invalid or too-frequent
  samples return an explicit status and do not change the timeline.
- The window retains the most recent 1,200 seconds, plus at most one older
  sample needed to interpolate its boundary. Lookup before the window fails.
- A request inside a capture gap over 100 milliseconds reports a gap. Between
  adjacent frames, actor appearances and disappearances are step changes;
  location changes and marked discontinuities are not interpolated. Rotational
  interpolation uses spherical linear interpolation (SLERP) for angles above a
  small-angle NLERP threshold, and interpolated frames clear
  `discontinuity_before`.
- A lookup returns an explicit status and only contains a frame on success;
  errors never substitute an empty-looking scene.
- `ReplayBuffer` is not thread-safe; a bounded lock-free `SpscQueue` is
  provided for the future game-thread-to-worker handoff. The core itself does
  not read or write Skyrim objects.
