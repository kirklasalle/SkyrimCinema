# Changelog

All notable changes to **Skyrim Cinema** (`SkyrimCinema.dll` for Skyrim SE/AE `1.7.104.0` / SKSE64 `2.3.1`) are documented in this file.

## [0.4.0] - 2026-12-04

### Added
- **Cinema Dark Studio UI & 6 Live Themes (`director_ui.cpp`, `hotkey_config.h/.cpp`):**
  - Introduced **Cinema Dark Studio** (obsidian slate + subtle Nordic brass/gold accents + semantic green/red/cyan action controls) as Theme `0` (Default), alongside **Original DEV Blue (`1`)** and 4 palettes inspired by the showcase themes: **I. Moth Priest's Codex (`2`)**, **II. Mzulft Oculory (`3`)**, **III. Solitude Projection (`4`)**, and **IV. Sovngarde Sky-Map (`5`)**.
  - Reordered **Record** tab to put **`DIRECTOR'S BLOCKING MODE`** (with unclipped flush-right `Reset Keys`) -> Profile/Mode -> **`Camera Blocking`** at the top, followed by **`Cinematic Shot Library (31 Shots)`**, **`Keyframe Choreography Studio`**, Preflight, and Live Camera Monitor.
  - Added smooth snap-resize (`~680px` compact Record width on **`Hide Takes >>`** and automatic `~1260px` restoration on **`<< Show Takes`** or switching tabs) plus 1-click workflow handoffs (`Edit (NLE) ->`, `Proceed to Export ->`, `<- Back to Edit`).
- **5-Sub-Tab Pro Settings Hub (`Project`, `Workspace & Theme`, `Workflow`, `Hotkeys`, `System & Diagnostics`):**
  - **Project:** Active production metadata (`Project Name`, `Director`, `Scene Slate`, `Notes`) shown live in the top Director header strip, **`New Project (Create Folders)`** folder scaffolder (`Projects/<slug>/{Takes,Exports,Screenshots,Projects}`), unified 4-folder controls (`Takes`, `Exports`, `Screenshots`, `Project File`), Storage Budget gauge, **`Apply Slate -> Lower-Third`**, and a 6-slot **Recent Projects** LRU table with automatic folder switching.
  - **Workspace & Theme:** Premiere/Avid-style **`Save Workspace`**, **`Restore Workspace`**, and **`Reset Default Workspace`** (`[Workspace]` INI geometry), 3 **Quick Layout Presets** (`Dual-Pane Studio 1260x850`, `Compact Record Bar 690x850`, `Pop-Out Dual Monitors`), and **3 Named Workspace Slots** (`[WorkspaceSlot0..2]`: `Director`, `Editor`, `Dual Monitor`).
  - **Workflow (`[Workflow]` INI):** Persisted defaults for `Auto-Queue Recorded Take to Timeline V1`, `Auto-Open Edit (NLE) After Stop`, `Default Hide Game HUD on Rec`, `Auto-Save Project Before Export`, `Default Timeline Snap`, `Default Live WASAPI Audio Monitoring`, `Default Still Clip Duration (1.0–15.0s)`, and `Default Transition Duration (0.10–3.00s)`.
- **Project-Informed Export & Master Audio Finishing (`hotkey_config.h/.cpp`, `video_exporter.cpp`, `director_ui.cpp`):**
  - Added the **`Active Project`** banner in **Export** with `build_project_export_filename()` (`<ProjectName>_<SceneSlate>.mp4` / folder stem), **`Auto-Sync Export Name & Folder from Project`**, **`Sync All from Project (Name + Lower-Third)`**, and `Project Settings ->`.
  - Upgraded `VideoExporter::worker_loop` + `mix_audio_slice()` with single-pass float **`Master Audio Gain (0%–200%)`**, **`Peak Normalize (-1.0 dBFS)`** loudness scanning, and synchronized master fade curves prior to `int16_t` quantization.
- **Phase 4 Keyframe Choreography Studio (`dev_scenario.h/.cpp`, `director_ui.cpp`):**
  - Added in-panel timeline keyframing directly inside **Record**: **`+ Capture Key`**, `Time (s)`, `Easing` (`smoothstep`, `linear`, `ease_in_out`, `whip_snap`, `hold`), `POV Snap`, keyframe table, **`Live Scrub Preview`**, **`Arm on Rec`**, **`Save to Library`** (atomic `custom_*.json`), and **`Edit Keys`** from the Shot Library.
- **Phase 6 Skyrim VR Handheld SimulCam Foundation (`vr_simulcam.h/.cpp`):**
  - Added pure C++20 VR camera math engine (`VrSimulCamController` — SLERP handheld smoothing, Gyro Horizon Leveling, 1–4 VR tripod slots with `export_slot_as_camera_rig()`, left-thumbstick lens/focus pull, left-wrist Director Slate raycast, 90 Hz frame budget checks, and late-bound `openvr_api.dll` probe with zero static OpenVR linkage).

### Fixed
- **Edit (NLE) Media Bin Layout & Selection (`director_ui.cpp`):** Replaced invalid Dear ImGui `-FLT_MIN` `ImVec2` sizes on `NleMediaBin`, `MediaBinTable`, and clip `ImGui::Selectable` rows with `0.0F` full-fill sizing, added dynamically measured action button columns (`+`, `Ren`, `Del`) so labels never truncate to single letters and drag-and-drop (`SC_MEDIA_TAKE`) + selection work across the full clip width, and split the NLE Video Monitor toolbar into 2 crisp rows.

## [0.3.0] - 2026-12-03

### Added
- **Unified 31-Shot Cinematic Shot Library (`profiles/shots/*.json`):**
  - Integrated 31 self-contained cinematic presets across 5 categories (**Scale** EWS→ECU, **Moves** Dolly/Truck/Crane/360° Orbit, **Lens & Optical** Vertigo Contra-Zoom/Rack Focus/Crash Zoom/f1.4 Bokeh, **Player POV & Special**, and **Multi-Cam Coverage**) loaded once at startup into the **Record** tab (`Cinematic Shot Library (31 Shots)`) with 1-click **`Load Shot`**, **`Arm Move on Rec`**, **`Disarm Move`**, and **`Reload`**.
  - Upgraded `scripts/run_dev_scenario.bat` with `--list`, `--shot <#|id>`, `--menu`, and interactive categorized shot selection alongside `--stress-telemetry` and `--check-only`.
- **Player POV (`1st/3rd Free`) & Special Cameras (`camera_operator.h`, `camera_rig_solver.cpp`, `skyrim_scene_bridge.cpp`):**
  - Added 3-mode playable camera selector (`Free 3D`, `3rd Follow`, and **`Player POV (1st/3rd Free)`** — including `#20 Dragon Soul Live`) that preserves Skyrim's native `F` 1st/3rd toggle, scroll-wheel zoom-out, overhead spin, and crane-down motion while recording cleanly.
  - Added **`Hide Game HUD on Rec`** (`RE::UI::ShowMenus`), safe dual-FOV (`worldFOV` + clamped `firstPersonFOV [55°, 95°]`), gaze-cone **Auto-Focus**, **`actor_b_pov`** (NPC Eye-Line POV), **`panorama_360`**, **`whip_pan`**, live **Dutch Angle Roll (`[-45°, +45°]`)**, and **`KeyframeEasing`** (`smoothstep`, `linear`, `ease_in_out`, `whip_snap`, `hold`).
- **Real-Time Live Mid-Take Lens Pulling:**
  - Dynamically pull focal lengths (`8mm–200mm`), Focus Pull, T-stop, and Dutch Roll live while recording (`Shift+Ctrl+Z/F/V + Scroll` or Record tab sliders) — verified at `0` dropped frames across `2,057` frames (`01:27.02` + `4,175,520` WASAPI audio frames) on `#15 360-Deg Hero Orbit`.
- **Lower-Third Broadcast Studio (`video_compositor.h/.cpp`, `director_ui.cpp`):**
  - Added 9-point placement grid, X/Y % nudging, `Start / Duration / Fade` timing window, 2-line headline + subtitle burn-in, scale, box opacity, 4 accent themes, expanded ASCII bitmap glyphs, and live NLE Monitor preview.
- **Precision Resource Governor, Input Recovery & Stress Telemetry (`resource_governor.h/.cpp`, `key_conflicts.h/.cpp`, `scripts/analyze_stress_telemetry.ps1`):**
  - Added 1 Hz DXGI VRAM/Present/Task telemetry logging (`--stress-telemetry [tier_tag]`), hysteresis governance tuned for 4C/4T + 4 GB VRAM hardware (`NORMAL`/`ELEVATED`/`CRITICAL`, Idle-Zero preview release), and `scripts/analyze_stress_telemetry.ps1` automated scorecard generator.
  - Added `ControlSuspensionTracker` state machine, post-release gameplay watchdog, Settings Input Diagnostics + `Reset Keys`, `sccreset` / `scckeys diag|reset`, and global **`Ctrl+Shift+F12`** Emergency Panic Reset.
- **Programmatic DEV Scenario Runner (`dev_scenario.h/.cpp`, `scripts/run_dev_scenario.bat`):**
  - Opt-in JSON scenario arming (`most_recent` autoload, timed camera/lens keyframes, auto timeline queueing, and lower-third configuration) + `DevTest01_ZoomRackFocus` showcase.

### Fixed
- **Custom & Default Export Path Containment (`storage_budget.cpp`):** Fixed `is_reparse_point` under MSVC STL where `symlink_status(nonexistent, ec)` returned `ERROR_FILE_NOT_FOUND` on first-time MP4 exports, preventing false `"Refused export target outside Exports directory"` errors.
- **Batch Preflight Quoting (`launch_and_test_skyrim_cinema.bat`, `scripts/run_dev_scenario.bat`):** Fixed `EnableDelayedExpansion` stripping `!` inside inline PowerShell and fixed delayed-expansion parse issues in telemetry directory creation.

## [0.2.0] - 2026-12-01

### Added
- **Director's Blocking Mode (`Live 3D Cam`, `Shift+F11`):**
  - Unified framed studio card UI (**`DIRECTOR'S BLOCKING MODE (Live 3D Cam)`**) with vivid **`Fly Full-Screen (Esc)`**, **`Exit Blocking`**, **`Enter Blocking Mode (Shift+F11)`**, and **`1st-P / 3rd-P View (F)`** controls.
  - Seamlessly switch between the Director NLE panel and unobstructed full-screen camera flying via `Esc` or `Shift+F8` while Blocking Mode is ON, with a subtle icy-blue/white ambient screen-edge glow (`render_live_cam_edge_glow`) drawn post-capture.
  - Turning Blocking Mode OFF confirms blocked cameras and returns normal Skyrim gameplay controls on `Esc` or `Shift+F8` with standard `Shift+F6` / `Shift+F7` / `Shift+F10` capture controls.
- **35mm Optical Physics & Camera Operator Controls (`camera_operator.h/.cpp`):**
  - Real 35mm full-frame prime lens zoom detents from **`8mm` to `200mm`** (`Shift+Ctrl+Z + Scroll`), depth-of-field **Focus Pull** (`Shift+Ctrl+F + Scroll` + Auto-Focus), and iris **T-Stop** pulls (`Shift+Ctrl+V + Scroll`, `f/1.4`–`f/16`) mapped onto Skyrim ImageSpace DoF/exposure (`Lens FX`).
  - **3rd-Person Set Observer (`F`):** Orbit around the set while viewing real-time 3D wireframe cinema camera bodies, matte boxes, tripods, FOV frustums, and focus planes for all cameras in the active setup.
  - **Camera Lock-Off (`L`) & Tripod World Lock:** Protect individual camera positions/lenses (`[1]`–`[4]`) either actor-relative or locked at fixed world coordinates, with **`Save Rig Setup`** persistence to custom `profiles\*.json`.
- **Streamlined Camera Blocking & Previews:**
  - All built-in camera profiles and `my-dialogue.json` now default cleanly to **2 cameras** (`Camera 1`, `Camera 2`) expandable up to 4 (`+ Add Cam` / `- Remove Cam`), with inline editable **`Camera Label`** names.
  - Clicking any camera row in the Record tab's **Camera Blocking** table immediately previews that camera in the **Live Camera Monitor** below.
  - Resizable Record Live Monitor + collapsible **`Hide Takes >>` / `<< Show Takes`** drawer.
- **Framing Guides & Rotatable Golden Ratio:**
  - Added **Rule of Thirds (`Thirds`)** with intersection power points and **Golden Ratio / Fibonacci Spiral (`Golden` / `Phi`)** alongside **`Safe Guides`** across the Edit (NLE) Video Monitor, Record Live Monitor, Pop-Out Monitor, and Operator Viewfinder.
  - Added an incremental **`Rot 0` / `Rot 90` / `Rot 180` / `Rot 270`** clockwise rotation button on all 4 monitor toolbars to rotate the Golden Spiral across quadrants.
- **Framebuffer & NLE Still Screenshots + Timeline Still Clips:**
  - Added **`Screenshot`** buttons to the **Record Live Monitor**, **Operator Viewfinder**, and **Edit (NLE) Video Monitor** (`VideoPlayer::copy_current_frame()`), writing lossless WIC PNG stills (`screencapture-NNN.png`) to *Settings → Screenshots Folder* and indexing them in Takes & Media Bin with `[IMG]` badges.
  - `[IMG]` stills insert directly onto **Timeline V1** as trimmable **`4.0s`** slate/cutaway clips and render cleanly through `VideoExporter`.
- **Usability, Pickers & Docs:**
  - Added Win32 **`Browse...`** folder pickers for Export Folder, Takes Folder, and Screenshots Folder, and lifted overly restrictive relative path checks on user-selected export folders.
  - Added comprehensive hover tooltips across all Record, Edit (NLE), Export, Settings, Pop-Out, and Viewfinder controls.
  - Added the comprehensive **[Operator-Editor Filmmaking Guide](documents/OPERATOR_EDITOR_GUIDE.md)** and public-repo documentation (`CHANGELOG.md`, `SECURITY.md`, `CONTRIBUTING.md`, `.github/ISSUE_TEMPLATE/`).

### Fixed & Changed
- **Eliminated `Shift+F9` Quickload Trigger & Hardened Keybinding Suspension:** Replaced `Shift+F9` (hardcoded `F9` Quickload in Skyrim's DirectInput `ControlMap`) with **`Shift+F11`**, and enforced `RE::ControlMap::ToggleControls(kSuspendControlMask, false)` + `ignoreKeyboardMouse = true` every game-thread tick while Blocking/Overlay controls are active, cleanly restoring saved controls on release.
- **Portable Dev & Release Scripts:** Updated `launch_and_test_skyrim_cinema.bat` to auto-discover `Skyrim Special Edition` via Steam registry/`libraryfolders.vdf` (while honoring `SKYRIM_DIR`), and updated `scripts/package_release.ps1` to resolve `VCPKG_ROOT` cleanly without hardcoded drive letters.

## [0.1.1] - 2026-11-30

### Added
- Live zero-allocation stereo L/R audio level meter (`AudioPlaybackEngine::compute_stereo_peak_levels`) beside the NLE **Monitor Audio** gain slider with peak dBFS tooltip.
- Automatic `SHA-256` camera profile synchronization inside `launch_and_test_skyrim_cinema.bat`.
- Synchronized Scope B filmmaker NLE shortcut documentation (`A: Cut & Continue`, `[`/`]` & `Ctrl+=`/`-` timeline zoom).

## [0.1.0] - 2026-11-29

### Added
- Initial **Skyrim Cinema (`SkyrimCinema.dll`)** release for Steam Skyrim SE/AE `1.7.104.0` + SKSE64 `2.3.1` + Address Library V5.
- Non-blocking 3-slot DX11 staging-ring H.264 video capture + Windows 10/11 WASAPI Process Loopback `48 kHz` AAC game-audio capture (`Shift+F6` / `Shift+F7` / `Shift+F10`).
- Embedded 3-pane Dear ImGui Micro NLE (Media Bin, GPU Source/Program Video Monitor + Pop-Out, dual V1/A1 Timeline with real waveform peaks, 7 transitions, `.scproj.json` persistence).
- Track B live WASAPI NLE audio monitoring, Track C `.screplay` v2 4-actor 30 Hz capture + multi-camera switcher, Track D creator finishing (Master Fades, lower-third titles, Rendered Exports Manager), and Track E zero-redistributable Direct Steam / Local MO2 release packaging (`scripts/package_release.ps1`).
