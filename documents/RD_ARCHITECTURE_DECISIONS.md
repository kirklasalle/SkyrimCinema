# Skyrim Cinema — R&D Architecture Decisions (`ADR`)

This living Research & Development document records the resolved architectural decisions for Skyrim Cinema's non-mainstream, engine-specific, and experimental subsystems.

---

## ADR-01 (`NOV-01`): SKSE 2.3.1 & Address Library Format V5 ABI Contract

- **Target Runtime:** Steam Skyrim Special Edition / Anniversary Edition **`1.7.104.0`**, SKSE **`2.3.1`** (`skse64_1_7_104.dll`), Address Library Format **V5** (`versionlib-1-7-104-0.bin`).
- **Binary Verification:**
  - Inspected `out/bootstrap-test/manager/mods/Address Library 1.7.104/SKSE/Plugins/versionlib-1-7-104-0.bin` (`2,263,132` bytes): 96-byte V5 header (`format = 5`, `version = 1.7.104.0`, `executable = "SkyrimSE.exe"`, `pointerSize = 8`, `dataFormat = 0`, `addressCount = 565,759`) followed by `565,759 × 4`-byte dense RVA table (`96 + 565,759 * 4 = 2,263,132`).
  - Inspected `skse64_1_7_104.dll` strings confirming `SKSEPlugin_Version`, `Data\SKSE\Plugins\versionlib-%d-%d-%d-%d.bin`, and Address Library v5 compatibility checks.
  - Empirical ABI confirmation from live SKSE 2.3.1 plugins on `1.7.104.0`: `MCMHelper.dll` (confirmed loaded in `skse64.log` under runtime `01070680` / `1.7.104.0`) exports `SKSEPlugin_Version` with `versionIndependenceEx = 0x00000003` (`noStructUse | addressLibraryV5`), matching `SkyrimCinema.dll`'s `vIndEx = 0x00000003` and `compatibleVersions[0] = 0x01070680`.
- **Decisions:**
  1. Pin `Zzyxz/CommonLibSSE-NG` at commit `4e39be7a64dc397ac853bd60eabb848dbe1d468b` with `ENABLE_SKYRIM_AE=ON`, `ENABLE_SKYRIM_SE=OFF`, `ENABLE_SKYRIM_VR=OFF`, `SKSE_SUPPORT_XBYAK=OFF`.
  2. Retain `version.UsesAddressLibraryV5()`, `version.UsesNoStructs()`, and `version.CompatibleVersions({kSupportedRuntime})` (explicitly runtime-pinned to `1.7.104.0` during Gate 1B/1C). Keep `SKSEPlugin_Query` exporting `info->version = kPluginVersion.pack()`.
  3. **Exe-relative V5 preflight:** Before calling `SKSE::Init(skse)` (whose `IDDatabase::load()` calls `stl::report_and_fail()` / `TerminateProcess` on missing or corrupt files), resolve `Data/SKSE/Plugins/versionlib-1-7-104-0.bin` (and `AddressLibV2/` fallback) relative to the `SkyrimSE.exe` module path (`GetModuleFileNameW(nullptr, ...)`), validate the 96-byte V5 header and exact file size, and return `false` cleanly on mismatch.
  4. **Exception & Unicode boundary:** Wrap `SKSEPlugin_Load`, `SKSEPlugin_Query`, and `on_skse_message` in `try/catch (...)` so no C++ exception crosses an `extern "C"` DLL boundary. Write `SkyrimCinema.log` via a `CreateFileW`-backed `spdlog` sink so non-ANSI Windows usernames never fail `CP_ACP` conversion.
- **Live Verification Status (`2026-11-29`):** Gate 1B, Stage 1, and Stage 2 verified live on Steam Skyrim SE/AE `1.7.104.0` + SKSE `2.3.1` + Address Library V5 (`SkyrimCinema.log`, `skse64.log`), including DX11 swapchain capture, 48 kHz WASAPI audio capture/muxing (`take-0004.mp4`), NLE export (`SkyrimCinemaExport (1).mp4`), and clean `WM_CLOSE`/`WM_DESTROY` pre-unload worker shutdown.

---

## ADR-02 (`NOV-02`): `ReplayBuffer` Sampling Cadence & SLERP Interpolation

- **Invariants:**
  - `kRetention = 20 minutes` (`1,200,000,000 us`), `kMinSampleInterval = 33,333 us` (~30 Hz), `kMaxFrames = 36,002` (`7,488,416` bytes preallocated).
  - Mathematical proof of tight capacity bound: retaining at most 1 pre-window anchor frame guarantees $(N - 2) \cdot 33{,}333 \le 1{,}199{,}999{,}999 \implies N \le 36{,}002$.
- **Decisions:**
  1. **Keep `kMinSampleInterval = 33,333 us`:** Do not relax the buffer's minimum spacing. The Phase 1C Skyrim capture adapter **must** use a time-gated accumulator (`active_elapsed - last_recorded >= kMinSampleInterval`) rather than raw frame counting so 60/120/144 FPS or jittery frames never trigger `sample_too_soon` rejections.
  2. **Clean boundary & slot invariants:** Zero unused `actors[actor_count .. kMaxActors-1]` slots on `record()`, and clear `discontinuity_before = false` on interpolated output frames (`before.timestamp < timestamp < after.timestamp`) so teleports do not fire on every intermediate frame.
  3. **True SLERP:** Upgrade quaternion interpolation from pure NLERP to SLERP when `dot < 0.9995` (with shortest-arc hemisphere alignment and NLERP fallback for near-collinear quaternions `dot >= 0.9995`) to eliminate up to ~4.5° angular-velocity distortion on fast turns across 100 ms gaps.

---

## ADR-03 (`NOV-03`): Camera Profile Schema v1 Coordinate & Optics Contract

- **Decisions (Canonical Schema v1 Geometry Semantics):**
  1. **World Coordinate System:** Right-handed Z-up Skyrim game units (`1.0` unit $\approx 1.428\text{ cm}$), where `+X` is right, `+Y` is forward, `+Z` is up.
  2. **Rotation Convention (`rotation_degrees`):** `[pitch_x, roll_y, yaw_z]` in degrees, applied in intrinsic/NetImmerse XYZ order matching `RE::NiMatrix3::SetEulerAnglesXYZ(x_rad, y_rad, z_rad)` (`R_x * R_y * R_z`). Note that in Skyrim, yaw is rotation around `+Z`, pitch around `+X`, and roll around `+Y`.
  3. **Field of View (`fov_degrees`):** Horizontal FOV in degrees (`[1.0, 179.0]`), matching `RE::PlayerCamera::worldFOV` / `fDefaultWorldFOV:Display`.
  4. **Domain Bounds:** Finite `double`-validated bounds prior to `float` narrowing: `offset` components within `[-1,000,000, +1,000,000]` game units; `rotation_degrees` components within `[-360.0, +360.0]`.
  5. **Text & Identifier Hygiene:** Profile/rig/take/camera IDs use strict `[a-z0-9_-]{1,64}`. Text fields (`name`, `role`, `notes`) require valid UTF-8 and disallow ESC (`0x1B`), NUL (`0x00`), DEL (`0x7F`), and unexpected control characters.

---

## ADR-04 (`NOV-04`): Gate 1B Desktop Isolation & Probe Contract

- **Root Cause of Automation Blocker:** Mod Organizer 2.5.2 (`src/spawn.cpp`) spawns USVFS-hooked children with `CREATE_BREAKAWAY_FROM_JOB`. Restricted automation sessions running inside a Windows Job Object with `LimitFlags = 0x00002000` (`JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`) and no breakaway flags fail deterministically with Win32 `ERROR_ACCESS_DENIED (5)`.
- **Decisions:**
  1. `cinema_isolation_probe.exe` must explicitly verify `GetModuleHandleW(L"usvfs_x64.dll") != nullptr` before writing any marker, and roll back the save marker if writing the verification report fails.
  2. `out/bootstrap-test/` remains strictly local and git-ignored (`/out/`). Because it contains 13.56 GB of copied base-game assets and local path manifests, **never** commit, archive, or redistribute `out/bootstrap-test/`.

---

## ADR-05 (`NOV-05`): Phase 1C Concurrency & Phase 1D Animation / World Archive Strategy

- **Phase 1C Thread-Ownership Model:**
  - **Game Update Thread (Producer):** Captures validated actor/scene snapshots on the safe game update path, gates cadence at `>= 33,333 us`, and pushes plain POD `SceneFrame` values into a fixed-capacity lock-free single-producer/single-consumer queue (`SpscQueue<SceneFrame, Capacity>`).
  - **Recorder/Worker Thread (Consumer):** Drains `SpscQueue` into `ReplayBuffer` and handles chunked binary take serialization. Neither `ReplayBuffer` nor disk I/O ever touches Skyrim objects or runs on the render loop.
  - **DX11 / ImGui Render Thread:** Reads immutable snapshots only; never mutates `TESObjectREFR` / `Actor` state directly.
- **Phase 1D Animation Fidelity Strategy (Two-Tier Hybrid R&D Gate):**
  - **Tier A (Graph Variables & Events — First Spike):** Record `BSAnimationGraphEvent` triggers and key `BShkbAnimationGraph` float/int/bool variables (~80–120 B/actor/frame) to test idle/walk/run/turn alignment.
  - **Tier B (Sampled Bone Pose Chunks — Fidelity Escalation):** If Tier A exhibits unacceptable blend/IK/combat/ragdoll desync during Phase 1D measurements, escalate to keyframed skeleton bone-pose capture (`NiNode` / `hkbCharacter` local transforms) stored in versioned, Zstandard-compressed seekable binary chunks (~400 MB raw -> estimated ~30–80 MB compressed per 4-actor 20-minute take at 30 Hz).
- **Reproducible World Archive Scope:** Remains an R&D track beyond Phase 1–3; never treat uncaptured/unloaded cells as faithfully reconstructed without explicit world-state checkpoints and mod manifests.

---

## ADR-06 (`NOV-06`): Embedded Media Foundation Micro NLE, WASAPI Process Loopback & Distribution Scope

- **Zero-Redistributable Codec Pipeline:**
  - Rather than shipping FFmpeg binaries or external GP/LGPL codec packs inside Skyrim plugins, all video capture (`IMFSinkWriter`, `MFVideoFormat_H264` hardware with software fallback), video scrubbing (`IMFSourceReader`, `MFVideoFormat_RGB32`), audio muxing (`MFAudioFormat_AAC` @ 48 kHz stereo), waveform peak extraction, and lossless `.png` sequences (WIC) use inbox Windows Media Foundation APIs.
- **Process-Isolated Game Audio (`GameAudioCapture`):**
  - Uses Win10 2004+ / Win11 `ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, ...)` with `PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE` targeting `GetCurrentProcessId()`, isolating Skyrim audio cleanly without capturing desktop voice chat, browsers, or system notifications.
- **Synchronous File-Lock Hygiene & Pre-Unload Shutdown:**
  - Deleting an actively previewed take synchronously waits (`invalidate_file`) until both `VideoPlayer`'s decoder thread and `AudioPlaybackEngine`'s WASAPI audio cache release any open handles before `std::filesystem::remove`.
  - Window subclassing handles `WM_CLOSE` and `WM_DESTROY` (`shutdown_overlay_resources`) so active takes finalize cleanly and all background threads join **before** `DLL_PROCESS_DETACH` loader-lock constraints apply.
- **Live WASAPI NLE Audio Monitoring (`AudioPlaybackEngine` — Track B):**
  - Uses shared-mode WASAPI render (`IMMDeviceEnumerator::GetDefaultAudioEndpoint(eRender, eConsole)`, `48 kHz` 16-bit stereo PCM with `AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY`) fed by a dedicated background thread caching up to 4 decoded takes and mixing timeline frames (`mix_timeline_pcm_window`) strictly during steady `1.0x` forward playback (`Space` or single `L`).
  - Flushes the render ring buffer (`IAudioClient::Stop` + `Reset`) instantaneously on pause, reverse, fast-shuttle (`> 1x`), scrubbing/drift (`> 220 ms`), panel close, or shutdown, and recovers cleanly from `AUDCLNT_E_DEVICE_INVALIDATED`.
- **Phase 1C `.screplay` v2 & Multi-Camera NLE (`SkyrimSceneBridge`, `CameraRigSolver` — Track C):**
  - Captures Player + up to 3 nearest loaded actors at `>= 33,333 us` via `SKSE::TaskInterface::AddTask` -> lock-free `SpscQueue<SceneFrame, 256>` -> atomic binary `.screplay` v2 (`"SCRP2\0\0\0"`) alongside `<take-id>.sctake.json`.
  - Resolves setup rig poses into Skyrim `RE::FreeCameraState` on demand and equips the NLE View Monitor with clickable camera switcher buttons (`[1]–[4]`), `A: Cut & Continue`, `Live Cut`, `Shoot 3D`, and `Link...`, rendering either dedicated per-angle `.mp4` files (`<take>__<cam>.mp4`) or 16:9 virtual FOV framing crops (`compute_virtual_camera_crop`) with continuous master audio.
- **Distribution Scope & Verified Binary Hygiene (Track E — No Nexus Mods):**
  - Public GitHub repository (`GitHub Releases`) supporting Direct Steam (`1.7.104.0`) installs and manual local Mod Organizer 2 archives (`documents/TRACKS_B_TO_E_PLAN.md`). Nexus Mods, Vortex, and Nexus FOMOD installers are intentionally excluded.
  - `scripts/package_release.ps1` enforces all 4 CMake preset builds (`/W4 /WX`), all offline CTest suites, `launch_and_test_skyrim_cinema.bat --check-only`, and a `dumpbin /exports /dependents` ABI audit verifying **exact 3 SKSE exports** (`SKSEPlugin_Load`, `SKSEPlugin_Query`, `SKSEPlugin_Version`) and **13 Windows inbox DLL dependents only** (zero dynamic CRT `MSVCP140`/`VCRUNTIME140` and zero FFmpeg binaries), outputting `out\releases\SkyrimCinema-v0.2.0-ae1.7.104.zip` (`README.md`, `CHANGELOG.md`, `USER_GUIDE.md`, `OPERATOR_EDITOR_GUIDE.md`, `LICENSE`, `THIRD_PARTY_NOTICES.md`, `SkyrimCinema.dll`, 7 profiles, zero `.pdb`) + `SHA256SUMS.txt`.

---

## ADR-07 (`NOV-07`): Legacy Hardware Baseline, Efficiency Envelope & 3-Audience Standard

- **Verified Reference Test Rig (Kirk LaSalle):**
  - **OS:** Windows 10 Pro 64-bit
  - **CPU:** Intel Core i5-4460 @ 3.20 GHz (Haswell, 22nm, 4 cores / 4 threads)
  - **RAM / Board:** 32.0 GB Dual-Channel DDR3 @ 780 MHz (`11-11-11-28`) on LENOVO motherboard
  - **GPU / VRAM / Display:** NVIDIA GeForce GTX 1050 Ti (4,095 MB VRAM, ASUStek) · HP Z24x (`1920×1200 @ 59 Hz`, 16:10)
  - **Storage & Audio:** Samsung SSD 850 EVO 250 GB, 860 EVO 500 GB, 870 EVO 250 GB (SATA SSD) & Voyager S3 USB SATA SSD · Realtek High Definition Audio
- **Design Decisions & Novel Efficiencies:**
  1. **Short-Form Acquisition Focus:** Skyrim Cinema targets quick, short in-game takes (`15s–120s`) and rapid non-destructive cutting/finishing rather than multi-hour raw capture marathons. `720p`, `1080p` (`Balanced 16 Mbps @ 30fps`), and native `1920×1200` (`16:10`) co-exist inside `4 GB` VRAM alongside Skyrim AE, proven live at **`0` dropped frames across `1,938` frames** and `3,815,520` WASAPI audio frames (`SkyrimCinemaExport_test2.mp4`).
  2. **4-Way Concurrent Execution Envelope Proven Live (`SkyrimCinema_Concurrent_LongExport_PopOut_MultiCam.jpg`):** Even on a 4C/4T i5-4460 and `4,095 MB` GTX 1050 Ti, locking preview textures to `960×540` (~`2 MiB`) and isolating `VideoExporter` + `AudioPlaybackEngine` + `VideoPlayer` off Skyrim's `Present` thread enabled simultaneous: (a) live Skyrim DX11 rendering, (b) background Media Foundation encode of **`SkyrimCinemaExport_Long_test.mp4`** (`03:10.87`, `5,726` frames, ~`367.9 MiB` estimated `1080p30+AAC`, captured at `16%` / frame `969`), (c) foreground detached resizable **Pop-Out Video Monitor** (`[FWD 1x]`, `Safe Guides`, `[1] wide *`..`[4] shoulder`, `Live Cut`, `Shoot 3D`, `Link...`), and (d) live `48 kHz` WASAPI audio monitoring (`Vol 100%`).
  3. **Fixed Memory & Zero-Dependency Finishing:** `ReplayBuffer` uses a fixed `7,488,416`-byte ring; `VideoPlayer` caps preview textures at `960×540`; `AudioPlaybackEngine` holds a 4-take PCM LRU and `40 ms` render lookahead; `burn_title_overlay_rgba` draws crisp lower-third pills via an embedded 5×7 glyph table with zero external font libraries.
  4. **Bounded Crop Decode:** Virtual camera FOV crop decodes scale with export size (`std::min(1920, width * 2)`) to avoid wasting Haswell 4-core CPU budget on `720p` quick exports.
  5. **3-Audience Baseline Policy (Users, Developers & AI Agency):** All future code, tests, documentation, and AI agent analysis (`AGENTS.md`) must preserve and measure against this legacy hardware envelope as an explicit engineering standard.

---

## ADR-08 (`NOV-08`): Director's Blocking Mode, 35mm Optical Physics, WIC Still Pipeline & `ControlMap` Suspension (`v0.2.0`)

- **Control Suspension Boundary (`SkyrimSceneBridge`):**
  - Setting `RE::ControlMap::data.ignoreKeyboardMouse = true` alone is insufficient while `RE::PlayerCamera::ToggleFreeCameraMode` runs, and `VK_F9` is hardcoded in Skyrim's `ControlMap` as Quickload even with `Shift` held.
  - **Decision:** Move Director's Blocking Mode (`Live 3D Cam`) shortcut to **`Shift+F11`**, save `enabledControls` once on activation, call `RE::ControlMap::ToggleControls(kSuspendControlMask, false)` (all `UEFlag` bits except `kConsole`) alongside `ignoreKeyboardMouse = true`, re-enforce every SKSE game-thread tick while Blocking Mode or panel input is active, and restore saved controls symmetrically on exit/shutdown.
- **Master Toggle State Machine (`DirectorUI` + `dx11_overlay`):**
  - Treat **Director's Blocking Mode (`Live 3D Cam`)** as the single master state governing both blocking input suspension and screen-edge icy-blue/white glow (`render_live_cam_edge_glow` rendered post-backbuffer capture). `Esc` and `Shift+F8` toggle between the Director NLE panel and unobstructed flying while Blocking Mode is ON, and return directly to Skyrim gameplay once Blocking Mode is toggled OFF.
- **35mm Lens Physics & Set Observer (`camera_operator.h/.cpp`):**
  - Model full-frame horizontal FOV against prime focal-length detents (`8mm–200mm`, clamped cleanly to safe Skyrim `worldFOV` bounds) and drive Skyrim `ImageSpaceModifierInstanceDOF` parameters from aperture T-stops (`f/1.4–f/16`), subject distance (Auto-Focus or manual `Shift+Ctrl+F + Scroll`), and focal length.
  - Project world camera poses cleanly via `WorldProjectionMatrix` into Dear ImGui 3D wireframe props (`amber` active rig, `magenta` focal plane, `cyan` frustum) during 3rd-Person Set Observer (`F`), supporting per-slot `Lock Off (L)` (actor-relative vs. `Tripod World Lock`).
- **Inbox WIC PNG Still Capture & Timeline Stills (`video_compositor.cpp`, `video_player.cpp`):**
  - Record pre-overlay DX11 swapchain screenshots (`Record` / `Viewfinder`) or decoded NLE frames (`VideoPlayer::copy_current_frame()`) asynchronously via inbox Windows Imaging Component (`windowscodecs.lib`) atomic writes (`screencapture-NNN.png`). Still assets integrate directly into Takes, Media Bin (`[IMG]`), and Timeline `V1` as trimmable `4.0s` clips decoded and rendered by `VideoExporter`.
