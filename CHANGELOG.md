# Changelog

All notable changes to **Skyrim Cinema** (`SkyrimCinema.dll` for Skyrim SE/AE `1.7.104.0` / SKSE64 `2.3.1`) are documented in this file.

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
