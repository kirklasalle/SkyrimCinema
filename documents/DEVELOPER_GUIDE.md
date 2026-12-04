# Skyrim Cinema — Developer Guide

<p align="center">
  <img src="assets/architecture-diagram.jpg" alt="Skyrim Cinema 4-Layer C++20 System Architecture Diagram" width="100%" />
</p>

Technical architecture, build system, threading contracts, Windows Media Foundation / WASAPI internals, and test verification guide for **Skyrim Cinema** (`SkyrimCinema.dll`, C++20 / Skyrim SE `1.7.104.0` / SKSE64 `2.3.1`).

---

## Table of Contents

1. [System Architecture Overview](#1-system-architecture-overview)
2. [Module Map & Library Topology](#2-module-map--library-topology)
3. [Key Threading & Ownership Contracts](#3-key-threading--ownership-contracts)
4. [Live Audio Capture & NLE Playback Pipeline (Tracks A & B)](#4-live-audio-capture--nle-playback-pipeline-tracks-a--b)
5. [Build Presets & Toolchain Requirements](#5-build-presets--toolchain-requirements)
6. [Automated Unit Tests & Gate Verification](#6-automated-unit-tests--gate-verification)
7. [Deployment Packaging (Direct Steam & Local MO2)](#7-deployment-packaging-direct-steam--local-mo2)
8. [Roadmap Status (Tracks B–E & `v0.2.0`)](#8-roadmap-status-tracks-be--v020)

---

## 1. System Architecture Overview

**Skyrim Cinema** separates pure deterministic NLE/capture domain logic from Windows DX11/Media Foundation/WASAPI platform code and SKSE64 runtime hooks so that all business logic compiles and runs deterministically in headless offline CTest suites (`skyrim_cinema_director_tests`).

```mermaid
flowchart TB
    subgraph L1["Layer 1: SKSE64 Plugin & DX11 Overlay"]
        SKSE["skse_plugin.cpp<br/>SKSE 2.3.1 Entry & Lifecycle"]
        HOOK["dx11_overlay.cpp<br/>Present / ResizeBuffers Hook + ControlMap Scan"]
        WND["Win32 WndProc Hook<br/>ToUnicode Text Input + Hotkeys"]
        UI["DirectorUI<br/>Dear ImGui Tabs + Resizable Pop-out"]
    end

    subgraph L2["Layer 2: Live Capture & Playback Engine (skyrim_cinema_media)"]
        VREC["VideoRecorder<br/>ID3D11Texture2D Staging -> MF SinkWriter"]
        ACAP["GameAudioCapture<br/>WASAPI Process Loopback"]
        APLAY["AudioPlaybackEngine<br/>WASAPI Render + mix_timeline_pcm_window"]
        VPLAY["VideoPlayer<br/>Background Scrubbed BGRA Frame Cache"]
    end

    subgraph L3["Layer 3: Non-Destructive NLE Core (skyrim_cinema_director)"]
        SEQ["EditSequence / EditClip<br/>Cut, Split, Dup, Speed, Opacity, FX, Project JSON"]
        TR["JklTransport<br/>Dual Clock Shuttle (-4x..+4x) & In/Out"]
        RING["KeyframeRingBuffer<br/>Preallocated 36,000-Frame Ring"]
        CFG["CameraProfiles / HotkeyConfig / StorageBudget / SccConsole"]
    end

    subgraph L4["Layer 4: Offline Export & Safe File Storage"]
        VEXP["VideoExporter<br/>Frame + Mixed 48kHz AAC MP4 / PNG Exporter"]
        FS["Safe File Management<br/>Synchronous Cache Invalidation + Disk Hygiene"]
    end

    SKSE --> HOOK --> WND --> UI
    UI --> VREC
    UI --> ACAP
    UI --> APLAY
    UI --> VPLAY
    UI --> SEQ
    UI --> TR
    UI --> CFG
    UI --> VEXP
    VEXP --> FS
    VPLAY --> FS
    APLAY --> FS
```

---

## 2. Module Map & Library Topology

Defined in [`../CMakeLists.txt`](../CMakeLists.txt):

| Target | Visibility / Role | Key Sources |
| --- | --- | --- |
| **`skyrim_cinema_replay`** | `SceneFrame`, `ReplayBuffer` (36,002-frame ring, SLERP), `SpscQueue<T, N>` | `src/replay_buffer.cpp` |
| **`skyrim_cinema_director`** | Pure NLE, Camera Operator 35mm physics & studio domain logic (JSON/INI I/O, Shot Library & Keyframes, Resource Governor, VR SimulCam math, `.screplay` v2) | `src/camera_operator.cpp`, `src/camera_profiles.cpp`, `src/camera_rig_solver.cpp`, `src/dev_scenario.cpp`, `src/edit_sequence.cpp`, `src/hotkey_config.cpp`, `src/jkl_transport.cpp`, `src/key_conflicts.cpp`, `src/preflight.cpp`, `src/replay_file.cpp`, `src/resource_governor.cpp`, `src/scc_console.cpp`, `src/storage_budget.cpp`, `src/vr_simulcam.cpp` |
| **`skyrim_cinema_media`** | Windows Media Foundation (`mfplat`, `mfreadwrite`, `mfuuid`), WIC PNG stills, DX11, WASAPI (`ole32`, `mmdevapi`), single-pass float audio mixing + `-1 dBFS` peak normalization | `src/audio_capture.cpp`, `src/audio_playback.cpp`, `src/video_compositor.cpp`, `src/video_recorder.cpp`, `src/video_player.cpp`, `src/video_exporter.cpp` |
| **`SkyrimCinema`** (`SHARED`) | SKSE64 plugin DLL + CommonLibSSE-NG hooks (`ControlMap` suspension, `FreeCameraState`, `ImageSpace` DoF) + Dear ImGui 6-theme UI & 5-sub-tab Settings Hub (`BUILD_SKSE_PLUGIN=ON`) | `src/skse_plugin.cpp`, `src/dx11_overlay.cpp`, `src/skyrim_scene_bridge.cpp`, `src/director_ui.cpp`, `src/console_hook.cpp` |
| **`replay_buffer_tests`** & **`director_tests`** | Offline CTest suites (`23` suites in `director_tests`) covering core, NLE, 31-Shot Library, Keyframe Choreography, Resource Governor, ControlMap recovery, VR SimulCam, UI workspaces/themes, and Project-synced Export / Peak Normalization | `tests/replay_buffer_tests.cpp`, `tests/director_tests.cpp` |

### Compiler Discipline
- **Standard:** C++20 (`CXX_STANDARD 20`, `CXX_EXTENSIONS OFF`)
- **Warnings:** `/W4 /WX` (warnings treated as errors across all targets and presets)
- **Dependencies via `vcpkg` (`$env:VCPKG_ROOT`):** `imgui`, `nlohmann-json`, `rapidcsv`, `spdlog`

---

## 3. Key Threading & Ownership Contracts

### Render Thread vs Worker Threads
1. **Never block Skyrim's DX11 `Present` thread:** Video encoding (`VideoRecorder`), scrubbed preview decoding (`VideoPlayer`), live monitor audio rendering (`AudioPlaybackEngine`), and final timeline export (`VideoExporter`) all execute on dedicated background threads using lock-guarded double/LRU buffers and `std::condition_variable` wakeups.
2. **COM / Media Foundation Initialization:**
   - Every worker thread initializes COM cleanly (`CoInitializeEx(nullptr, COINIT_MULTITHREADED)`), handling `RPC_E_CHANGED_MODE` gracefully without unbalanced `CoUninitialize()`.
   - `MFStartup(MF_VERSION)` / `MFShutdown()` reference-counting is balanced around Media Foundation workers.
3. **Synchronous Cache Invalidation Before File Mutation (`Delete` / `Rename`):**
   - Windows holds read locks on open `IMFSourceReader` / file handles.
   - Before removing or renaming a take MP4 in `DirectorUI::delete_take_files`, both `VideoPlayer::invalidate_file(mp4_path)` and `AudioPlaybackEngine::invalidate_file(mp4_path)` wait on an acknowledgment generation counter (`invalidate_gen_` + `invalidate_cv_`) so worker threads guarantee all cached handles are released before `std::filesystem::remove()` / `rename()` runs.
4. **Win32 Keyboard, `ToUnicode` & Tick-Enforced `ControlMap` Suspension:**
   - `dx11_overlay.cpp` installs a `WndProc` hook that translates `WM_KEYDOWN` / `WM_SYSKEYDOWN` scan/virtual codes via `ToUnicode` into `ImGuiIO::AddInputCharacter` while `DirectorUI` is visible.
   - `SkyrimSceneBridge` saves `RE::ControlMap::data.enabledControls`, enforces `RE::ControlMap::ToggleControls(kSuspendControlMask, false)` + `ignoreKeyboardMouse = true` every game-thread tick while the panel or **Director's Blocking Mode (`Shift+F11`)** is active (avoiding Skyrim's hardcoded `F9` Quickload), and cleanly restores saved controls on exit.
5. **Dual Still Capture Paths (`VideoRecorder` / `VideoPlayer` -> WIC PNG):**
   - Record Live Monitor / Viewfinder screenshots capture pre-overlay DX11 backbuffers via `cam_thumb_staging_`; Edit (NLE) Video Monitor screenshots call `VideoPlayer::copy_current_frame()`. Both dispatch asynchronously to a background worker using atomic WIC PNG writes (`write_png_rgba_atomic`).

<p align="center">
  <img src="screenshots/SkyrimCinema_In-Game_Blocking_Cam1.jpg" alt="3D Camera Operator projection, wireframe props, post-capture icy-blue edge glow, and live Viewfinder rendering inside Skyrim SE" width="90%" />
</p>

---

## 4. Live Audio Capture & NLE Playback Pipeline (Tracks A & B)

### Recording Path (`GameAudioCapture` + `VideoRecorder`)
- Uses Windows 11 **WASAPI Process Loopback** (`ActivateAudioInterfaceAsync` with `AUDIOCLIENT_ACTIVATION_PARAMS` targeting `GetCurrentProcessId()`) to isolate Skyrim's own audio mix without capturing external desktop voices.
- Captured PCM frames are resampled/formatted to **`48 kHz` 16-bit stereo PCM** and interleaved into `VideoRecorder`'s Media Foundation `IMFSinkWriter` H.264 + AAC stream.

### Live NLE Monitoring Path (`AudioPlaybackEngine` — Track B)

```mermaid
sequenceDiagram
    participant UI as DirectorUI::render (DX11 Thread)
    participant ENG as AudioPlaybackEngine (Lock + CondVar)
    participant WRK as WASAPI Render Worker Thread
    participant MIX as mix_timeline_pcm_window

    UI->>ENG: update_playback_state(steady_1x_fwd, mode, playhead, vol, mute)
    ENG->>WRK: notify_one()
    alt Pause / Shuttle >1x / Reverse / Panel Closed
        WRK->>WRK: IAudioClient::Stop() + Reset() (Instant Silence)
    else Steady 1.0x Forward
        WRK->>MIX: Sample EditSequence window (40ms lookahead @ 48kHz)
        MIX-->>WRK: Mixed stereo int16 PCM (transitions + clip gain + master vol)
        WRK->>WRK: IAudioRenderClient::GetBuffer -> memcpy -> ReleaseBuffer
    end
```

Key design details (`include/skyrim_cinema/audio_playback.h`, `src/audio_playback.cpp`):
- **`mix_timeline_pcm_window(...)`**: Pure OS-independent mixing function tested offline in CTest. Samples `EditSequence::sample(t)` per frame at `48 kHz`, honoring clip `speed`, `source_in`, `volume`, `muted`, `fade_black`, `fade_white`, `dip_black`, `cross_dissolve` partner blending, and `master_volume` / `master_muted` with saturated `int16_t` clamping.
- **Zero-Glitch Drift & Seek Resync:** Maintains a 4-take LRU decoded PCM cache (`decode_mp4_audio_segment`). Any mode flip, timeline scrub, or drift exceeding `220 ms` flushes the WASAPI buffer (`Stop` + `Reset`) and snaps immediately to the UI playhead.
- **Hot-Swap Resilience:** Gracefully recovers from `AUDCLNT_E_DEVICE_INVALIDATED` if the Windows default audio output changes mid-session.

---

## 5. Build Presets & Toolchain Requirements

All 4 CMake presets live in [`../CMakePresets.json`](../CMakePresets.json) and require MSVC (`Visual Studio 2022 Build Tools`, amd64 environment) with `VCPKG_ROOT` pointing to your vcpkg checkout:

| Preset | Output Directory / Targets | Purpose |
| --- | --- | --- |
| **`skse-debug`** | `build/skse/` (`SkyrimCinema.dll` + Director & Media libs + tests) | Full SKSE plugin & debug symbols (`BUILD_SKSE_PLUGIN=ON`, `BUILD_DIRECTOR_TOOLS=ON`, `x64-windows-static`) |
| **`skse-release`** | `build/skse-release/` (`SkyrimCinema.dll` + Director & Media libs + tests) | Shipping `/O2` DLL copied to Skyrim SE & MO2 staging |
| **`standalone-debug`** | `build/` (`replay_buffer_tests`) | Standalone headless replay buffer tests without vcpkg/SKSE |
| **`standalone-release`** | `build/release/` (`replay_buffer_tests`) | Release standalone replay buffer tests |

### Build & Test Command Example (`cmd.exe`)
```bat
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" -arch=amd64 -host_arch=amd64
set "VCPKG_ROOT=C:\path\to\vcpkg"
cmake --preset skse-release
cmake --build --preset skse-release
ctest --preset skse-release --output-on-failure
```

Verify ABI exports and clean MSVC runtime dependencies before deploying:
```bat
dumpbin /exports /dependents build\skse-release\SkyrimCinema.dll
```

---

## 6. Automated Unit Tests & Gate Verification

### Offline Test Suites (`ctest`)
1. **`skyrim_cinema_core_tests`**: Frame validation, actor discontinuity handling, interpolation, 20-minute (`36,001`-frame) rolling ring buffer wraparound, SPSC snapshot queue.
2. **`skyrim_cinema_director_tests`**:
   - Built-in & custom camera profile persistence + snapshot/error checks
   - Capture preflight rules, timed/rolling clocks, finalization boundaries
   - Non-destructive trims, clip split/duplicate, reorder, `J/K/L` shuttle transport, INI settings persistence
   - Storage budget health gauges & 28-command `scc` console dispatcher
   - NLE transition sampling (`fade_black`, `fade_white`, `dip_black`, `cross_dissolve`, `wipe_left/right`), project JSON roundtrip, `ControlMap` key-conflict checks
   - Media Foundation H.264 MP4 encode, scrubbed frame decode, MP4/PNG sequence export
   - AAC `48 kHz` audio muxing, waveform peak extraction, mixed audio export, unique export filename incrementation
   - **`track_b_live_audio_playback_tests`**: `mix_timeline_pcm_window` ramp/dip/cross-dissolve gains, `2.0x` speed scaling, int16 saturation clamp, synchronous file invalidation, and clean worker thread shutdown.
   - **`track_c_screplay_v2_and_multicam_tests`**: `.screplay` v2 atomic binary write/probe/read & legacy `SCREPLAY1` detection, lock-free `ReplayCaptureSession` SPSC drain, `CameraRigSolver` pose & virtual FOV crop geometry, and multi-camera `VideoExporter` roundtrips (real B-cam angle `.mp4` + virtual crop + continuous master AAC audio).
   - **`track_d_creator_finishing_tests`**: `ExportConfig` INI persistence for finishing fields, allocation-free `burn_title_overlay_rgba` across positions `0–2`, and synchronized video + AAC audio Master Fade-In/Out on `16:10` export.
   - **`phase2_camera_operator_tests`**: 35mm focal-length math (`8mm–200mm`), Focus Pull / T-Stop ImageSpace mapping, camera rig movement & baseline reset, 3rd-person observer orbit, world-to-screen projection, and 3D wireframe prop generation.
   - **`phase3_lockoff_and_still_media_tests`**: 2-camera default roundtrips, custom camera label validation, 1–4 rig count bounds (5 rejected), Lock-Off input blocking + 3rd-person orbit preservation, atomic WIC PNG read/write/probe, `[IMG]` still timeline MP4 export, and empty `VideoPlayer::copy_current_frame()` guard.
   - **`dev_scenario_tests` & `phase3_shot_library_tests` & `phase4_keyframe_persistence_tests`**: Programmatic DEV Scenario validation, 31-shot Shot Library verification across all 5 categories, Player POV / `actor_b_pov` / `panorama_360` / Dutch Roll / `whip_snap` easing, and atomic `save_dev_scenario()` Keyframe Choreography round-trip.
   - **`resource_governor_tests` & `input_control_recovery_tests`**: DXGI Resource Governor hysteresis (`NORMAL` / `ELEVATED` / `CRITICAL`), `14`-column telemetry CSV formatting, `ControlSuspensionTracker` + watchdog healing + force-reset verification.
   - **`phase6_vr_simulcam_tests`**: Pure C++20 `VrSimulCamController` SLERP handheld smoothing, Gyro Horizon Leveling, tripod slot save/export, wrist-slate raycast, and `90 Hz` comfort budget.
   - **`ui_workspace_and_theme_persistence_tests` & `project_and_workflow_settings_tests` & `ui_pass3_export_audio_and_workspace_slots_tests`**: `[UI]`, `[Workspace]`, `[WorkspaceSlot0..2]`, `[Project]` (including 6-entry `record_recent_project` LRU), `[Workflow]`, `build_project_export_filename`, and `VideoExporter` `-1.0 dBFS` peak normalization + single-pass float fade verification.

### Preflight / In-Game Gate Verification
Run non-destructive preflight checks before launching Skyrim:
```bat
launch_and_test_skyrim_cinema.bat --check-only
```
Verified checks include SkyrimSE `1.7.104.0`, SKSE64 `2.3.1`, Address Library V5 (`versionlib-1-7-104-0.bin`), SHA-256 DLL match between build and live install, unit test execution, camera profile JSON validation, and Steam client status.

---

## 7. Engineering Efficiency Analysis & Legacy Hardware Budget

Every architectural subsystem in Skyrim Cinema is intentionally constrained to shine on **real-world legacy hardware** (**Kirk LaSalle's verified test rig: Windows 10 Pro x64, Intel Core i5-4460 22nm Haswell 4C/4T @ 3.20 GHz, 32 GB DDR3 @ 780 MHz, Lenovo motherboard, NVIDIA GTX 1050 Ti 4,095 MB VRAM, HP Z24x `1920×1200 @ 59 Hz`, Samsung EVO SATA SSDs, Realtek HD Audio**)—and enforced for AI code analysis via [`../AGENTS.md`](../AGENTS.md):

| Subsystem | Measured Footprint / Design Choice | Why It Excels on `4C/4T` + `4 GB` VRAM |
| --- | --- | --- |
| **Capture Ring (`VideoRecorder`)** | 3-slot DX11 `ID3D11Texture2D` staging ring (~`24 MiB` @ `1080p`) + inbox MF H.264/AAC | Eliminates external OBS/FFmpeg process overhead; verified **`1,938` frames with `0` dropped frames** + **`3,815,520` WASAPI audio frames** @ `1080p30` |
| **Telemetry Buffer (`ReplayBuffer`)** | Fixed **`7,488,416` bytes (`~7.14 MiB`)** preallocated (`36,002` frames) + lock-free `SpscQueue<SceneFrame, 256>` | Zero heap allocations on Skyrim's game thread (`SKSE::TaskInterface::AddTask`) across 20 minutes @ `30 Hz` |
| **NLE Preview (`VideoPlayer`)** | Single coalesced worker thread + bounded `960×540` BGRA dynamic texture (~`2 MiB` VRAM) | Smooth scrub responsiveness without starving Skyrim SE's shared `4,095 MB` VRAM pool |
| **Live WASAPI Audio (`AudioPlaybackEngine`)** | Shared `100 ms` render buffer (`40 ms` = `1,920` frames lookahead) + `4`-take PCM LRU + zero-alloc atomic L/R peak telemetry (`compute_stereo_peak_levels`) | Near-zero latency `1x` monitoring with instant `Stop()+Reset()` silence, real-time dBFS bar, and bounded DDR3 RAM |
| **Offline Finishing (`VideoExporter`)** | Bounded crop decode (`std::min(2160, height * 2)`), allocation-free `5×7` glyph burn-in (`burn_title_overlay_rgba`), single-pass master fades | Fast short-take exports (`720p`, `1080p`, native `1920×1200` 16:10) on 4 logical CPU cores without external font libs |
| **4-Way Concurrent Execution (`SkyrimCinema_Concurrent_LongExport_PopOut_MultiCam.jpg`)** | Active Skyrim DX11 + background `03:10.87` (`5,726`-frame, ~`367.9 MiB`) H.264+AAC export + foreground `960×540` Pop-Out playback (`[FWD 1x]`) + live `48 kHz` WASAPI monitor | Proven live on Haswell 4C/4T + 4 GB GTX 1050 Ti: async MF workers + capped preview texture keep NLE review fluid even during multi-minute `1080p` encoding |

### Deployment & Track E Release Packaging (No Nexus Mods)
Run `scripts/package_release.ps1` to verify all 4 CMake presets, ABI hygiene, and bundle clean Direct Steam / local MO2 archives (`launch_and_test_skyrim_cinema.bat` auto-detects Skyrim SE from Steam registry/`libraryfolders.vdf` or uses `SKYRIM_DIR`; `--check-only` verifies read-only):
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\package_release.ps1 -Version "0.4.0"
```
- **ABI & Zero-Redistributable Gate (`dumpbin`):** Verified **3 SKSE exports only** (`SKSEPlugin_Load`, `SKSEPlugin_Query`, `SKSEPlugin_Version`) and **13 Windows inbox DLL dependents only** (`D3DCOMPILER_47`, `ole32`, `bcrypt`, `USER32`, `MFPlat`, `MFReadWrite`, `MMDevAPI`, `KERNEL32`, `GDI32`, `SHELL32`, `IMM32`, `dwmapi`, `VERSION`) with static `/MT` CRT and zero external codec/FFmpeg DLLs.
- **Generated Artifacts (`out\releases\`):**
  - `SkyrimCinema-v0.4.0-ae1.7.104.zip` (`Data\SKSE\Plugins\SkyrimCinema.dll`, `Data\SKSE\Plugins\SkyrimCinema\profiles\*.json` + `profiles\shots\*.json`, `README.md`, `CHANGELOG.md`, `documents\USER_GUIDE.md`, `documents\OPERATOR_EDITOR_GUIDE.md`, `LICENSE`, `THIRD_PARTY_NOTICES.md` — **zero `.pdb`** and **zero Nexus/Vortex/FOMOD files**)
  - `SHA256SUMS.txt` covering both the release `.zip` and `Data/SKSE/Plugins/SkyrimCinema.dll`

---

## 8. Roadmap Status (Tracks B–E & `v0.4.0`)

Architectural decisions are tracked in [`./RD_ARCHITECTURE_DECISIONS.md`](./RD_ARCHITECTURE_DECISIONS.md), and the detailed implementation schedule is maintained in [`./TRACKS_B_TO_E_PLAN.md`](./TRACKS_B_TO_E_PLAN.md):
- **Track B (Complete):** Live NLE Audio Monitoring via WASAPI Render + zero-allocation L/R stereo level meter (`current_peak_levels`).
- **Track C (Complete):** Phase 1C `.screplay` v2 actor telemetry (`SkyrimSceneBridge` + `ReplayCaptureSession`), live `FreeCameraState` rig driver (`CameraRigSolver`), and View Monitor multi-camera cutting (`[1]–[4]`, `A: Cut & Continue`, `Live Cut`, `Shoot 3D`, `Link...`, per-angle/crop export).
- **Track D (Complete):** Creator Finishing & Rendered Exports Manager (Master Fade-In/Out video+audio, lower-third title burn-in, `1920x1200` support, `Ctrl+=`/`Ctrl+-`/`Ctrl+Wheel` zoom, two-step Export delete).
- **Track E (Complete):** Direct-Install & Local MO2 Release Packaging Script (`scripts/package_release.ps1`, `dumpbin` ABI gate, `SkyrimCinema-v0.4.0-ae1.7.104.zip`, `SHA256SUMS.txt`, zero Nexus Mods).
- **Phases 2–3C (`v0.2.0` — Complete):** Unified **Director's Blocking Mode** (`Live 3D Cam`, `Shift+F11`), `8mm–200mm` 35mm optical physics & Focus/T-Stop pulls, 3rd-Person Set Observer + wireframe props, Lock-Off (`L`), 2-camera defaults + editable labels, HUD-free & NLE WIC PNG stills, `Safe`/`Thirds`/`Golden` + `Rot 90°` framing guides, Browse Folder dialogs, and tick-enforced `ControlMap` suspension.
- **Phase 3–4 Foundations (`v0.3.0` — Complete):** 31-shot Cinematic Shot Library (`profiles/shots/*.json`), **Player POV (`1st/3rd Free`)** + real-time mid-take lens pulling, Lower-Third Broadcast Studio, Precision Resource Governor + `1 Hz` Stress Telemetry CSV (`scripts\analyze_stress_telemetry.ps1`), and `DevTest01_ZoomRackFocus`.
- **`v0.4.0` Studio Edition (Complete):** Cinema Dark Studio UI + 6 Studio Themes, 5-Sub-Tab Pro Settings & Project Hub (`New Project` folder scaffolder, Recent Projects LRU, 3 Named Workspace Slots, Workflow defaults), Project-informed Export + Master Audio Gain / `-1 dBFS` Peak Normalization, Auto-Fill Media Bin, Phase 4 **Keyframe Choreography Studio** (`custom_*.json`), and pure C++20 Phase 6 **Skyrim VR Handheld SimulCam** foundation (`vr_simulcam.h/.cpp`).
