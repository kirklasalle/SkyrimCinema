# Skyrim Cinema — User Guide

<p align="center">
  <img src="assets/workflow-guide-banner.jpg" alt="Skyrim Cinema 4-Step Studio Workflow: Configure, Record, Edit (NLE), Export" width="100%" />
</p>

Welcome to **Skyrim Cinema** — an in-game DX11 Director Studio and Non-Linear Editor (NLE) running inside **The Elder Scrolls V: Skyrim Special Edition (`1.7.104.0`)** via **SKSE64 (`2.3.1`)**. Record synchronized `1080p` H.264 video and `48 kHz` stereo WASAPI game audio, cut and sequence takes on a resizable non-destructive timeline with live audio monitoring, and export finished MP4 movies directly inside the game.

---

## Table of Contents

1. [System Requirements & Installation](#1-system-requirements--installation)
2. [In-Game Controls & Default Hotkeys](#2-in-game-controls--default-hotkeys)
3. [4-Step Production Workflow](#3-4-step-production-workflow)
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

Skyrim Cinema was built, tuned, and verified live on **Kirk Allen LaSalle's 2014-era desktop** so everyday creators with modest or legacy PCs can shoot and cut cleanly inside Skyrim without stuttering or external capture suites:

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

1. Build `skse-release` or run `scripts\package_release.ps1` to generate `out\releases\SkyrimCinema-v0.1.1-ae1.7.104.zip` (verify integrity against `SHA256SUMS.txt`).
2. Extract the archive's `Data\` folder directly into your Skyrim directory (containing `SkyrimCinema.dll` and built-in `profiles\*.json`):
   ```text
   <Skyrim Special Edition>\Data\SKSE\Plugins\SkyrimCinema.dll
   <Skyrim Special Edition>\Data\SKSE\Plugins\SkyrimCinema\profiles\*.json
   ```
3. Launch Skyrim via `skse64_loader.exe` (with Steam running).
4. Load into a save (or reach the Main Menu) and press **`Shift+F8`** to open the **Director NLE** overlay.

### Option B — Local Mod Organizer 2 (MO2) Manual Archive Installation

1. In Mod Organizer 2, choose **Install a new mod from an archive...** and select **`SkyrimCinema-v0.1.1-ae1.7.104.zip`** (or extract `Data\SKSE\Plugins\*` directly under `mods\Skyrim Cinema\SKSE\Plugins\`). No Nexus Mods or FOMOD installer is needed.
2. Enable **Skyrim Cinema** in MO2's left pane alongside **Address Library V5**.
3. Run **SKSE** from MO2's executable dropdown.

---

## 2. In-Game Controls & Default Hotkeys

All primary studio hotkeys can be customized in the **Settings** tab (with real-time **Skyrim `ControlMap` conflict checking** against 56 built-in game bindings).

| Action | Default Binding | Notes |
| --- | --- | --- |
| **Open / Close Director NLE Panel** | `Shift+F8` | Blocks game input cleanly while open; `Esc` closes panel |
| **Start Recording Take** | `Shift+F6` | Starts synchronized `1080p` H.264 + `48 kHz` WASAPI audio capture |
| **Pause / Resume Recording** | `Shift+F7` | Pauses/resumes active take clock without finalizing file |
| **Stop & Save Recording** | `Shift+F10` | Finalizes MP4/AAC + companion take manifest into Media Bin |
| **NLE Shuttle Backward (`J`)** | `J` | Reverse shuttle (`1x` / `2x` / `4x`) |
| **NLE Pause (`K`)** | `K` | Immediate pause + instant silence on live WASAPI monitor |
| **NLE Shuttle Forward (`L`)** | `L` | Forward shuttle (`1x` / `2x` / `4x`); `1x` plays live WASAPI monitor audio |
| **Play / Pause Toggle** | `Space` | Toggles steady `1x` forward playback (video + live WASAPI audio) |
| **Mark Source In / Out** | `I` / `O` | Sets trim in/out points in Source Monitor before appending |
| **Split Clip at Playhead** | `C` | Splits selected `V1 VID` clip non-destructively in Program Timeline |

> [!TIP]
> You can type freely into **every** text input box inside the overlay (custom take names, filter search, profile names, project filenames, export paths) — the Win32 `ToUnicode` hook routes full keyboard input directly to Dear ImGui while blocking Skyrim camera/movement input.

### Filmmaker's Reference — Scope B In-Panel NLE Shortcuts (Zero Gameplay Conflict)

Inside **Settings**, **Scope B** gives filmmakers single-key and modified editing shortcuts active only while the NLE panel is open (including `A: Cut & Continue` and `[ / ] | Ctrl+=/-` timeline zoom), beneath live-audited `CLEAN` Scope A global hotkeys:

<p align="center">
  <img src="screenshots/SkyrimCinema_Settings_ScopeB_Filmmaker_Shortcuts.jpg" alt="For Filmmakers — Scope B In-Panel NLE Shortcuts highlighted inside Settings tab" width="90%" />
</p>

---

## 3. 4-Step Production Workflow

### Step 1 — Configure (`Shift+F8` -> Record & Settings Tabs)
1. Open the overlay with **`Shift+F8`**.
2. Choose a **Camera Profile** (e.g., *Dialogue coverage*, *Action coverage*, *Landscape / establishing*) and verify the target rig FOV / anchor settings.
3. Confirm the **Storage Budget** meter is `[OK]` and review the **Preflight Status** bar at the bottom of the Record tab (`READY`).
4. Close the overlay (`Shift+F8` or `Esc`) to frame your shot in Skyrim.

### Step 2 — Record (`Shift+F6` / `Shift+F7` / `Shift+F10`)
1. Press **`Shift+F6`** (or click **Start Take**) to begin recording. Keep **`Capture Game Audio (WASAPI) H.264+AAC @ 30fps`** enabled to embed game audio directly into your MP4.
2. Monitor the compact top-left HUD pill without covering gameplay (`REC | ... | SHIFT+F7 PAUSE | SHIFT+F10 STOP`).
3. Press **`Shift+F7`** to pause/resume if you want to skip dead air, and **`Shift+F10`** to save the finished take.

<p align="center">
  <img src="screenshots/SkyrimCinema_In-Game_notifications_02.png" alt="In-game compact REC status pill" width="48%" />
  &nbsp;
  <img src="screenshots/SkyrimCinema_In-Game_notifications_03.png" alt="In-game REC SAVED toast notification" width="48%" />
</p>

### Step 3 — Edit & Cut Multi-Camera Views (`Edit (NLE)` Tab)
1. Switch to **Edit (NLE)** and browse takes in the **Media Bin**.
2. Click **`+`** next to a take to append it to **V1 VID / A1 AUD**, or load it into the **Source Monitor**.
3. **Use the Video Monitor Camera Views bar (`[1] wide`, `[2] speaker-a`, `[3] speaker-b`, `[4] shoulder` or keys `1`–`4`):**
   - Play a few seconds, then click **`A: Cut & Continue`** (`A`): it appends `[In .. Playhead]` on that camera to Timeline `V1` and automatically advances `In` to where your cut ended.
   - Click the next camera (`[2] speaker-a`), continue playing/cutting, and repeat until your scene is assembled cleanly across angles!
   - In **Program (Timeline)** mode, enable **`Live Cut`** to split and switch cameras dynamically at the playhead by clicking any camera button.
   - Need real 3D geometry for an alternate angle (not just virtual FOV crop framing)? Click **`Shoot 3D`** on that camera to record a `<take>__<cam>.mp4` angle pass using Skyrim's `FreeCameraState` + `.screplay` v2 actor replay, or click **`Link...`** to bind any recorded MP4 in your Media Bin!
4. Scrub or press **`Space` / `L`** to preview **Program (Timeline)** with **`Safe Guides`**, transitions (`Cut`, `Cross Dissolve`, `Fade Black`, `Fade White`, `Dip Black`, `Wipe Left/Right`), per-clip speed (`0.25x–4.0x`), opacity, and **live 48 kHz WASAPI audio monitoring** (**`Monitor Audio`** toggle, **`Vol 0%–150%`** slider, and live green/amber/red **stereo L/R level meter** with dBFS hover readout).
5. Split clips (`C`), duplicate (`Dup`), reorder, inspect real decoded **`A1 AUD`** waveform bars, and save/load `.json` projects anytime.

### Step 4 — Export (`Export` Tab)
1. Switch to **Export**, verify filename/folder, output resolution (`720p` / `1080p` / `1440p`), framerate, encoder (`MP4 (H.264 + AAC)` or `PNG Sequence`), and **`Include Game Audio`** checkbox.
2. Click **Export** — `VideoExporter` automatically uses recorded 3D angle `.mp4`s (or renders virtual FOV framing crops) while keeping master `48 kHz` AAC audio continuous across every cut until **`Done`** appears.

---

## 4. Tab-by-Tab Interface Reference

### Edit (NLE) Workspace

![Edit (NLE) Workspace](screenshots/SkyrimCinema_Director-NLE_EditNLE_01.png)

- **Left Pane — Media Bin:** Lists every captured MP4 take with duration, file size, format tag (`MP4 1080p`), filter box (`Filter takes...`), **`+`** append button, inline **`Ren`** (rename) / **`Del`** (safe cache invalidation + disk delete with confirmation) / **`Folder`** actions, plus the built-in `demo-take-01` synthetic clip.
- **Top-Right Pane — Dual Video Monitor & Camera Views Bar:** Switch instantly between **Source** and **Program (Timeline)** preview, toggle broadcast **Safe Guides** (`4:3` / title-safe / action-safe frames), **Pop-Out**, toggle **Monitor Audio**, adjust **Vol (`0%–150%`)** with the live stereo L/R peak bar beside it, click **Camera View buttons (`[1]–[4]`)** directly above the video frame (with **`Live Cut`**, **`Live Cam`**, **`Shoot 3D`**, and **`Link...`** controls), operate transport (`|<`, `J`, `K`, `L`, `-1f`, `+1f`, `Space`, `>|`), and cut continuously with **`A: Cut & Continue`**.
- **Bottom Pane — Dual Track Timeline (`V1 VID` / `A1 AUD`):**
  - Top toolbar: `C: Split`, `Dup`, `Del`, `Undo`, `Redo`, zoom scale (`px/s`), `Snap`, `Save Proj`, `Load Proj`.
  - Clip inspector row: exact clip `In` / `Out`, **`Cam`** selector, speed (`Spd`), video opacity (`Opac`), clip audio volume (`Vol`), `Mute` toggle, `Start FX` and `End FX` transition selectors & durations.
  - Visual tracks: **`V1 VID`** displays proportional clip blocks with camera badges and transition indicators; **`A1 AUD`** renders the decoded `48 kHz` audio amplitude waveform directly beneath each video block.

### Settings & Hotkey Conflict Inspector

<p align="center">
  <img src="screenshots/SkyrimCinema_Director-NLE_Settings_01.png" alt="Settings tab showing live hotkey editor, ControlMap conflict scanner, storage cap, and camera profiles" width="90%" />
</p>

- **Hotkey Binding & Re-scan:** Rebind Toggle, Start, Pause, and Stop hotkeys using live conflict checks against Skyrim's active `ControlMap` bindings (`Scanned 56 Skyrim ControlMap keyboard bindings`).
- **Takes Storage Cap & Folder:** Configure the automatic disk budget cap (with real-time free disk calculation) and customize the Takes directory.
- **Defaults:** Choose default recording clock (`Timed 20m` vs `Rolling 20m`), resolution preset, and default FPS.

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
- **Exports:** `Documents\My Games\Skyrim Special Edition\SkyrimCinema\Exports\`
- **Saved NLE Projects:** `Documents\My Games\Skyrim Special Edition\SkyrimCinema\Projects\`
- **User Settings:** `Documents\My Games\Skyrim Special Edition\SkyrimCinema\settings.ini`
- **Plugin Log:** `Documents\My Games\Skyrim Special Edition\SKSE\SkyrimCinema.log`

### Common Fixes
- **Panel doesn't open with `Shift+F8`:** Check `SKSE\SkyrimCinema.log` to verify `SkyrimCinema` loaded on `1.7.104.0` and Address Library `versionlib-1-7-104-0.bin` was found.
- **No audio during live NLE playback:** Verify **Monitor Audio** is checked and **Vol** is above `0%`, confirm you are playing at steady **`1x` forward speed** (`Space` or single `L` tap; fast `2x`/`4x` and reverse shuttle intentionally mute audio), and verify the source take was recorded with **Capture Game Audio (WASAPI)** enabled.
- **Cannot delete take:** Confirm you closed/confirmed the delete prompt; if an export job is actively rendering that take, wait for the export to complete or cancel it first.

---

For C++ engine internals, WASAPI capture/render pipeline details, and build/test setup, see the **[Developer Guide](./DEVELOPER_GUIDE.md)** and **[Tracks B–E Roadmap](./TRACKS_B_TO_E_PLAN.md)**.
