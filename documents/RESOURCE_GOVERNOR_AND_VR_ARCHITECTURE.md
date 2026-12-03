<p align="center">
  <img src="assets/resource-governor-banner.jpg" alt="Skyrim Cinema Precision Resource Governor & VR SimulCam Observatory Banner" width="100%" />
</p>

# Skyrim Cinema — Precision Resource Governor, 5-Tier Modlist Stress Plan & VR SimulCam Architecture

**Author & Project Lead:** **Kirk LaSalle**  
**Target Baseline (`v0.2.0`):** Skyrim SE/AE `1.7.104.0` · SKSE64 `2.3.1` · Address Library V5 · C++20 (`/W4 /WX`, static `/MT`)  
**VR Horizon (`Phase 6`):** Skyrim VR `1.4.15.0` · SKSEVR `2.0.12` · VR Address Library · OpenVR `IVROverlay`  
**Execution Status:** **Engineering Blueprint — `SkyrimCinema.dll` remains frozen for live DEV Scenario Runner testing (`scripts\run_dev_scenario.bat`); implementation starts immediately after live test sign-off.**

---

## Executive Architectural Thesis

Unlike passive screenshot tools or camera mods, **Skyrim Cinema** captures real-time backbuffers, isolates 48 kHz process audio, runs interactive GPU preview playback, writes `.screplay v2` motion telemetry, and encodes H.264+AAC MP4s **simultaneously inside the same OS process (`SkyrimSE.exe`) that is already fighting to sustain gameplay under heavy mod loads**.

Because those two workloads compete for identical GPU VRAM, PCIe readback bandwidth, CPU threads, and disk I/O queues, surviving **`+30` → `+100` → `+500` → `+1,000` → `+5,000` mods**—and unlocking rock-solid **90 Hz (`11.1 ms`) Skyrim VR** comfort—depends on **precision closed-loop resource governance**:

1. **Zero-Idle / Hysteretic VRAM Budgeting:** Hold **0 MiB** of Skyrim Cinema DX11 buffers while closed/idle, monitor live Windows DXGI video-memory headroom every second, and degrade buffer footprint gracefully when massive 4K parallax + Community Shaders/ENB modlists cross `85%`–`92%` VRAM utilization.
2. **Gameplay-First Thread & I/O Priorities:** Protect DX11 `Present`, Skyrim's `SKSE::TaskInterface` game thread, and `48 kHz` WASAPI Pro Audio first; relegate asynchronous `VideoExporter` encoding and waveform scans strictly to `THREAD_PRIORITY_BELOW_NORMAL`, `THREAD_MODE_BACKGROUND_BEGIN` disk I/O priority, and FPS-aware frame yielding.
3. **Zero-Allocation Crowded-City Hot Paths & Streaming Export Buffers:** Eliminate per-tick heap allocations during crowded city NPC scans (`150+` `highActorHandles`) and stream export audio windows instead of materializing full takes into RAM.
4. **Hook & Input Co-Existence Across 100+ Co-Loaded SKSE DLLs:** Isolate ImGui state + DX11 pipeline state blocks around overlay draws and apply strictly delta-masked `ControlMap` flags.
5. **VR Two-Stage `90 Hz` "Handheld SimulCam":** Leverage our already-proven `.screplay v2` (`7.14 MiB`) ring so live gameplay runs at full `90 Hz` with **zero second camera pass**, then let directors step back into their recorded scene holding a stabilized **6-DOF 35mm cinema camera** in their right hand and an OpenVR **`IVROverlay`** wrist viewfinder in their left.

---

## 1. Precision Resource Governor (Implementation Blueprint)

<p align="center">
  <img src="assets/resource-governor-architecture.png" alt="Precision Resource Governor Topology, OS Thread Priorities, and 5-Tier Modlist Stress Envelope" width="100%" />
</p>

```mermaid
flowchart TB
  DX["IDXGIAdapter3::QueryVideoMemoryInfo<br/>(1 Hz Off-Thread Poll)"] --> EVAL["ResourceGovernor::evaluate()"]
  PRES["DX11 Present Frame Timer<br/>(EMA & p99 Frame Time ms)"] --> EVAL
  EVAL -->|"< 85% VRAM · Frame <= 20ms"| P0["Pressure::normal<br/>3-Slot Staging · 960x540 Preview · 0ms Yield"]
  EVAL -->|"85%..92% VRAM or 20..28ms"| P1["Pressure::elevated<br/>3-Slot Staging · 640x360 Preview · 2ms Export Yield"]
  EVAL -->|">= 92% VRAM or > 28ms"| P2["Pressure::critical<br/>2-Slot Staging · Skip New Alloc · 4ms Export Yield + UI Badge"]
```

### 1.1 Pure Domain Module (`include/skyrim_cinema/resource_governor.h` & `src/resource_governor.cpp`)

Keeping pressure classification, hysteresis, and yield arithmetic inside `skyrim_cinema_director` (completely decoupled from Windows/D3D11/SKSE handles) keeps every rule deterministically unit-testable in offline CTest runs:

```cpp
namespace skyrim_cinema {

enum class ResourcePressure : std::uint8_t {
  normal   = 0,  // VRAM < 85% and Present EMA <= 20.0 ms
  elevated = 1,  // VRAM 85%..92% or Present EMA 20.0..28.0 ms
  critical = 2   // VRAM >= 92% or Present EMA > 28.0 ms
};

struct ResourceSample {
  std::uint64_t vram_usage_bytes{0};
  std::uint64_t vram_budget_bytes{0};
  double present_frame_ms{16.67};
  bool hardware_h264_active{true};
};

struct GovernorPolicy {
  ResourcePressure pressure{ResourcePressure::normal};
  int target_staging_slots{3};          // 3 (normal/elevated) -> 2 (critical)
  int preview_max_width{960};           // 960 (normal) -> 640 (elevated/critical)
  int preview_max_height{540};          // 540 (normal) -> 360 (elevated/critical)
  int exporter_yield_ms{0};             // 0 ms -> 2 ms -> 4 ms per exported frame
  bool allow_new_gpu_alloc{true};       // false in critical when idle/non-recording
  double vram_ratio{0.0};
};

class ResourceGovernor {
public:
  // Updates smoothed Present frame time and transitions tiers with 3% downward
  // hysteresis (e.g., critical >= 92% enters, <= 89% exits) to prevent thrash.
  [[nodiscard]] GovernorPolicy evaluate(const ResourceSample& sample) noexcept;
  [[nodiscard]] ResourcePressure current_pressure() const noexcept;
};

} // namespace skyrim_cinema
```

### 1.2 Exact Integration Touchpoints in Existing C++ Subsystems

| Subsystem & Verified Existing File/Symbol | Current Behavior (`v0.2.0`) | Planned Precision Governor Upgrade (Post-Live-Test) |
|---|---|---|
| **Staging Ring Lifecycle**<br>[video_recorder.cpp](file:///d:/Projects/GameDevelopment/Skyrim_cinema/src/video_recorder.cpp#L626-L731)<br>`VideoRecorder::capture_dx11_backbuffer`, `release_staging_textures` | Allocates `3` DX11 staging textures during capture and releases on `on_resize_buffers` / `stop`. | Keep strictly **0 MiB** staging textures whenever not actively recording; dynamically accept `policy.target_staging_slots` (`3` vs `2` when `ResourcePressure::critical`) before lazy creation; query `IDXGIAdapter3` off the `Present` hot path (`1 Hz` background poll). |
| **Hardware MFT Verification**<br>[video_recorder.cpp](file:///d:/Projects/GameDevelopment/Skyrim_cinema/src/video_recorder.cpp#L91-L93)<br>`MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS` | Requests hardware MFT silently during `create_h264_sink_writer`. | Inspect the active sink writer transform attributes and expose a clear **`HW ASIC (NVENC/AMF/QSV)` vs `CPU Fallback`** status indicator in *Settings* + telemetry CSV so `+500–5,000`-mod users immediately spot software fallback. |
| **Background Export Scheduling & Streaming Audio**<br>[video_exporter.cpp](file:///d:/Projects/GameDevelopment/Skyrim_cinema/src/video_exporter.cpp#L43-L270)<br>`ClipAudioSpan::pcm_48k_stereo`, `VideoExporter::worker_main` | Spawns background worker at default OS thread priority and loads decoded clip PCM buffers into `ClipAudioSpan::pcm_48k_stereo`. | Set `SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL)` + `SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN)` (disk I/O prioritization so texture streaming never stalls); sleep `policy.exporter_yield_ms` per frame; stream PCM in bounded **`2.0s` sliding chunks** instead of holding full take PCM vectors. |
| **WASAPI Pro Audio Priority**<br>[audio_playback.cpp](file:///d:/Projects/GameDevelopment/Skyrim_cinema/src/audio_playback.cpp#L580)<br>`AudioPlaybackEngine::worker_loop` | Runs shared-mode `100 ms` WASAPI loop with `4`-take LRU at default priority. | Register the monitor worker via `AvSetMmThreadCharacteristicsW(L"Pro Audio", ...)` (`Avrt.dll` inbox Windows DLL) and revert cleanly on shutdown so cell loads cannot stutter live `48 kHz` audio monitoring. |
| **Zero-Alloc Crowded-City Actor Scan**<br>[skyrim_scene_bridge.cpp](file:///d:/Projects/GameDevelopment/Skyrim_cinema/src/skyrim_scene_bridge.cpp#L403-L429)<br>`proc->highActorHandles` scan | Allocates `std::vector<ActorDistPair> nearby` + `meta_names` and runs full `std::sort` on game thread. | Replace with preallocated scratch arrays (`reserve(256)` owned by `SkyrimSceneBridge`), gate scans cleanly to `30 Hz`, and use `std::partial_sort` selecting only the **top 3 nearest actors** in linear-ish time with zero heap allocations on `+1,000` mod crowded cities. |
| **Delta `ControlMap` & DX11 State Hygiene**<br>[skyrim_scene_bridge.cpp](file:///d:/Projects/GameDevelopment/Skyrim_cinema/src/skyrim_scene_bridge.cpp#L103-L135) & [dx11_overlay.cpp](file:///d:/Projects/GameDevelopment/Skyrim_cinema/src/dx11_overlay.cpp) | Saves full `ToggleControls` / `ignoreKeyboardMouse` mask and restores saved values on release. | Track exact bits cleared by Skyrim Cinema (`cinema_cleared_mask_`) and restore *only* those delta bits on resume (preserving sibling mod control locks), isolate a dedicated `ImGuiContext*`, and push/pop DX11 `OMSetRenderTargets` / blend / depth-stencil / rasterizer states around overlay draws cleanly beside ENB / Community Shaders / ReShade. |
| **Governor CTest Suite**<br>`tests/director_tests.cpp` | Covers core director modules across 14 offline suites. | Add deterministic **`resource_governor_tests`** verifying 3% downward hysteresis, critical 2-slot downgrade at `92%+`, export yield escalation, and recovery back to `normal` below `89%`. |

---

## 2. 5-Tier Modlist Stress-Testing Protocol (`+30` to `+5,000` Mods)

To validate scalability rigorously before claiming compatibility on massive lists, we extend [run_dev_scenario.bat](file:///d:/Projects/GameDevelopment/Skyrim_cinema/scripts/run_dev_scenario.bat) and `launch_and_test_skyrim_cinema.bat` with an opt-in `--stress-telemetry` mode that writes a structured CSV row **every `1.0s`** into `out\stress-reports\<tier>_<timestamp>.csv` (outside git):

```csv
elapsed_s,tier_tag,vram_used_mib,vram_budget_mib,pressure_tier,present_p50_ms,present_p95_ms,present_p99_ms,task_avg_us,working_set_mib,encoder_q_depth,dropped_frames,wasapi_underruns,hw_mft
```

### Standardized MO2 Profile Matrix

| Stress Tier | Target Mod Count | Representative Load Composition | Primary Failure Modes Tested | Quantitative Pass / Fail Gate |
|---|---:|---|---|---|
| **Tier 0 — Reference Baseline** | `0` mods | Stock Steam Skyrim SE/AE `1.7.104.0` + SKSE64 `2.3.1` + Address Library V5 | Clean baseline regression, audio mux sync, DEV Scenario smoothstep timing | `0` dropped frames across `45s+` @ `1080p30`, `0` WASAPI underruns, `<= 0.5 ms` `Present` overhead |
| **Tier 1 — Hook & Input Peers** | **`+30` mods** | SkyUI, MCM Helper, ENB / Community Shaders + ReShade, SmoothCam, True Directional Movement, Photo Mode, PrintScreen | DX11 `Present`/`ResizeBuffers` hook chains, `ImGuiContext*` leaks, `ControlMap` key fighting, `Shift+F8`/`Shift+F11` responsiveness | `0` black-screen/flicker on `Alt+Tab`, `0` lost ENB/CS post passes, `CLEAN` `KeyConflictEngine` audit |
| **Tier 2 — Dense City & 4K Surface Load** | **`+100` mods** | 2K/4K architecture/armor textures, Populated Cities, LightForge / SAM, Whiterun/Solitude exteriors (`80–150+` actors) | Crowded `highActorHandles` sort spikes, 4 GB VRAM saturation (`88–95%`), Blocking Mode + Pose mod handoff | Game-thread `AddTask` `< 250 us`, zero stutter during `Shift+F6` start, clean `elevated`/`critical` VRAM downgrade |
| **Tier 3 — Heavy CPU Physics & Script Content** | **`+500` mods** | HDT-SMP cloth/hair physics, SPID NPC distribution, DynDOLOD 3 + 3D tree LODs, heavy combat script mods | 4C/4T thread starvation between physics/Papyrus and simultaneous background `VideoExporter` H.264 render | Background export maintains gameplay `p99` `Present` delta `<= 1.5 ms` via `BELOW_NORMAL` + FPS-yield; zero audio clicks |
| **Tier 4 — Mega-List & Synthetic Exhaustion** | **`+1,000` to `+5,000` mods** | Wabbajack-scale ESM/ESL (`254` ESM+ESP + up to `4,096` ESLs) + synthetic VRAM allocator (`94–96%` budget lock) & `200` dummy actors | Virtual file table overhead, `95%+` VRAM survival during simultaneous 4-way load, `30`-minute endurance & clean `WM_CLOSE` exit | `0` CTDs across `30` min session, `<= 1.5 ms` p99 frame delta while idle/recording, graceful `[VRAM TIGHT]` protection with zero dangling COM/DX11 handles on exit |

> **Synthetic Torture Mode (Dev Reproducibility on 4-Core Machine):** Installing 5,000 manual mods on every build iteration isn't practical—so an opt-in `SKYRIM_CINEMA_STRESS_SYNTHETIC` flag for CTest / live harness can simulate `95%` VRAM occupancy + `200`-actor arrays + concurrent export contention deterministically inside our preflight suite before full external mega-list passes.

---

## 3. Skyrim Cinema VR (`Phase 6 — Handheld SimulCam Edition`) Architecture

<p align="center">
  <img src="assets/vr-simulcam-architecture.png" alt="Skyrim Cinema VR Handheld SimulCam Two-Stage 90 Hz Architecture" width="100%" />
</p>

Skyrim VR (*VRIK*, *HIGGS*, *PLANCK*) is arguably the most tactile filmmaking stage imaginable—if **and only if** it respects VR's uncompromising **`90 Hz` (`11.1 ms` per frame)** motion-to-photon comfort law. Trying to bolt a heavy second stereo viewport onto live combat guarantees reprojection and motion sickness.

Instead, **Skyrim Cinema VR** turns our **already-implemented `.screplay v2` engine** into a two-stage **Handheld SimulCam** pipeline inspired by real virtual-production stages (*The Mandalorian* / *Avatar* simulcam workflows):

### 3.1 Multi-Runtime Binary & Build Strategy (`CommonLibSSE-NG`)
1. **CMake Preset (`skse-vr-release` / `skse-vr-debug`):** Add VR presets targeting **`SkyrimVR.exe 1.4.15.0`**, **`SKSEVR 2.0.12`**, and the **VR Address Library**, sharing **`100%`** of `skyrim_cinema_director` and `skyrim_cinema_media` unchanged.
2. **Runtime Branching (`REL::Module::IsVR()`):** Isolate VR player/HMD/controller hooks inside `src/vr_simulcam_bridge.cpp`, leaving flatscreen `1.7.104.0` completely zero-overhead.

### 3.2 Diegetic OpenVR Interface (`IVROverlay` + `IVRSystem`)
- **Zero-HMD-Removal Operation:** Standard DX11 desktop ImGui windows sit off in 2D screen edges invisible inside a VR headset. Rendering Dear ImGui to an offscreen DX11 texture and submitting it to **OpenVR `IVROverlay`** attaches a sharp, legible **Director's Slate** either cleanly onto the creator's **left forearm/wrist** (alongside *VRIK*) or docked in world space at arm's reach, clickable with right-hand trigger raycasts.
- **No Stereo UI Bloat:** `IVROverlay` composites directly in SteamVR's compositor with sharp text readability and negligible GPU tax.

### 3.3 The Two-Stage "Handheld SimulCam" Experience
1. **Stage A — Act & Play Live at Locked `90 Hz`:**
   - Fight a dragon, converse in The Bannered Mare, or ride across Whiterun plains naturally in full `90 Hz` VR (`0` extra cameras rendering).
   - Our lock-free `SpscQueue` silently logs `Player + 3 NPCs` at `30 Hz` into the **`7.14 MiB` `.screplay v2`** ring alongside `48 kHz` WASAPI game audio.
2. **Stage B — Step Into Your Recorded Scene Holding a Real 35mm Cinema Camera:**
   - Trigger **VR Director SimulCam Mode**: the scene replays your recorded actors in full scale around you in stereoscopic 3D.
   - **Right Controller = Physical 35mm Camera Handle:** Hold a tracked 3D wireframe camera with glowing cyan FOV frustum & magenta focal plane directly in your hand. A tunable **Steadicam SLERP filter + Gyro Horizon Level** strips natural wrist jitter into silky theatrical handheld / dolly motion.
   - **Left Controller = Wrist Viewfinder & Optics:** Thumbstick/grip scrolls our 11 calibrated **`8mm–200mm` 35mm prime detents** and **`Focus Pull`** while checking live `16:9` `Safe` / `Thirds` / rotated `Golden` guides on your wrist slate!
   - **Drop Physical Tripods (`[1]`–`[4]`):** Physically crouch beside a tavern hearth or hold the controller overhead for a crane angle, squeeze trigger to drop locked virtual tripods around the room, and export an **unwarped, stabilized `1080p30/60` flat 16:9 `.mp4`** master (never raw HMD eye-mirror distortion).

### 3.4 Phased VR Delivery Milestones

| Milestone | Scope | Verification Gate |
|---|---|---|
| **VR-M1 · CMake + ABI** | Add `skse-vr-release` preset, `openvr_api` late/safe bindings, `REL::Module::IsVR()` boot path. | `SkyrimVR 1.4.15.0` loads `SkyrimCinema.dll` cleanly with `0` crashes & passing CTest parity. |
| **VR-M2 · `IVROverlay` Wrist Slate** | Offscreen ImGui render target bound to OpenVR wrist/world overlay quad + trigger raycast. | Legible slate readable on Quest/Index/Vive without desktop monitor fallback. |
| **VR-M3 · 6-DOF Handheld SimulCam** | Right-hand tracked 35mm camera pose, SLERP horizon leveling, wrist `8–200mm` optical pulls + 3D tripods. | Smooth wrist tracking + zero `90 Hz` HMD reprojection spikes during `.screplay v2` actor playback. |
| **VR-M4 · Unwarped 16:9 Print Export** | Capture virtual camera view cleanly into pre-ImGui DX11 ring & Media Foundation H.264+AAC MP4. | Crisp 16:9 flat cinema export produced entirely inside Skyrim VR without OBS eye-mirror crops. |

---

## 4. Agreed Implementation Sequence (Starting After Your Live Test)

1. **Right Now (Untouched Binary for Live Validation):** Test the newly built DEV Scenario Runner live via `.\scripts\run_dev_scenario.bat` (`demo_01` + `demo_02`) so our Phase 4 foundation is proven in-game cleanly before altering C++.
2. **Step Next — Precision Resource Governor + `--stress-telemetry`:** Implement `ResourceGovernor`, Idle-Zero VRAM reclaim, `IDXGIAdapter3` watchdog, `BELOW_NORMAL` / `MMCSS` thread priorities, FPS-aware exporter yield, zero-alloc Top-3 actor scan, delta `ControlMap` bitmask, and DX11 state isolation—verified by CTest + the 5-Tier Stress Harness (`Tier 0` → `Tier 4`).
3. **Then Complete Phase 4 Splines & Presets** on top of the hardened runtime.
4. **Then Launch `VR-M1`–`VR-M4` (Skyrim Cinema VR — Handheld SimulCam Edition).**

---

**Related Specifications:** [README.md](../README.md) · [AGENTS.md](../AGENTS.md) · [MARKET_COMPETITIVE_ANALYSIS.md](MARKET_COMPETITIVE_ANALYSIS.md) · [DEVELOPER_GUIDE.md](DEVELOPER_GUIDE.md) · [RD_ARCHITECTURE_DECISIONS.md](RD_ARCHITECTURE_DECISIONS.md)
