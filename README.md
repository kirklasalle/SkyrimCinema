<p align="center">
  <img src="documents/assets/hero-banner.jpg" alt="Skyrim Cinema — In-Game Director &amp; Micro NLE for Skyrim SE/AE" width="100%" />
</p>

<h1 align="center">Skyrim Cinema</h1>

<p align="center">
  <strong>An in-game DirectX 11 filmmaking studio, WASAPI game-audio recorder, and non-destructive micro video NLE inside <code>SkyrimCinema.dll</code>.</strong>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Skyrim_AE-1.7.104.0-gold?style=flat-square" alt="Skyrim AE 1.7.104.0" />
  <img src="https://img.shields.io/badge/SKSE64-2.3.1-blue?style=flat-square" alt="SKSE64 2.3.1" />
  <img src="https://img.shields.io/badge/C%2B%2B-20_(%2FW4_%2FWX)-00599C?style=flat-square" alt="C++20" />
  <img src="https://img.shields.io/badge/Capture-DX11_%2B_WASAPI_48kHz-2ea44f?style=flat-square" alt="DX11 + WASAPI" />
  <img src="https://img.shields.io/badge/Verified_On-i5--4460_%2B_GTX_1050_Ti_(4GB)-8a4baf?style=flat-square" alt="Verified on i5-4460 + GTX 1050 Ti 4GB" />
  <img src="https://img.shields.io/badge/Distribution-Private_GitHub_%2F_Direct_Install-444444?style=flat-square" alt="Private GitHub / Direct Install" />
  <img src="https://img.shields.io/badge/License-MIT-green?style=flat-square" alt="MIT License" />
</p>

---

**Skyrim Cinema** turns **Skyrim Special Edition / Anniversary Edition (`1.7.104.0`)** into a self-contained capture and editing suite without needing external screen recorders or leaving the game window. Press **`Shift+F8`** in-game to open the translucent Dear ImGui Director Panel, capture clean backbuffer video (`1080p` / `720p` / native) and game-only 48 kHz stereo audio straight into H.264+AAC `.mp4` takes, edit clips non-destructively on a visual V1/A1 timeline with transitions, and export finished `.mp4` or lossless `.png` image sequences powered entirely by Windows Media Foundation and WASAPI Process Loopback.

> **Distribution Policy:** Distributed strictly for direct Steam installation and local Mod Organizer 2 manual archive installation via this private repository.

---

## Core Capabilities Today

| Subsystem | Implemented Capabilities |
|---|---|
| **Real-Time DX11 Video Capture** | 3-slot non-blocking `ID3D11Texture2D` staging ring captures clean Skyrim swapchain backbuffers **before** ImGui HUD compositing (`Shift+F6` Start, `Shift+F7` Pause/Resume, `Shift+F10` Stop). |
| **Game-Only WASAPI Audio + AAC** | Windows 10/11 WASAPI Process Loopback (`VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK`) isolates Skyrim's process tree at **48 kHz 16-bit stereo PCM** and muxes `MFAudioFormat_AAC` into live takes. |
| **3-Pane Graphical Micro NLE** | **Media Bin** (filter, drag-and-drop onto V1, `+` append, `Ren` label rename, two-step `Del` confirmation with synchronous lock release, `Folder` shortcut) · **GPU Video Monitor** (Source/Program toggle, 16:9 Safe Guides, S/M/L sizing, Pop-Out window, J/K/L & `Space` shuttle) · **V1/A1 Timeline** (drag-drop reorder, edge trim, razor split `C`, duplicate `Ctrl+D`, zoom/snap, real extracted `A1` peak waveforms). |
| **Non-Destructive Finishing & Export** | Per-clip Speed, Opacity, Volume, Mute, and 7 transitions (`Cut`, `Fade Black`, `Fade White`, `Cross Dissolve`, `Dip Black`, `Wipe Left`, `Wipe Right`); `.scproj.json` project save/load; background Media Foundation H.264+AAC `.mp4` (with transition-faded audio mixing) or lossless WIC `.png` sequences; non-clobbering auto-numbering (`Name (1).mp4`). |
| **Conflict-Safe Controls & Console** | `KeyConflictEngine` scans live Skyrim `RE::ControlMap` keyboard bindings (56 live bindings verified) to detect conflicts before rebinding; **28 `scc` console commands** (`scchelp`, `scckeys`, `scccatalog`, etc.) wired safely into Skyrim's native console. |
| **Storage Watchdog & Clean Exit** | Live disk budget monitor (`[OK]`, `[LOW STORAGE]`, `[STORAGE FULL]` automatic partial-take protection) and `WM_CLOSE`/`WM_DESTROY` pre-unload worker teardown before `DLL_PROCESS_DETACH`. |

---

## In-Game Director Control Panel

Live captures from `SkyrimSE.exe 1.7.104.0` running with SKSE64 `2.3.1` and `SkyrimCinema.dll`:

<table>
  <tr>
    <td width="50%" valign="top">
      <a href="documents/screenshots/SkyrimCinema_Settings_ScopeB_Filmmaker_Shortcuts.jpg">
        <img src="documents/screenshots/SkyrimCinema_Settings_ScopeB_Filmmaker_Shortcuts.jpg" alt="For Filmmakers — Scope B In-Panel NLE Shortcuts (Zero Gameplay Conflict)" width="100%" />
      </a>
      <p><strong>For Filmmakers — Scope B In-Panel NLE Shortcuts</strong> — Annotated quick-reference cheat sheet inside <strong>Settings</strong> beneath verified <code>CLEAN</code> Scope A hotkeys: fast one-hand editing &amp; transport (<code>J/K/L</code>, <code>K+J/K+L</code> slow jog, <code>Space</code>, <code>Left/Right</code>, <code>Home/End</code>, <code>I/O</code>, <code>A</code> cut &amp; continue, <code>C</code> razor, <code>Delete</code>, <code>[ / ]</code> zoom, <code>1–4</code> camera switch, <code>Ctrl+Z/Y</code>, <code>Ctrl+D</code>, <code>Ctrl+S</code>, <code>Esc</code>) with zero gameplay conflict.</p>
    </td>
    <td width="50%" valign="top">
      <a href="documents/screenshots/SkyrimCinema_Concurrent_LongExport_PopOut_MultiCam.jpg">
        <img src="documents/screenshots/SkyrimCinema_Concurrent_LongExport_PopOut_MultiCam.jpg" alt="Concurrent Long Export + Detached Pop-Out Multi-Cam Playback on Legacy Hardware" width="100%" />
      </a>
      <p><strong>Concurrent 4-Way Workload on Legacy Hardware (i5-4460 + 4 GB GTX 1050 Ti)</strong> — Captured live in-game: background <strong>Export</strong> actively rendering <code>SkyrimCinemaExport_Long_test.mp4</code> (<code>03:10.87</code>, <code>5,726</code> frames, ~<code>367.9 MiB</code> <code>1080p30+AAC</code>, <code>16%</code> at frame <code>969/5726</code>) alongside <code>Rendered Exports (2)</code> while the detached resizable <strong>Pop-Out Video Monitor</strong> plays <code>take-0001</code> (<code>[FWD 1x]</code>, <code>Safe Guides</code>, live <code>Monitor Audio Vol 100%</code>, and clickable <code>[1] wide *</code>–<code>[4] shoulder</code> + <code>Live Cut</code> / <code>Shoot 3D</code> / <code>Link...</code>).</p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <a href="documents/screenshots/SkyrimCinema_Director-NLE_EditNLE_01.png">
        <img src="documents/screenshots/SkyrimCinema_Director-NLE_EditNLE_01.png" alt="Edit NLE 3-Pane Workspace" width="100%" />
      </a>
      <p><strong>Edit (NLE) 3-Pane Workspace</strong> — Filterable Media Bin (<code>+</code>, <code>Ren</code>, <code>Del</code>, <code>Refresh</code>, <code>Folder</code>), live GPU Source/Program Video Monitor with 16:9 Safe Guides and J/K/L shuttle controls, and real extracted <code>A1 AUD</code> waveforms.</p>
    </td>
    <td width="50%" valign="top">
      <a href="documents/screenshots/SkyrimCinema_Director-NLE_EditNLE_Resizable_02.png">
        <img src="documents/screenshots/SkyrimCinema_Director-NLE_EditNLE_Resizable_02.png" alt="Multi-Take Media Bin and Resizable NLE" width="100%" />
      </a>
      <p><strong>Resizable Windows, Multi-Take Media Bin &amp; Timeline</strong> — Fully resizable studio windows with multiple <code>MP4 1080p+AAC</code> takes listed with duration and size (<code>148.8 MiB</code> / <code>87.6 MiB</code>) alongside a dynamically scaled <code>V1 VID</code> / <code>A1 AUD</code> timeline.</p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <a href="documents/screenshots/SkyrimCinema_Director-NLE_EditNLE_pop-out_03.png">
        <img src="documents/screenshots/SkyrimCinema_Director-NLE_EditNLE_pop-out_03.png" alt="Detached Pop-Out Video Monitor" width="100%" />
      </a>
      <p><strong>Detached Pop-Out GPU Video Monitor</strong> — Undock the Source/Program viewport into an independent movable window while expanding the Media Bin and Timeline in the main Studio window.</p>
    </td>
    <td width="50%" valign="top">
      <a href="documents/screenshots/SkyrimCinema_Director-NLE_Settings_01.png">
        <img src="documents/screenshots/SkyrimCinema_Director-NLE_Settings_01.png" alt="Key Conflict Studio Settings Tab" width="100%" />
      </a>
      <p><strong>Settings — Live Key Conflict Studio</strong> — Audits all 4 global hotkeys against Skyrim's live <code>RE::ControlMap</code> (<code>CLEAN</code> verification), storage budget caps, panel opacity, and trace logging.</p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <a href="documents/screenshots/SkyrimCinema_Director-NLE_Export__Rendering_02.png">
        <img src="documents/screenshots/SkyrimCinema_Director-NLE_Export__Rendering_02.png" alt="Live Background MP4 Export Progress" width="100%" />
      </a>
      <p><strong>Background Render Progress</strong> — Live H.264+AAC MP4 encoding (<code>Balanced 16 Mbps</code>, <code>1080p @ 30fps</code>) with frame counter (<code>738 / 2392</code>) and instant Cancel support while previewing in the Pop-Out Monitor.</p>
    </td>
    <td width="50%" valign="top">
      <a href="documents/screenshots/SkyrimCinema_Director-NLE_Export__Render_complete_03.png">
        <img src="documents/screenshots/SkyrimCinema_Director-NLE_Export__Render_complete_03.png" alt="Export Complete Status" width="100%" />
      </a>
      <p><strong>Export Complete &amp; Non-Clobbering Safety</strong> — Confirmed completion status to <code>SkyrimCinema\Exports\SkyrimCinemaExport.mp4</code> with optional overwrite guard and <code>.scproj.json</code> EDL export.</p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <a href="documents/screenshots/SkyrimCinema_In-Game_notifications_02.png">
        <img src="documents/screenshots/SkyrimCinema_In-Game_notifications_02.png" alt="In-Game Paused Recording HUD Strip" width="100%" />
      </a>
      <p><strong>Gameplay HUD Badge (Pause/Resume)</strong> — Non-intrusive top-left HUD strip showing live <code>[PAUSED]</code> / <code>[REC]</code> timecode (<code>00:31.24 Timed</code>) and transport hotkeys without obscuring gameplay.</p>
    </td>
    <td width="50%" valign="top">
      <a href="documents/screenshots/SkyrimCinema_In-Game_notifications_03.png">
        <img src="documents/screenshots/SkyrimCinema_In-Game_notifications_03.png" alt="In-Game Saved Take Notification Toast" width="100%" />
      </a>
      <p><strong>Finalization Toast Notification</strong> — On-screen confirmation when stopping a take cleanly (<code>Saved take take-0001 (02:23.01, 87.6 MiB, H.264+AAC MP4)</code>).</p>
    </td>
  </tr>
</table>

---

## Illustrative Video &amp; Audio Export Examples

All four tests below were captured directly inside `SkyrimSE.exe 1.7.104.0` and exported from the embedded Media Foundation pipeline, then transcoded into compact 12-second `1280×720` previews for GitHub viewing (click any poster frame to open/download its `.mp4`):

<table>
  <tr>
    <td width="50%" valign="top">
      <a href="documents/assets/demo-test1-video-capture.mp4">
        <img src="documents/assets/demo-test1-poster.png" alt="Test 1 Video Capture Poster" width="100%" />
      </a>
      <h4>Test 1 — First In-Game H.264 Capture &amp; Export</h4>
      <ul>
        <li><strong>Showcase Clip:</strong> <a href="documents/assets/demo-test1-video-capture.mp4"><code>demo-test1-video-capture.mp4</code></a> (12.0s, 720p @ 30fps, 3.51 MiB)</li>
        <li><strong>Full Live Master:</strong> <code>SkyrimCinemaExport.mp4</code> (<code>1920×1080</code>, 30 fps, <code>45.53s</code>, <code>89.5 MB</code>, H.264 video-only baseline)</li>
        <li><strong>Verified:</strong> Clean DX11 staging-ring capture -&gt; GPU monitor scrubbing -&gt; background Media Foundation H.264 sequence export.</li>
      </ul>
    </td>
    <td width="50%" valign="top">
      <a href="documents/assets/demo-test2-audio-nle-export.mp4">
        <img src="documents/assets/demo-test2-poster.png" alt="Test 2 WASAPI Audio + NLE Export Poster" width="100%" />
      </a>
      <h4>Test 2 — Game-Only WASAPI Audio + Auto-Numbered Export</h4>
      <ul>
        <li><strong>Showcase Clip:</strong> <a href="documents/assets/demo-test2-audio-nle-export.mp4"><code>demo-test2-audio-nle-export.mp4</code></a> (12.01s, 720p @ 30fps + 48 kHz AAC, 3.92 MiB)</li>
        <li><strong>Full Live Master:</strong> <code>SkyrimCinemaExport (1).mp4</code> (<code>1920×1080</code>, 30 fps, <code>43.11s</code>, <code>87.1 MB</code>, H.264 + AAC from <code>take-0004.mp4</code>)</li>
        <li><strong>Telemetry:</strong> <code>1,090</code> video frames encoded, <strong><code>0</code> dropped</strong>, <code>2,056,800</code> WASAPI audio frames muxed, real <code>A1</code> waveforms rendered.</li>
      </ul>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <a href="documents/assets/demo-test3-fresh-install-1.mp4">
        <img src="documents/assets/demo-test3-poster.png" alt="Test 3 Fresh Install Exterior Showcase Poster" width="100%" />
      </a>
      <h4>Test 3 — Fresh Install Verification (Exterior 2-Minute Take)</h4>
      <ul>
        <li><strong>Showcase Clip:</strong> <a href="documents/assets/demo-test3-fresh-install-1.mp4"><code>demo-test3-fresh-install-1.mp4</code></a> (12.01s, 720p @ 30fps + 48 kHz AAC, 3.98 MiB)</li>
        <li><strong>Full Live Master:</strong> <code>SkyrimExport_test1.mp4</code> (<code>1920×1080</code>, 30 fps, <code>02:03.58</code>, <code>243.3 MB</code>, H.264 + 48 kHz AAC)</li>
        <li><strong>Verified:</strong> Fresh Steam install parity (<code>1.7.104.0</code>), long-form outdoor landscape capture + WASAPI audio muxing, and Media Bin playback/export.</li>
      </ul>
    </td>
    <td width="50%" valign="top">
      <a href="documents/assets/demo-test4-fresh-install-2.mp4">
        <img src="documents/assets/demo-test4-poster.png" alt="Test 4 Fresh Install Interior + Pause/Delete Test Poster" width="100%" />
      </a>
      <h4>Test 4 — Multi-Feature Suite (Pause/Resume, Pop-Out, Safe Delete &amp; Export)</h4>
      <ul>
        <li><strong>Showcase Clip:</strong> <a href="documents/assets/demo-test4-fresh-install-2.mp4"><code>demo-test4-fresh-install-2.mp4</code></a> (12.01s, 720p @ 30fps + 48 kHz AAC, 3.85 MiB)</li>
        <li><strong>Full Live Master:</strong> <code>SkyrimCinemaExport_test2.mp4</code> (<code>1920×1080</code>, 30 fps, <code>01:19.74</code>, <code>156.7 MB</code>, H.264 + AAC from <code>take-0002.mp4</code>)</li>
        <li><strong>Telemetry:</strong> <code>1,938</code> frames encoded, <strong><code>0</code> dropped</strong>, <code>3,815,520</code> WASAPI audio frames muxed; verified Pause/Resume, Pop-Out Monitor, and synchronous Media Bin delete (<code>231.5 MiB</code> take freed cleanly).</li>
      </ul>
    </td>
  </tr>
</table>

---

## Controls &amp; `scc` Console Library

### Scope A — Global In-Game Hotkeys (Configurable via Settings or `SkyrimCinema.ini`)

| Action | Default Binding | Notes |
|---|---|---|
| Toggle Director NLE Panel | `Shift+F8` | Blocks game KBM input cleanly while open; `Esc` closes |
| Start Recording | `Shift+F6` | Checks preflight + storage budget; captures clean backbuffer + game audio |
| Pause / Resume Recording | `Shift+F7` | Pauses active clock and mutes audio callback without closing take |
| Stop &amp; Finalize Take | `Shift+F10` | Finalizes H.264+AAC `.mp4` + `.sctake.json` and extracts `A1` waveform peaks |

### Scope B — Active NLE Panel Shortcuts

- **Transport:** `J` (Reverse shuttle) · `K` (Pause) · `L` (Forward shuttle / multi-tap speed) · `Space` (Play/Stop) · `Left`/`Right` or `K+J`/`K+L` (`-1F` / `+1F`) · `Home`/`End` · `[` / `]` or `Ctrl+=`/`Ctrl+-` (Timeline Zoom)
- **Timeline Edits:** `I` / `O` (Mark In/Out) · `A` (Cut &amp; Continue to Timeline) · `C` (Razor split at playhead) · `Ctrl+D` (Duplicate clip) · `Delete` (Remove clip) · `Ctrl+Z` / `Ctrl+Y` (Undo / Redo) · `Ctrl+S` (Save `.scproj.json`) · `1`–`4` (Switch active camera rig preview)

### Skyrim Console Commands (`scchelp`)

Open the native Skyrim console (`~`) and enter **`scchelp`** to list all 28 non-destructive commands (`sccstatus`, `sccopen`, `sccclose`, `sccrec start [label]`, `sccrec stop`, `sccrec pause`, `sccmode [timed|rolling]`, `sccbin`, `sccsplit`, `sccproj save|load`, `sccexport ...`, `scckeys`, `scctrace on|off`, etc.).

---

## Installation &amp; Live Testing (Direct Steam / Local MO2)

> **Prerequisites:** Skyrim SE/AE **`1.7.104.0`**, **SKSE64 `2.3.1`**, and **Address Library for SKSE Plugins (Format V5 — `versionlib-1-7-104-0.bin`)**. Nexus Mods / Vortex packages are not provided.

1. Run the Track E release packager to build all 4 presets (`/W4 /WX`), verify zero-redistributable ABI hygiene (`dumpbin`: **3 SKSE exports**, **13 Windows inbox DLLs only**), and generate `out\releases\SkyrimCinema-v0.1.1-ae1.7.104.zip` + `SHA256SUMS.txt`:
   ```powershell
   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\package_release.ps1 -Version "0.1.1"
   ```
2. Install from the generated zip archive (contains **only `SkyrimCinema.dll`**, zero `.pdb`, built-in `profiles\*.json`, docs, and verifier):
   - **Direct Steam Install:** Extract `Data\` directly into `<SkyrimSE>\` (`Data\SKSE\Plugins\SkyrimCinema.dll` + `Data\SKSE\Plugins\SkyrimCinema\profiles\*.json`).
   - **Local MO2 Manual Archive:** In Mod Organizer 2 choose *Install a new mod from an archive...* and select `SkyrimCinema-v0.1.1-ae1.7.104.zip` (clean `Data\` structure auto-detected, zero FOMOD scripts).
3. Run the bundled preflight &amp; launch verifier (automatically syncs both `SkyrimCinema.dll` and all `profiles\*.json` by SHA-256):
   ```bat
   :: Run all 8 static/runtime/unit-test checks without launching Skyrim:
   launch_and_test_skyrim_cinema.bat --check-only

   :: Full workflow: verify 8 gates, sync SHA-256, launch SKSE, and inspect post-exit logs:
   launch_and_test_skyrim_cinema.bat
   ```

---

## Build &amp; Test on Windows

Requires **Windows 10 2004+ / Windows 11** SDK (`10.0.22000+` for WASAPI Process Loopback), **Visual Studio 2022 Build Tools (x64 MSVC)**, **CMake 3.21+**, **Ninja**, and **vcpkg** (`VCPKG_ROOT` pointing to your local vcpkg checkout).

Four reproducible presets live in [CMakePresets.json](CMakePresets.json) with `/W4 /WX`, static CRT (`/MT` / `/MTd`), and zero warnings allowed:

```bat
"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" -arch=amd64 -host_arch=amd64
set "VCPKG_ROOT=D:\vcpkg"

:: Standalone replay-buffer core
cmake --preset standalone-release && cmake --build --preset standalone-release && ctest --preset standalone-release --output-on-failure

:: Full SKSE64 plugin + Media Foundation NLE + Director CTest suite (Debug & Release)
cmake --preset skse-debug   && cmake --build --preset skse-debug   && ctest --preset skse-debug   --output-on-failure
cmake --preset skse-release && cmake --build --preset skse-release && ctest --preset skse-release --output-on-failure
```

### Standalone Camera Profile CLI

```powershell
.\build\skse-release\cinema_profiles.exe list
.\build\skse-release\cinema_profiles.exe copy .\profiles\dialogue.json my-scene "My scene" .\profiles\my-scene.json
.\build\skse-release\cinema_profiles.exe validate .\profiles\my-scene.json
```

---

## Roadmap: Tracks B–E

Full engineering specifications live in [TRACKS_B_TO_E_PLAN.md](documents/TRACKS_B_TO_E_PLAN.md) and [ROADMAP.md](ROADMAP.md):

- **Track B — Live NLE Audio Monitoring (`WASAPI Render`) [Completed]:** Real-time 48 kHz playback (`AudioPlaybackEngine` + `mix_timeline_pcm_window`) through Windows default audio output during `Space` / `1x L` NLE preview, honoring clip `Vol`, `Mute`, transition fades, and live **Monitor Audio** toggle + **Vol `0%–150%`** gain slider + zero-allocation stereo L/R level meter (`v0.1.1`).
- **Track C — Phase 1C Live Multi-Camera Actor Replay & View Monitor [Completed]:** Game update producer (`SKSE::TaskInterface`) -> lock-free `SpscQueue` -> `ReplayBuffer` capturing Player + up to 3 NPCs into binary `.screplay` v2; clickable **`[1]–[4]` Camera View buttons** on the Video Monitor with **`A: Cut & Continue`**, **`Live Cut`**, **`Shoot 3D`** (`FreeCameraState`), **`Link...`**, virtual FOV framing preview, and per-angle/crop MP4 export with continuous master audio.
- **Track D — Creator Finishing &amp; Exports Manager [Completed]:** In-panel **Rendered Exports Manager** (`Refresh`, `Open Exports Folder`, `Play`, two-step `Del`), synchronized **Master Fade-In/Out (`0.0s–3.0s`)** video + AAC audio curves, zero-dependency **Lower-Third Title Burn-In**, `1920x1200` (`16:10`) native resolution option, and `Ctrl+=`/`Ctrl+-`/`Ctrl+Wheel` timeline zoom.
- **Track E — Direct-Install &amp; Local MO2 Release Packaging [Completed]:** [`scripts/package_release.ps1`](scripts/package_release.ps1) validates all 4 CMake presets, runs `dumpbin` ABI/dependency hygiene checks (`3` SKSE exports, `13` inbox Windows DLLs), runs `--check-only`, and builds `out\releases\SkyrimCinema-v0.1.0-ae1.7.104.zip` + `SHA256SUMS.txt` (**zero `.pdb`**, **zero Nexus Mods**).

---

## Built &amp; Proven on Legacy Hardware — Engineering Point of Pride

Rather than requiring a flagship workstation, **Skyrim Cinema** is purpose-built for **quick, short-form video acquisition (`15s–120s`) and smooth in-game editing** and is engineered, benchmarked, and proven live on **Kirk Allen LaSalle's 2014-era desktop**:

| Component | Verified Reference Specification |
| --- | --- |
| **OS** | Windows 10 Pro 64-bit |
| **CPU** | Intel Core i5-4460 @ 3.20 GHz (Haswell, 22nm, 4 cores / 4 threads) |
| **RAM / Board** | 32.0 GB Dual-Channel DDR3 @ 780 MHz (`11-11-11-28`) · LENOVO |
| **GPU / Display** | NVIDIA GeForce GTX 1050 Ti (`4,095 MB` VRAM, ASUStek) · HP Z24x (`1920×1200 @ 59 Hz`, 16:10) |
| **Storage** | Samsung SSD 850 EVO 250 GB, 860 EVO 500 GB, 870 EVO 250 GB (SATA SSD) &amp; Voyager S3 USB SATA SSD |
| **Audio** | Realtek High Definition Audio (WASAPI Process Loopback + Shared Render) |

> **Why It Delivers World-Class Efficiency on Legacy Hardware:** Zero external FFmpeg binaries, zero screen-recorder duplication—just a `3`-slot DX11 staging ring (~`24 MiB`), fixed `7.14 MiB` 20-minute `.screplay` telemetry buffer, `960×540` coalesced GPU preview cache (~`2 MiB`), allocation-free bitmap lower-third burn-ins, and Windows inbox Media Foundation (`H.264` + `48 kHz AAC`). Verified live on this exact rig at **`0` dropped frames across `1,938` `1080p30` frames and `3,815,520` WASAPI game-audio frames** — and under **4-way simultaneous load** (`SkyrimSE.exe` DX11 + background `03:10.87` / `5,726`-frame ~`367.9 MiB` `1080p30+AAC` export + detached Pop-Out `[FWD 1x]` multi-cam monitor + live `48 kHz` WASAPI monitor audio)!

---

## Documentation &amp; Architecture

- [AGENTS.md](AGENTS.md) — Hardware envelope, measured efficiency budgets, and mandatory engineering guardrails for AI agents
- [User Guide](documents/USER_GUIDE.md) — End-user setup, hotkeys, 4-step studio workflow, UI manual, showcase gallery, and troubleshooting
- [Developer Guide](documents/DEVELOPER_GUIDE.md) — C++20 layered architecture diagrams, module map, efficiency analysis, threading &amp; COM/MF contracts, and testing guide
- [TRACKS_B_TO_E_PLAN.md](documents/TRACKS_B_TO_E_PLAN.md) — Detailed engineering execution plan (Tracks B–E, excluding Nexus Mods)
- [RD_ARCHITECTURE_DECISIONS.md](documents/RD_ARCHITECTURE_DECISIONS.md) — SKSE ABI, coordinate system contracts, SLERP math, thread ownership, and Legacy Hardware ADRs (`ADR-01`–`ADR-07`)
- [ROADMAP.md](ROADMAP.md) — Original staged filmmaking design specification &amp; milestone log
- [LICENSE](LICENSE) · [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) — MIT license and static dependency attributions (CommonLibSSE-NG, Dear ImGui, nlohmann/json, spdlog, fmt, rapidcsv)
