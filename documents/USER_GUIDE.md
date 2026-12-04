# Skyrim Cinema — User Guide

<p align="center">
  <img src="assets/workflow-guide-banner.jpg" alt="Skyrim Cinema 4-Step Studio Workflow: Configure, Record, Edit (NLE), Export" width="100%" />
</p>

Welcome to **Skyrim Cinema** — an in-game DX11 Director Studio and Non-Linear Editor (NLE) running inside **The Elder Scrolls V: Skyrim Special Edition (`1.7.104.0`)** via **SKSE64 (`2.3.1`)**. Record synchronized `1080p` H.264 video and `48 kHz` stereo WASAPI game audio, cut and sequence takes on a resizable non-destructive timeline with live audio monitoring, and export finished MP4 movies directly inside the game.

---

## Table of Contents

1. [System Requirements & Installation](#1-system-requirements--installation)
2. [In-Game Controls & Default Hotkeys](#2-in-game-controls--default-hotkeys)
3. [Quickstart & Complete End-to-End Tutorials](#3-quickstart--complete-end-to-end-tutorials)
   - [Quickstart Cheat Sheet — Simple Shot to Export](#quickstart-cheat-sheet--simple-shot-to-export)
   - [Complete End-to-End Tutorial — Your First Short Film](#complete-end-to-end-tutorial--your-first-short-film)
4. [Tab-by-Tab Interface Reference](#4-tab-by-tab-interface-reference)
5. [Window Layout, Pop-Out Monitor & Status Overlays](#5-window-layout-pop-out-monitor--status-overlays)
6. [Media Bin File Management](#6-media-bin-file-management)
7. [Exporting Finished Movies](#7-exporting-finished-movies)
8. [Showcase Gallery (Real Captures)](#8-showcase-gallery-real-captures)
9. [Output Locations & Troubleshooting](#9-output-locations--troubleshooting)

---

## 1. System Requirements & Installation

- **Game:** The Elder Scrolls V: Skyrim Special Edition (`1.7.104.0`, Steam / DirectX 11).
- **Required Runtime Dependencies:**
  - **SKSE64** built for `1.7.104.0` (`skse64_loader.exe`, `skse64_1_7_104.dll`).
  - **Address Library for SKSE Plugins (V5)** (`versionlib-1-7-104-0.bin`).
- **OS & Media Stack:** Windows 10 / Windows 11 (x64) with built-in **Windows Media Foundation** (H.264/AAC) and **WASAPI Process Loopback + Render Audio**.

### Proven on Legacy Hardware — You Don't Need a High-End Rig

Skyrim Cinema was built, tuned, and verified live on **Kirk LaSalle's 2014-era desktop** so everyday creators with modest or legacy PCs can shoot and cut cleanly inside Skyrim without stuttering or external capture suites:

| Component | Verified Reference Hardware |
| --- | --- |
| **Operating System** | Windows 10 Pro 64-bit |
| **Processor** | Intel Core i5-4460 @ 3.20 GHz (Haswell, 22nm, 4 cores / 4 threads) |
| **Memory** | 32.0 GB Dual-Channel DDR3 @ 780 MHz (`11-11-11-28`) · LENOVO Motherboard |
| **Graphics / Monitor** | NVIDIA GeForce GTX 1050 Ti (`4,095 MB` VRAM, ASUStek) · HP Z24x (`1920×1200 @ 59 Hz`) |
| **Storage** | Samsung SSD 850 EVO 250 GB, 860 EVO 500 GB, 870 EVO 250 GB (SATA SSD) & Voyager S3 USB SATA SSD |
| **Audio** | Realtek High Definition Audio |

- **Why It Runs Fast on 4 Cores & 4 GB VRAM:** Capture runs directly off Skyrim's GPU backbuffer via a tiny 3-slot staging ring (~`24 MB`) straight into inbox Windows Media Foundation H.264 + AAC—achieving **0 dropped frames across 1,938 `1080p30` frames and 3,815,520 WASAPI audio frames** in live testing!
- **Proven Concurrent Background Export + Live Playback:** On this exact 4C/4T + 4 GB VRAM rig inside live Skyrim SE, **Skyrim Cinema** simultaneously streams a `960×540` Pop-Out multi-cam monitor at `[FWD 1x]` with live `48 kHz` WASAPI `Monitor Audio` (`Vol 100%`) **while** background-encoding a **`03:10.87` (`5,726`-frame, ~`367.9 MiB`) `1080p @ 30fps` + AAC** export (`SkyrimCinemaExport_Long_test.mp4`).
- **Best Workflow for Legacy Systems:** Treat Skyrim Cinema as a **quick, short-take studio** (`15s–120s` takes at `720p`, `1080p @ 30fps`, or native `1920×1200 (16:10)`), assemble cuts via `[1]–[4]` + `A: Cut & Continue`, add Master Fades or a Lower-Third Title, and export cleanly in seconds.

### Option A — Direct Steam Installation

1. Download **`SkyrimCinema-v0.2.0-ae1.7.104.zip`** from [GitHub Releases](https://github.com/kirklasalle/SkyrimCinema/releases) (or run `scripts\package_release.ps1` to generate `out\releases\SkyrimCinema-v0.2.0-ae1.7.104.zip` + `SHA256SUMS.txt`).
2. Extract the archive's `Data\` folder directly into your Skyrim directory (containing `SkyrimCinema.dll` and built-in `profiles\*.json`):
   ```text
   <Skyrim Special Edition>\Data\SKSE\Plugins\SkyrimCinema.dll
   <Skyrim Special Edition>\Data\SKSE\Plugins\SkyrimCinema\profiles\*.json
   ```
3. Launch Skyrim via `skse64_loader.exe` (with Steam running) and confirm the top-left badge: `Skyrim Cinema Ready | Panel: Shift+F8 | Blocking: Shift+F11 | Rec: Shift+F6`.
4. Load into a save (or reach the Main Menu) and press **`Shift+F8`** to open the **Director NLE** overlay (or **`Shift+F11`** to jump straight into **Director's Blocking Mode**).

### Option B — Local Mod Organizer 2 (MO2) Manual Archive Installation

1. In Mod Organizer 2, choose **Install a new mod from an archive...** and select **`SkyrimCinema-v0.2.0-ae1.7.104.zip`** (or extract `Data\SKSE\Plugins\*` directly under `mods\Skyrim Cinema\SKSE\Plugins\`). No Nexus Mods or FOMOD installer is needed.
2. Enable **Skyrim Cinema** in MO2's left pane alongside **Address Library V5**.
3. Run **SKSE** from MO2's executable dropdown.

---

## 2. In-Game Controls & Default Hotkeys

All primary studio hotkeys can be customized in the **Settings** tab (with real-time **Skyrim `ControlMap` conflict checking** against 56 built-in game bindings).

| Action | Default Binding | Notes |
| --- | --- | --- |
| **Open / Close Director NLE Panel** | `Shift+F8` | Opens/closes Director NLE (`Esc` works identically). If **Director's Blocking Mode** is ON, hides/shows panel for unobstructed camera flying; when OFF, returns full control to Skyrim |
| **Toggle Director's Blocking Mode** | `Shift+F11` | Master toggle for **Director's Blocking Mode (Live 3D Cam)** (avoids `F9` Quickload); suspends Skyrim `ControlMap` inputs while blocking/flying |
| **Blocking Camera Fly & Aim** | `WASD` + `Space`/`C`, `RMB Drag` / `Arrows` | Move camera during Blocking Mode (`Ctrl` = fine slow trim, `Alt` = fast sweep) |
| **1st-P / 3rd-P Set Observer & Lock** | `F` / `L` / `1`–`4` | Toggle Viewfinder 1st-P vs. 3rd-P 3D camera props (`F`), Lock Off (`L`), or select camera slot `1–4` |
| **35mm Lens Zoom / Focus / T-Stop** | `Shift+Ctrl+Z/F/V` + `Scroll` | Adjust prime focal length (`8mm–200mm`), Focus Pull (`Z/F`), or Iris T-Stop (`f/1.4–f/16`) during Blocking Mode **and live in real time while recording** without interrupting the take |
| **Start Recording Take** | `Shift+F6` | Starts synchronized `1080p` H.264 + `48 kHz` WASAPI audio capture |
| **Pause / Resume Recording** | `Shift+F7` | Pauses/resumes active take clock without finalizing file |
| **Stop & Save Recording** | `Shift+F10` | Finalizes MP4/AAC + companion take manifest into Media Bin |
| **Emergency Panic Reset** | `Ctrl+Shift+F12` | Unconditionally closes overlay/Blocking Mode, exits FreeCam, clears `ControlMap::ignoreKeyboardMouse`, and restores all gameplay controls |
| **NLE Shuttle Backward (`J`)** | `J` | Reverse shuttle (`1x` / `2x` / `4x`) |
| **NLE Pause (`K`)** | `K` | Immediate pause + instant silence on live WASAPI monitor |
| **NLE Shuttle Forward (`L`)** | `L` | Forward shuttle (`1x` / `2x` / `4x`); `1x` plays live WASAPI monitor audio |
| **Play / Pause Toggle** | `Space` | Toggles steady `1x` forward playback (video + live WASAPI audio) |
| **Mark Source In / Out** | `I` / `O` | Sets trim in/out points in Source Monitor before appending |
| **Split Clip at Playhead** | `C` | Splits selected `V1 VID` clip non-destructively in Program Timeline |

> [!TIP]
> New to multi-camera blocking or cinema lens nomenclature? See the companion **[Operator-Editor Filmmaking Guide](./OPERATOR_EDITOR_GUIDE.md)** for a complete glossary (`8mm–200mm` primes, T-stops, focus pulls, Lock-Off, and composition rules). Every interactive control inside Director NLE also includes detailed hover tooltips!

> [!TIP]
> You can type freely into **every** text input box inside the overlay (custom take names, filter search, profile names, project filenames, export paths) — the Win32 `ToUnicode` hook routes full keyboard input directly to Dear ImGui while blocking Skyrim camera/movement input.

### Filmmaker's Reference — Scope B In-Panel NLE Shortcuts (Zero Gameplay Conflict)

Inside **Settings**, **Scope B** gives filmmakers single-key and modified editing shortcuts active only while the NLE panel is open (including `A: Cut & Continue` and `[ / ] | Ctrl+=/-` timeline zoom), beneath live-audited `CLEAN` Scope A global hotkeys:

<p align="center">
  <img src="screenshots/SkyrimCinema_Settings_ScopeB_Filmmaker_Shortcuts.jpg" alt="For Filmmakers — Scope B In-Panel NLE Shortcuts highlighted inside Settings tab" width="90%" />
</p>

---

## 3. Quickstart & Complete End-to-End Tutorials

### Quickstart Cheat Sheet — Simple Shot to Export

| Step | Action | Exact Controls | Result |
|---|---|---|---|
| **1. Open Studio** | Launch Skyrim via `skse64_loader.exe`, load a save, press **`Shift+F8`** | `Shift+F8` | Opens Director NLE on the **Record** tab |
| **2. Block Camera** | Pick a profile (`Dialogue coverage`), click **`[1]`**, or check **`DIRECTOR'S BLOCKING MODE`** (`Shift+F11`) → **`Esc`** to fly (`WASD+Space/C` + `RMB`) → **`L`** to lock → **`Exit Blocking`** + **`Esc`** | `Shift+F11` · `Esc` · `WASD` · `L` | Frames & locks your shot, then restores gameplay |
| **3. Capture Take** | Press **`Shift+F6`** to start, walk/act for `15s–45s`, press **`Shift+F10`** to stop | `Shift+F6` · `Shift+F7` · `Shift+F10` | Saves `take-0001.mp4` (`1080p30 + 48 kHz AAC`) + `.screplay` v2 |
| **4. Drop & Trim** | Press **`Shift+F8`** → **Edit (NLE)** → click **`+`** next to `take-0001` → press **`Space`** / **`J/K/L`** → mark `I`/`O` or split with **`C`** | `Space` · `J/K/L` · `I/O` · `C` · `A` | Places & trims clip onto Timeline **V1 VID / A1 AUD** |
| **5. Finish & Export** | Switch to **Export** → set `1.0s` fades / lower-third title (optional) → click **`Render Final MP4 / PNG Video`** | `Render Final MP4 / PNG Video` | Encodes final `.mp4` cleanly in background |
| **6. Play Back** | Click **`Play`** beside your file in **Rendered Exports** | `Play` | Opens finished MP4 in your media player |

---

### Complete End-to-End Tutorial — Your First Short Film

Follow this full start-to-finish walkthrough on any outdoor town road (e.g., Riverwood bridge) to exercise **every major `v0.2.0` feature** cleanly:

#### Stage A — Prep Folders & Conflict Check (`Settings` Tab)
1. Press **`Shift+F8`** to open Director NLE and click **Settings**.
2. Confirm all 4 **Scope A** global hotkeys read **`CLEAN`** (`Shift+F8` Panel, `Shift+F6` Rec Start, `Shift+F7` Pause, `Shift+F10` Stop; `Shift+F11` is reserved for Blocking Mode).
3. Click **`Browse...`** beside **Takes Folder**, **Screenshots Folder**, or **Panel Opacity** if you want custom storage paths, then click **`Save All Settings`**.

#### Stage B — Two-Camera Blocking, Optics & Lock-Off (`Record` Tab + Blocking Mode)
1. Switch to **Record**. Choose **`Dialogue coverage`** (2 default cameras: `[1] Camera 1` and `[2] Camera 2`).
2. Select **`[1]`**, type `Riverwood Master` into **Camera Label**, and click the **`DIRECTOR'S BLOCKING MODE (Live 3D Cam)`** card (or press **`Shift+F11`**). Screen edges illuminate with a soft **icy-blue/white glow**, confirming gameplay controls are suspended.
3. Press **`Esc`** (or **`Fly Full-Screen`**) to hide the panel unobstructed, then press **`F`** to enter **3rd-Person Set Observer**:
   - You see `[1] riverwood-master` as an amber 3D wireframe camera with cyan FOV frustum and magenta focal plane beside `[2] camera-2`.
   - Fly cleanly with **`WASD` + `Space`/`C`** (`Ctrl` slow precision, `Alt` fast move) and **`RMB Drag`** to stage a wide establishing framing.
   - Hold **`Shift+Ctrl+Z` + Scroll** to set a **`24mm` Wide** lens, hold **`Shift+Ctrl+V` + Scroll** to dial **`f/5.6`** crisp deep focus, toggle **`Thirds`** or **`Golden` + `Rot 0/90/180/270`** inside the Viewfinder to align horizons, and press **`L`** (`Lock Off`) to protect Camera 1.
4. Press **`2`** to switch to `[2] Camera 2`: move in closer (`Shift+Ctrl+Z + Scroll` to **`50mm`** or **`85mm`** portrait), open aperture to **`f/2.0`** (`Shift+Ctrl+V + Scroll`) and pull focus onto your hero (`Shift+Ctrl+F + Scroll`), then press **`L`** to **Lock Off** (or enable **`Tripod`** for fixed world placement).
5. Press **`Esc`** (or **`Shift+F8`**) to reopen Director NLE, type `riverwood-walk` into **Custom setup name**, and click **`Save Rig Setup`**.

#### Stage C — Capture a Title Slate Still + Live Video Take
1. Click **`Hide Takes >>`** if you want extra screen space, click **`[1]`** to confirm its framing in the **Live Camera Monitor** (`Safe` / `Thirds` / `Golden` + `Rot 0`), and click **`Screenshot`** — a HUD-free `1920x1080` PNG (`screencapture-000.png`) is saved and added as `[IMG]` in Takes.
2. Click **`Exit Blocking`** inside the blue studio card (or uncheck **`DIRECTOR'S BLOCKING MODE`**) to confirm placements, then press **`Esc`** to return full control to Skyrim.
3. Press **`Shift+F6`** to start recording: walk steadily along the road for `25–30 seconds` (optionally press **`Shift+F7`** to test Pause/Resume), then press **`Shift+F10`** to finalize your `1080p30 + 48 kHz AAC` take + `.screplay` v2 telemetry.

#### Stage D — Multi-Camera Cutting, Audio Mixing & Stills (`Edit (NLE)` Tab)
1. Press **`Shift+F8`** and click **Edit (NLE)**. Click **`+`** next to your `[IMG]` `screencapture-000` still to drop a trimmable **`4.0s`** opening title slate onto Timeline **V1** (drag its right edge in to `2.5s` and add **`Fade Black`** Start FX).
2. Double-click or click **`Src`** on your recorded `take-0001` in **Media Bin**, toggle **`Monitor Audio`** ON (`Vol 100%`), and press **`Space`** (or **`L`** / **`J`** / **`K`**) to hear `48 kHz` game audio lock in step with the stereo L/R peak meter.
3. Test framing overlays in the NLE Video Monitor (`Safe Guides`, `Thirds`, `Golden` + `Rot 90`), click **`Screenshot`** on a hero beat to grab an NLE monitor still, and cut multiple camera angles onto the timeline:
   - Click **`[1] riverwood-master`**, play `5 seconds`, click **`A: Cut & Continue`** (`A`).
   - Switch to **`[2] camera-2`**, play `6 seconds`, click **`A: Cut & Continue`** (and optionally click **`Shoot 3D`** on a clip to record a true 3D re-shot B-cam `.mp4` angle using `.screplay` v2!).
4. Switch the monitor to **Program (Timeline)**, select clip 2, click **`C`** to razor-split an extra beat, pick **`Cross Dissolve`** on **Start FX**, zoom the timeline with **`Ctrl + MouseWheel`**, and press **`Ctrl+S`** to save `.scproj.json`.

#### Stage E — Quick Finishing & Final Export (`Export` Tab)
1. Click **Export**, keep **`MP4 (H.264)`**, `Balanced (16 Mbps)`, **`1920 x 1080`** (or `1280x720` / `1920x1200`), `30 fps`, and **`Include Game Audio (AAC 48 kHz)`**.
2. Set **Master Fade In** = `1.00s` and **Master Fade Out** = `1.50s`, enter `"Riverwood Evening Patrol"` in **Title / Lower-Third** (`3.5s`, `Bottom-Left`), verify your **Output Folder** (or pick one with **`Browse...`**), and click **`Render Final MP4 / PNG Video`**.
3. Wait for **`Export complete`**, then click **`Play`** right inside **Rendered Exports** to watch your finished short film!

### Visual Telemetry & Notification Reference

<p align="center">
  <img src="screenshots/SkyrimCinema_In-Game_notifications_02.png" alt="In-game compact REC status pill" width="48%" />
  &nbsp;
  <img src="screenshots/SkyrimCinema_In-Game_notifications_03.png" alt="In-game REC SAVED toast notification" width="48%" />
</p>

### Step 3 — Edit & Cut Multi-Camera Views (`Edit (NLE)` Tab)
1. Switch to **Edit (NLE)** and browse takes or `[IMG]` PNG stills in the **Media Bin** (`[IMG]` stills land on Timeline `V1` as trimmable **`4.0s`** slate/cutaway clips).
2. Click **`+`** next to a take/still to append it to **V1 VID / A1 AUD**, or load it into the **Source Monitor**.
3. **Use the Video Monitor Camera Views bar (`[1]`–`[4]` or keys `1`–`4`):**
   - Play a few seconds, then click **`A: Cut & Continue`** (`A`): it appends `[In .. Playhead]` on that camera to Timeline `V1` and automatically advances `In` to where your cut ended.
   - Click the next camera (`[2]`), continue playing/cutting, and repeat until your scene is assembled cleanly across angles!
   - In **Program (Timeline)** mode, enable **`Live Cut`** to split and switch cameras dynamically at the playhead by clicking any camera button.
   - Need real 3D geometry for an alternate angle (not just virtual FOV crop framing)? Click **`Shoot 3D`** on that camera to record a `<take>__<cam>.mp4` angle pass using Skyrim's `FreeCameraState` + `.screplay` v2 actor replay, or click **`Link...`** to bind any recorded MP4 in your Media Bin!
4. Scrub or press **`Space` / `L`** to preview **Program (Timeline)** with **`Safe Guides`**, **`Thirds`**, **`Golden`** + **`Rot 0/90/180/270`** (rotates the Golden Spiral 90° clockwise per click), click **`Screenshot`** in the NLE Video Monitor toolbar to save the current decoded frame as a `.png` still, apply transitions (`Cut`, `Cross Dissolve`, `Fade Black`, `Fade White`, `Dip Black`, `Wipe Left/Right`), per-clip speed (`0.25x–4.0x`), opacity, and **live 48 kHz WASAPI audio monitoring** (**`Monitor Audio`** toggle, **`Vol 0%–150%`** slider, and live green/amber/red **stereo L/R level meter** with dBFS hover readout).
5. Split clips (`C`), duplicate (`Dup`), reorder, inspect real decoded **`A1 AUD`** waveform bars, and save/load `.json` projects anytime.

### Step 4 — Export (`Export` Tab)
1. Switch to **Export** (`Proceed to Export ->` from Edit). The **Active Project** banner shows your active `Project Name`, `Slate`, and `Director`, and automatically syncs your deliverable filename (`<ProjectName>_<SceneSlate>.mp4` when **Auto-Sync Export Name & Folder from Project** is checked) or click **`Sync All from Project (Name + Lower-Third)`** to push metadata straight into Lower-Third Broadcast Studio.
2. Verify resolution (`720p` / `1080p` / `1920x1200` / `1440p` / `4K`), framerate (`24` / `30` / `60`), format (`MP4 (H.264 + AAC)` or `PNG Sequence`), **`Include Game Audio (AAC 48 kHz)`**, **Master Fade In/Out (`0.0s–3.0s`)**, **Master Audio Gain (`0%–200%`)**, and optional **Peak Normalize (`-1 dBFS`)**.
3. Click **`Render Final MP4 / PNG Video`** — `VideoExporter` automatically uses recorded 3D angle `.mp4`s (or virtual FOV crops) while mixing normalized/faded `48 kHz` AAC audio cleanly until **`Play`** / **`Del`** appear inside **Rendered Exports**.

---

## 4. Tab-by-Tab Interface Reference

### Record & Director's Blocking Mode Studio (`v0.4.0` Cinema Dark Studio)

<p align="center">
  <img src="screenshots/SkyrimCinema_Director-NLE_UI-UX_Updated_04.png" alt="v0.4.0 Record Studio in Cinema Dark Studio Theme — Active Project Header, Blocking Mode, Camera Blocking, 31-Shot Library & Keyframe Studio" width="90%" />
</p>
<p align="center">
  <img src="screenshots/SkyrimCinema_Director-NLE_Record_UI_06.jpg" alt="Record Studio with Takes drawer collapsed (680px compact view) and Live Camera Monitor" width="48%" />
  &nbsp;
  <img src="screenshots/SkyrimCinema_In-Game_Blocking_Cam1.jpg" alt="Full-Screen Director's Blocking Mode 3rd-Person Set Observer — Camera 1 Active with 3D Wireframe Rig & Frustum" width="48%" />
</p>

- **Master Toggle (`DIRECTOR'S BLOCKING MODE (Live 3D Cam)`):** Positioned right at the top of **Record** (with unclipped flush-right **`Reset Keys`**) or toggled via `Shift+F11`. While ON, screen edges show a soft icy-blue/white glow and `Esc` / `Shift+F8` switches cleanly between full-screen camera flying and this panel; toggle OFF to confirm placement and restore normal Skyrim controls.
- **2-Camera Defaults, Editable Labels & Lock-Off (`Camera Blocking 2 / 4`):** Profiles default to `[1] Camera 1` and `[2] Camera 2` (expandable up to 4 via `+ Add Cam`). Clicking any row switches live preview in the monitor below; lock framed shots with **`Lock Off Cam (L)`** or **`Tripod World Lock`** and save setups via **`Save Rig Setup`**.
- **35mm Lens Optics, Dutch Roll & Real-Time Mid-Take Changes:** Tune focal length (`8mm–200mm` detents), Focus Pull (`220u` + `Auto Focus`), Aperture (`f/1.4–f/16` + `Lens FX`), and **Dutch Roll (`-45°` to `+45°`)** before rolling **and live in real time while recording** (e.g., pulling from a wide lens into an intimate close-up mid-take during **#15 360° Hero Orbit** with zero dropped frames). Toggle **3rd-Person Set Observer (`F`)** to inspect 3D wireframe camera props.
- **Cinematic Shot Library (31 Shots) & Keyframe Choreography Studio:** Expand right below **Camera Blocking** to filter **31** curated presets across **Scale**, **Moves**, **Lens**, **POV & Special** (including **#20 Dragon Soul Live (`Player POV 1st/3rd Free`)**, **1st-P Immersion**, **NPC Eye-Line POV**, **Dutch Angle Roll**, **Whip Pan 120°**, and **360° Center Panorama**), and **Multi-Cam**. Use **Keyframe Choreography Studio** (`+ Capture Key`, `Time (s)`, `Easing`, `POV Snap`, **`Live Scrub Preview`**, **`Arm on Rec`**, **`Save to Library`** -> atomic `custom_*.json`, or **`Edit Keys`** from any preset) to author multi-keyframe camera sweeps directly in-game.
- **Live Camera Monitor & Compact `680px` Snap-Resize:** Click **`Hide Takes >>`** to snap the window compactly to `~680px` (keeping the Skyrim viewport unobstructed) and **`<< Show Takes`** (or **`Edit (NLE) ->`**) to restore full `~1260px` dual-pane width. Capture HUD-free stills with **`Screenshot`** or toggle **`Safe`**, **`Thirds`**, and **`Golden`** + **`Rot 0/90/180/270`**.

### Edit (NLE) Workspace

![v0.4.0 Edit (NLE) Workspace — Full-Width Auto-Fill Media Bin, 2-Row Monitor & V1/A1 Timeline](screenshots/SkyrimCinema_Director-NLE_UI-UX_Updated_Edit_05.png)

- **Left Pane — Auto-Sizing Full-Fill Media Bin:** Displays every captured `.mp4` take and `[IMG]` still with crisp full-width labels, hover metadata tooltips, filter box (`Filter takes...`), dynamic-width **`+`** (append full clip), **`Ren`** (rename), **`Del`** (safe cache invalidation + disk delete confirmation), **`Refresh`**, and **`Folder`** buttons — plus click-selection and drag-and-drop (`SC_MEDIA_TAKE`) onto Timeline **V1** at any splitter width.
- **Top-Right Pane — 2-Row GPU Video Monitor & Camera Views Bar:**
  - *Row 1:* **Source** / **Program (Timeline)** switch, **`Monitor Audio`**, **`Vol (0%–150%)`** + live stereo L/R dBFS peak meter, **`Pop-Out`**, and **`S` / `M` / `L`** monitor presets.
  - *Row 2:* **`Safe Guides`**, **`Thirds`**, **`Golden`** + **`Rot 0/90/180/270`**, and HUD-free monitor **`Screenshot`**.
  - *Camera Bar & Transport:* Clickable **`[1]–[4]`** rig buttons (`Live Cut`, `Live Cam`, `Shoot 3D`, `Link...`), transport (`|<`, `J`, `K`, `L`, `-1F`, `+1F`, `Space`, `>|`), `I` / `O` marks, and **`A: Cut & Continue`**.
- **Bottom Pane — Dual Track Timeline (`V1 VID` / `A1 AUD`):**
  - Top toolbar: `C: Split`, `Dup`, `Del`, `Undo`, `Redo`, zoom scale (`px/s`), `Snap`, `Save Proj`, `Load Proj`, and **`Proceed to Export ->`**.
  - Clip inspector row: `In/Out`, **`Cam`** selector, speed (`Spd`), video opacity (`Opac`), clip audio volume (`Vol`), `Mute`, `Start FX` and `End FX` transition selectors & durations.
  - Visual tracks: **`V1 VID`** proportional clip blocks + **`A1 AUD`** real decoded `48 kHz` audio waveforms.

### Export Tab (`Active Project` Sync, Audio Finishing & Lower-Third Studio)

<p align="center">
  <img src="screenshots/SkyrimCinema_Director-NLE_UI-UX_Updated_Export_06.png" alt="v0.4.0 Export Tab — Active Project Banner, Audio Gain/Normalize, 3x3 Lower-Third Studio & Rendered Exports" width="90%" />
</p>

- **Active Project Banner:** Displays `Project`, `Slate`, and `Dir` at the top with **`Auto-Sync Export Name & Folder from Project`**, **`Sync All from Project (Name + Lower-Third)`**, and **`Project Settings ->`**.
- **Master Audio & Visual Finishing:** Combine synchronized **Master Fade In/Out (`0.0s–3.0s`)**, **Master Audio Gain (`0%–200%`)**, and **Peak Normalize (`-1 dBFS`)** with the **3×3 Lower-Third Broadcast Studio** (`Headline`, `Subtitle`, X/Y % offsets, timing window, scale, box alpha, and 4 accent themes).

### Settings Hub (`5 Pro Sub-Tabs`)

<p align="center">
  <img src="screenshots/SkyrimCinema_Director-NLE_UI-UX_Updated_Settings-Project_07.png" alt="Settings — Project Sub-Tab" width="48%" />
  &nbsp;
  <img src="screenshots/SkyrimCinema_Director-NLE_UI-UX_Updated_Settings-Workspace-Theme_08.png" alt="Settings — Workspace & Theme Sub-Tab" width="48%" />
</p>
<p align="center">
  <img src="screenshots/SkyrimCinema_Director-NLE_UI-UX_Updated_Settings-Workflow_09.png" alt="Settings — Workflow Sub-Tab" width="48%" />
  &nbsp;
  <img src="screenshots/SkyrimCinema_Director-NLE_UI-UX_Updated_Settings-Hotkeys_10.png" alt="Settings — Hotkeys Sub-Tab" width="48%" />
</p>
<p align="center">
  <img src="screenshots/SkyrimCinema_Director-NLE_UI-UX_Updated_Settings-System-Diagnostics_11.png" alt="Settings — System & Diagnostics Sub-Tab" width="75%" />
</p>

1. **`Project`:** Configure **Project Name**, **Director**, **Scene Slate**, and **Notes** (mirrored in the panel header), click **`New Project (Create Folders)`** to scaffold an isolated `Projects/<Name>/{Takes,Exports,Screenshots,Projects}` tree, manage all 4 folders via Windows `Browse...` / `Default` / `Open`, tune Storage Budget caps, and 1-click load any of up to **6 Recent Projects** (auto-switching back to that production's `Takes`/`Exports` folders).
2. **`Workspace & Theme`:** Switch live across **6 Studio Themes** (`0. Cinema Dark Studio` default, `1. Original DEV Blue`, and all 4 website palettes), adjust `Panel Opacity`, use Premiere/Avid-style **`Save / Restore / Reset Workspace`**, choose 3 **Quick Layout Presets** (`Dual-Pane Studio 1260x850`, `Compact Record Bar 690x850`, `Pop-Out Dual Monitors`), or save/load **3 Named Workspace Slots** (`Director`, `Editor`, `Dual Monitor`).
3. **`Workflow`:** Persist session defaults for **`Auto-Queue Recorded Take to Timeline V1`**, **`Auto-Open Edit (NLE) Tab After Recording Stops`**, **`Default Hide Game HUD on Rec`**, **`Auto-Save Project (.scproj.json) Before Export`**, **`Default Timeline Snap`**, **`Default Live WASAPI Audio Monitoring`**, **`Default Still Clip Duration` (`1.0–15.0s`)**, and **`Default Transition Duration` (`0.10–3.00s`)**.
4. **`Hotkeys`:** Scope A live `RE::ControlMap` Conflict Studio (`Function-Key Safe`, `Numpad`, `Rescan ControlMap`, `Auto-Fix`) + expandable Scope B In-Panel NLE Shortcuts table.
5. **`System & Diagnostics`:** Toggle `Trace Logging (SkyrimCinema.log)`, run **`Run Live Control Check`**, fire emergency **`Force Reset Controls & Camera (Ctrl+Shift+F12)`**, and monitor real-time **Precision Resource Governor** VRAM, staging slots, preview scale, `Present p50/p95/p99`, SKSE task latency, working set, and MFT HW ASIC status.

---

## 5. Window Layout, Pop-Out Monitor & Status Overlays

Every panel in **Skyrim Cinema** supports free resizing (`Edge/Corner` drag handles) so you can adapt the workspace to ultrawide or `1080p` monitors, or detach the **Video Monitor** completely onto its own floating window:

<p align="center">
  <img src="screenshots/SkyrimCinema_Director-NLE_EditNLE_Resizable_02.png" alt="Expanded resizable NLE workspace showing wider timeline and multi-clip waveforms" width="48%" />
  &nbsp;
  <img src="screenshots/SkyrimCinema_Director-NLE_EditNLE_pop-out_03.png" alt="Floating Pop-Out Video Monitor alongside the docked timeline" width="48%" />
</p>

While closed (`Shift+F8`), compact corner telemetry keeps you informed without breaking immersion:

<p align="center">
  <img src="screenshots/SkyrimCinema_In-Game_notifications_01.png" alt="Paused recording telemetry strip while overlay is closed" width="60%" />
</p>

---

## 6. Media Bin File Management

- **Rename (`Ren`):** Renames the `.mp4` and companion `.json` manifest cleanly on disk and updates active clip references.
- **Delete (`Del`):** Prompts for confirmation; if approved, **synchronously invalidates and closes all cached Media Foundation video/audio handles (`VideoPlayer::invalidate_file` + `AudioPlaybackEngine::invalidate_file`)** before removing files (including any attached `<take>__<cam>.mp4` angle passes and `.screplay` files) so Windows never hits sharing-violation locks, and warns clearly if a take is currently referenced on the active timeline.
- **Open Folder (`Folder`):** Opens the active `Takes\` directory directly in Windows Explorer.

---

## 7. Exporting Finished Movies & Rendered Exports Manager

<p align="center">
  <img src="screenshots/SkyrimCinema_Director-NLE_Export__Rendering_02.png" alt="Active Media Foundation export progress bar and telemetry" width="48%" />
  &nbsp;
  <img src="screenshots/SkyrimCinema_Director-NLE_Export__Render_complete_03.png" alt="Completed H.264 MP4 export with unique filename generation" width="48%" />
</p>

### Concurrent Background Rendering + Pop-Out Multi-Cam Playback

You can keep previewing and auditing cuts in your detached resizable **Pop-Out Video Monitor** with live **`Monitor Audio`** (`Vol 100%`) while `VideoExporter` renders a multi-minute `1080p @ 30fps + 48 kHz AAC` movie (`SkyrimCinemaExport_Long_test.mp4`, `03:10.87`, `5,726` frames) cleanly in the background:

<p align="center">
  <img src="screenshots/SkyrimCinema_Concurrent_LongExport_PopOut_MultiCam.jpg" alt="Background 03:10.87 1080p30+AAC export running simultaneously with detached Pop-Out Video Monitor playback" width="90%" />
</p>

- **Resolutions & Short-Take Speed:** Supports `1280x720 (720p - Fast / Legacy)`, `1920x1080 (1080p - Balanced)`, native **`1920x1200 (16:10 Native)`**, `1440p`, and `4K`. Timeline zoom supports `Ctrl+=` / `Ctrl+-` or `Ctrl + MouseWheel` over the timeline.
- **Quick Finishing (Master Fades & Lower-Third Titles):** Add synchronized **Master Fade In** / **Master Fade Out** (`0.0s–3.0s`) across both H.264 video and AAC audio, plus an optional pill **Title / Lower-Third** overlay (`Bottom-Left`, `Bottom-Center`, or `Top-Center`, `0.5s–15.0s`).
- **Rendered Exports Manager:** Browse finished `.mp4` and PNG sequence exports directly inside the **Export** tab, **`Play`** in your default media player, **`Open Exports Folder`**, or remove old renders safely via two-step **`Del` -> `Confirm Delete`**.
- **Automatic Filename Collision Protection:** Exports auto-increment filenames cleanly (`SkyrimCinemaExport.mp4`, `SkyrimCinemaExport (1).mp4`, etc.) unless **Overwrite Existing** is explicitly enabled.

---

## 8. Showcase Gallery (Real Captures)

All four verification videos below were recorded and exported directly inside Skyrim Special Edition:

| Test | Milestone | Captured Output |
| --- | --- | --- |
| **Test 1** | First End-to-End H.264 Capture & NLE Export | [![Test 1 Video](assets/demo-test1-poster.png)](assets/demo-test1-video-capture.mp4) |
| **Test 2** | Full WASAPI Process Loopback Audio + AAC Export | [![Test 2 Video](assets/demo-test2-poster.png)](assets/demo-test2-audio-nle-export.mp4) |
| **Test 3** | Fresh Skyrim SE `1.7.104.0` Verification I | [![Test 3 Video](assets/demo-test3-poster.png)](assets/demo-test3-fresh-install-1.mp4) |
| **Test 4** | Fresh Skyrim SE `1.7.104.0` Verification II | [![Test 4 Video](assets/demo-test4-poster.png)](assets/demo-test4-fresh-install-2.mp4) |

---

## 9. Output Locations & Troubleshooting

### Important File Paths
- **Takes:** `Documents\My Games\Skyrim Special Edition\SkyrimCinema\Takes\`
- **Screenshots:** `Documents\My Games\Skyrim Special Edition\SkyrimCinema\Screenshots\`
- **Exports:** `Documents\My Games\Skyrim Special Edition\SkyrimCinema\Exports\`
- **Saved NLE Projects:** `Documents\My Games\Skyrim Special Edition\SkyrimCinema\Projects\`
- **User Settings:** `Documents\My Games\Skyrim Special Edition\SkyrimCinema\SkyrimCinema.ini` (or `settings.ini` when upgraded)
- **Scaffolded Productions (`New Project`):** `Documents\My Games\Skyrim Special Edition\SkyrimCinema\Projects\<ProjectSlug>\{Takes,Exports,Screenshots,Projects}\`
- **Plugin Log:** `Documents\My Games\Skyrim Special Edition\SKSE\SkyrimCinema.log`

### Common Fixes
- **Panel doesn't open with `Shift+F8`:** Check `SKSE\SkyrimCinema.log` to verify `SkyrimCinema` loaded on `1.7.104.0` and Address Library `versionlib-1-7-104-0.bin` was found.
- **Game controls stay blocked after closing the panel:** Check if screen edges still have a soft **icy-blue/white glow** — that means **Director's Blocking Mode** is still ON. Press **`Shift+F11`** (or open `Shift+F8` and uncheck **`DIRECTOR'S BLOCKING MODE (Live 3D Cam)`**) to confirm placement and restore Skyrim controls.
- **No audio during live NLE playback:** Verify **Monitor Audio** is checked and **Vol** is above `0%`, confirm you are playing at steady **`1x` forward speed** (`Space` or single `L` tap; fast `2x`/`4x` and reverse shuttle intentionally mute audio), and verify the source take was recorded with **Capture Game Audio (WASAPI)** enabled.
- **Cannot delete take:** Confirm you closed/confirmed the delete prompt; if an export job is actively rendering that take, wait for the export to complete or cancel it first.

---

For filmmaking craft & camera blocking walkthroughs, see the **[Operator-Editor Filmmaking Guide](./OPERATOR_EDITOR_GUIDE.md)**. For C++ engine internals, WASAPI capture/render pipeline details, and build/test setup, see the **[Developer Guide](./DEVELOPER_GUIDE.md)** and **[Tracks B–E & Phase 2–4 Roadmap](./TRACKS_B_TO_E_PLAN.md)**.
