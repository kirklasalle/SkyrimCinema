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
8. [Upcoming Development (Tracks C–E)](#8-upcoming-development-tracks-c-e)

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
| **`skyrim_cinema_director`** | Pure NLE & studio domain logic (JSON/INI I/O, rig solver, `.screplay` v2) | `src/camera_profiles.cpp`, `src/camera_rig_solver.cpp`, `src/edit_sequence.cpp`, `src/hotkey_config.cpp`, `src/jkl_transport.cpp`, `src/key_conflicts.cpp`, `src/preflight.cpp`, `src/replay_file.cpp`, `src/scc_console.cpp`, `src/storage_budget.cpp` |
| **`skyrim_cinema_media`** | Windows Media Foundation (`mfplat`, `mfreadwrite`, `mfuuid`), WIC, DX11, WASAPI (`ole32`, `mmdevapi`) | `src/audio_capture.cpp`, `src/audio_playback.cpp`, `src/video_compositor.cpp`, `src/video_recorder.cpp`, `src/video_player.cpp`, `src/video_exporter.cpp` |
| **`SkyrimCinema`** (`SHARED`) | SKSE64 plugin DLL + CommonLibSSE-NG hooks + Dear ImGui UI (`BUILD_SKSE_PLUGIN=ON`) | `src/skse_plugin.cpp`, `src/dx11_overlay.cpp`, `src/skyrim_scene_bridge.cpp`, `src/director_ui.cpp`, `src/console_hook.cpp` |
| **`replay_buffer_tests`** & **`director_tests`** | Offline CTest suites covering core, NLE, MF H.264/AAC roundtrips, `.screplay` v2, and multi-cam export | `tests/replay_buffer_tests.cpp`, `tests/director_tests.cpp` |

### Compiler Discipline
- **Standard:** C++20 (`CXX_STANDARD 20`, `CXX_EXTENSIONS OFF`)
- **Warnings:** `/W4 /WX` (warnings treated as errors across all targets and presets)
- **Dependencies via `vcpkg` (`VCPKG_ROOT=D:\vcpkg`):** `imgui`, `nlohmann-json`, `spdlog`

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
4. **Win32 Keyboard & `ToUnicode` Text Input Routing:**
   - `dx11_overlay.cpp` installs a `WndProc` hook that translates `WM_KEYDOWN` / `WM_SYSKEYDOWN` scan/virtual codes via `ToUnicode` into `ImGuiIO::AddInputCharacter` while `DirectorUI` is visible, allowing seamless typing into every ImGui text input field while suppressing Skyrim's underlying `ControlMap` actions.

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

All 4 CMake presets live in [`../CMakePresets.json`](../CMakePresets.json) and require MSVC (`Visual Studio 2022 Build Tools`, amd64 environment) with `VCPKG_ROOT=D:\vcpkg`:

| Preset | Output Directory / Targets | Purpose |
| --- | --- | --- |
| **`skse-debug`** | `build/skse/` (`SkyrimCinema.dll` + Director & Media libs + tests) | Full SKSE plugin & debug symbols (`BUILD_SKSE_PLUGIN=ON`, `BUILD_DIRECTOR_TOOLS=ON`, `x64-windows-static`) |
| **`skse-release`** | `build/skse-release/` (`SkyrimCinema.dll` + Director & Media libs + tests) | Shipping `/O2` DLL copied to Skyrim SE & MO2 staging |
| **`standalone-debug`** | `build/` (`replay_buffer_tests`) | Standalone headless replay buffer tests without vcpkg/SKSE |
| **`standalone-release`** | `build/release/` (`replay_buffer_tests`) | Release standalone replay buffer tests |

### Build & Test Command Example (`cmd.exe`)
```bat
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" -arch=amd64 -host_arch=amd64
set "VCPKG_ROOT=D:\vcpkg"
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

### Preflight / In-Game Gate Verification
Run non-destructive preflight checks before launching Skyrim:
```bat
launch_and_test_skyrim_cinema.bat --check-only
```
Verified checks include SkyrimSE `1.7.104.0`, SKSE64 `2.3.1`, Address Library V5 (`versionlib-1-7-104-0.bin`), SHA-256 DLL match between build and live install, unit test execution, camera profile JSON validation, and Steam client status.

---

## 7. Engineering Efficiency Analysis & Legacy Hardware Budget

Every architectural subsystem in Skyrim Cinema is intentionally constrained to shine on **real-world legacy hardware** (**Kirk Allen LaSalle's verified test rig: Windows 10 Pro x64, Intel Core i5-4460 22nm Haswell 4C/4T @ 3.20 GHz, 32 GB DDR3 @ 780 MHz, Lenovo motherboard, NVIDIA GTX 1050 Ti 4,095 MB VRAM, HP Z24x `1920×1200 @ 59 Hz`, Samsung EVO SATA SSDs, Realtek HD Audio**)—and enforced for AI code analysis via [`../AGENTS.md`](../AGENTS.md):

| Subsystem | Measured Footprint / Design Choice | Why It Excels on `4C/4T` + `4 GB` VRAM |
| --- | --- | --- |
| **Capture Ring (`VideoRecorder`)** | 3-slot DX11 `ID3D11Texture2D` staging ring (~`24 MiB` @ `1080p`) + inbox MF H.264/AAC | Eliminates external OBS/FFmpeg process overhead; verified **`1,938` frames with `0` dropped frames** + **`3,815,520` WASAPI audio frames** @ `1080p30` |
| **Telemetry Buffer (`ReplayBuffer`)** | Fixed **`7,488,416` bytes (`~7.14 MiB`)** preallocated (`36,002` frames) + lock-free `SpscQueue<SceneFrame, 256>` | Zero heap allocations on Skyrim's game thread (`SKSE::TaskInterface::AddTask`) across 20 minutes @ `30 Hz` |
| **NLE Preview (`VideoPlayer`)** | Single coalesced worker thread + bounded `960×540` BGRA dynamic texture (~`2 MiB` VRAM) | Smooth scrub responsiveness without starving Skyrim SE's shared `4,095 MB` VRAM pool |
| **Live WASAPI Audio (`AudioPlaybackEngine`)** | Shared `100 ms` render buffer (`40 ms` = `1,920` frames lookahead) + `4`-take PCM LRU + zero-alloc atomic L/R peak telemetry (`compute_stereo_peak_levels`) | Near-zero latency `1x` monitoring with instant `Stop()+Reset()` silence, real-time dBFS bar, and bounded DDR3 RAM |
| **Offline Finishing (`VideoExporter`)** | Bounded crop decode (`std::min(1920, width * 2)`), allocation-free `5×7` glyph burn-in (`burn_title_overlay_rgba`), single-pass master fades | Fast short-take exports (`720p`, `1080p`, native `1920×1200` 16:10) on 4 logical CPU cores without external font libs |
| **4-Way Concurrent Execution (`SkyrimCinema_Concurrent_LongExport_PopOut_MultiCam.jpg`)** | Active Skyrim DX11 + background `03:10.87` (`5,726`-frame, ~`367.9 MiB`) H.264+AAC export + foreground `960×540` Pop-Out playback (`[FWD 1x]`) + live `48 kHz` WASAPI monitor | Proven live on Haswell 4C/4T + 4 GB GTX 1050 Ti: async MF workers + capped preview texture keep NLE review fluid even during multi-minute `1080p` encoding |

### Deployment & Track E Release Packaging (No Nexus Mods)
Run `scripts/package_release.ps1` to verify all 4 CMake presets, ABI hygiene, and bundle clean Direct Steam / local MO2 archives (`launch_and_test_skyrim_cinema.bat --check-only` automatically syncs both `SkyrimCinema.dll` and all `profiles\*.json` by SHA-256):
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\package_release.ps1 -Version "0.1.1"
```
- **ABI & Zero-Redistributable Gate (`dumpbin`):** Verified **3 SKSE exports only** (`SKSEPlugin_Load`, `SKSEPlugin_Query`, `SKSEPlugin_Version`) and **13 Windows inbox DLL dependents only** (`D3DCOMPILER_47`, `ole32`, `bcrypt`, `USER32`, `MFPlat`, `MFReadWrite`, `MMDevAPI`, `KERNEL32`, `GDI32`, `SHELL32`, `IMM32`, `dwmapi`, `VERSION`) with static `/MT` CRT and zero external codec/FFmpeg DLLs.
- **Generated Artifacts (`out\releases\`):**
  - `SkyrimCinema-v0.1.1-ae1.7.104.zip` (`Data\SKSE\Plugins\SkyrimCinema.dll`, `Data\SKSE\Plugins\SkyrimCinema\profiles\*.json`, `launch_and_test_skyrim_cinema.bat`, `README.md`, `documents\USER_GUIDE.md`, `LICENSE`, `THIRD_PARTY_NOTICES.md` — **zero `.pdb`** and **zero Nexus/Vortex/FOMOD files**)
  - `SHA256SUMS.txt` covering both the release `.zip` and `Data/SKSE/Plugins/SkyrimCinema.dll`

---

## 8. Roadmap Status (Tracks B–E & `v0.1.1`)

Architectural decisions are tracked in [`./RD_ARCHITECTURE_DECISIONS.md`](./RD_ARCHITECTURE_DECISIONS.md), and the detailed implementation schedule is maintained in [`./TRACKS_B_TO_E_PLAN.md`](./TRACKS_B_TO_E_PLAN.md):
- **Track B (Complete):** Live NLE Audio Monitoring via WASAPI Render + `v0.1.1` zero-allocation L/R stereo level meter (`current_peak_levels`).
- **Track C (Complete):** Phase 1C `.screplay` v2 actor telemetry (`SkyrimSceneBridge` + `ReplayCaptureSession`), live `FreeCameraState` rig driver (`CameraRigSolver`), and View Monitor multi-camera cutting (`[1]–[4]`, `A: Cut & Continue`, `Live Cut`, `Shoot 3D`, `Link...`, per-angle/crop export).
- **Track D (Complete):** Creator Finishing & Rendered Exports Manager (Master Fade-In/Out video+audio, lower-third title burn-in, `1920x1200` support, `Ctrl+=`/`Ctrl+-`/`Ctrl+Wheel` zoom, two-step Export delete).
- **Track E (Complete):** Direct-Install & Local MO2 Release Packaging Script (`scripts/package_release.ps1`, `dumpbin` ABI gate, `SkyrimCinema-v0.1.1-ae1.7.104.zip`, `SHA256SUMS.txt`, zero Nexus Mods).
