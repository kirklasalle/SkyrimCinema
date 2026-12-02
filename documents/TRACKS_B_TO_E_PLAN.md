# Skyrim Cinema — Engineering Plan: Tracks B–E

**Status:** Tracks B–E & Phases 2–3C Complete (`v0.2.0` Public Release Ready)  
**Target Runtime:** Steam Skyrim Special Edition / Anniversary Edition `1.7.104.0` · SKSE64 `2.3.1` · Address Library Format V5  
**Distribution Scope:** Public GitHub repository (`GitHub Releases`), Direct Steam Installation, and Local Mod Organizer 2 Manual Archive Import.  
**Explicit Exclusion:** **Nexus Mods**, Vortex NMM installers, and Nexus FOMOD metadata are **not** supported or bundled.

---

## Baseline Already Verified Live in Skyrim (`1.7.104.0`)

Before Tracks B–E begin, the following foundation is built cleanly under MSVC `/W4 /WX`, passing all CTest suites across 4 CMake presets (`standalone-debug`, `standalone-release`, `skse-debug`, `skse-release`), and verified in-game (`SkyrimCinemaExport.mp4` + `SkyrimCinemaExport (1).mp4`):

- **DX11 Swapchain Capture (`VideoRecorder`):** 3-slot non-blocking staging ring copying clean backbuffers *before* ImGui overlay compositing into Hardware/Software Media Foundation H.264 `.mp4` (`Shift+F6` Start, `Shift+F7` Pause/Resume, `Shift+F10` Stop).
- **WASAPI Game-Only Audio Capture (`GameAudioCapture`):** Windows 10/11 Process Loopback (`VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK` + `PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE`) capturing 48 kHz 16-bit stereo PCM isolated to Skyrim's PID, muxed to `MFAudioFormat_AAC` inside the recorded `.mp4`.
- **Embedded 3-Pane Micro NLE (`DirectorUI`, `VideoPlayer`, `VideoExporter`):** Media Bin with drag-and-drop, inline safe `Del` (`Confirm Delete` / `Cancel`), inline label `Ren`, and Windows Explorer `Folder` launcher; GPU Monitor with Source/Program view, J/K/L shuttle transport, 16:9 safe guides, S/M/L sizing, and floating Pop-Out window; real extracted `A1 AUD` waveform peaks; 7 transitions (`Cut`, `Fade Black`, `Fade White`, `Cross Dissolve`, `Dip Black`, `Wipe Left`, `Wipe Right`); `.scproj.json` project save/load; and audio-mixed MP4 / PNG-sequence export with non-clobbering auto-numbering (`Name (1).mp4`).
- **Safety & Diagnostics:** Live `RE::ControlMap` 56-binding key-conflict scanner, `StorageBudget` monitor (`[LOW STORAGE]` / `[STORAGE FULL]` auto-partial stop), 28 `scc` console commands (`scchelp`, `scckeys`), synchronous `IMFSourceReader` file invalidation on delete, and clean `WM_CLOSE`/`WM_DESTROY` worker shutdown prior to `DLL_PROCESS_DETACH`.

---

## Track B — Live NLE Audio Monitoring (`WASAPI Render`) [COMPLETED]

**Goal:** Hear timeline audio during live NLE playback inside Skyrim before exporting.  
**Implemented:** `AudioPlaybackEngine` (`include/skyrim_cinema/audio_playback.h`, `src/audio_playback.cpp`), `DirectorUI` live audio transport sync + Monitor Audio toggle & Vol slider (`0%–150%`), synchronous file invalidation alongside `VideoPlayer`, and `track_b_live_audio_playback_tests` in `tests/director_tests.cpp`.

### Architecture
1. **`AudioPlaybackEngine` (`include/skyrim_cinema/audio_playback.h`, `src/audio_playback.cpp`):**
   - Opens default Windows audio render device via `IMMDeviceEnumerator::GetDefaultAudioEndpoint(eRender, eConsole)` and `IAudioClient` in shared mode (`48,000 Hz`, 2ch, 16-bit PCM) with `AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY`.
   - Consumes mixed PCM slices produced from cached `[source_in, source_out)` clip segments matching current `EditSequence` edits (`volume`, `muted`, and transition gain curves).
2. **Transport Synchronization:**
   - Audition audio cleanly during **`1x` forward playback** (`Space` or single `L` tap in Source or Program mode).
   - Automatically silence/flush audio ring buffer on pause (`K`), reverse (`J`), fast-shuttle (`> 1x`), single-frame stepping (`-1F`/`+1F`), ruler scrubbing, panel close (`Esc`/`Shift+F8`), or `DirectorUI::shutdown()`.
3. **NLE Monitor Controls:**
   - Compact **Master Monitor Volume** slider and **Mute Monitor** toggle alongside Safe Guides in the Video Monitor toolbar.

### Verification Gate
- Offline unit tests in `director_tests` validating real-time mixer slice alignment across clip boundaries, muted clips, and `Cross Dissolve` overlaps, plus safe non-fatal handling if no render endpoint is present in headless environments.
- Live desktop verification playing back `take-0004.mp4` (`H.264+AAC`) inside the **Edit (NLE)** monitor with audible Skyrim sound locked within <= 1 video frame.

---

## Track C — Phase 1C Live Multi-Camera Actor & Scene Replay (`RE::Actor` Capture) [COMPLETED]

**Goal:** Capture true 3D actor trajectories alongside video/audio so post-take editing can switch between `wide`, `speaker-a`, `speaker-b`, and `shoulder` camera angles cleanly in the View Monitor.  
**Implemented:** Binary `.screplay` v2 serialization & `ReplayCaptureSession` (`include/skyrim_cinema/replay_file.h`, `src/replay_file.cpp`), `CameraRigSolver` (`include/skyrim_cinema/camera_rig_solver.h`, `src/camera_rig_solver.cpp`), `SkyrimSceneBridge` SKSE game-thread task producer & `FreeCameraState` override (`src/skyrim_scene_bridge.h/.cpp`), View Monitor camera buttons (`[1]–[4]`), `A: Cut & Continue`, `Live Cut`, `Shoot 3D`, `Link...`, `VideoPlayer`/`VideoExporter` per-angle MP4 & FOV crop rendering, and `track_c_screplay_v2_and_multicam_tests` in `tests/director_tests.cpp`.

### Architecture (Strictly Conforming to `ADR-02` & `ADR-05`)
1. **Game Update Thread Producer:**
   - Hook/sample safely on the game update boundary using a microsecond accumulator gated at **`>= 33,333 us` (~30 Hz)**.
   - Capture up to `kMaxActors = 4` (Player + up to 3 nearest/selected NPCs within loaded cell): `RE::NiPoint3` world position, normalized quaternion derived from `RE::NiMatrix3`, `FormID` / location ID, and `discontinuity_before` flag on cell change or fast-travel/teleport.
   - Push plain POD `SceneFrame` values across lock-free **`SpscQueue<SceneFrame, 256>`** (zero locks or disk I/O on the game thread).
2. **Background `ReplayBuffer` & Binary `.screplay` v2 Storage:**
   - Dedicated worker drains `SpscQueue` into `ReplayBuffer` (rolling 20-minute window, max `36,002` frames, true quaternion SLERP interpolation) and writes versioned binary chunks into `<take-id>.screplay` alongside the `.mp4` and `.sctake.json`.
3. **Post-Take Rig Switching & Free-Camera Review (`RE::PlayerCamera` Adapter):**
   - Load saved `.screplay` v2 frames back into `DirectorUI` replay mode, resolve `CameraProfile` anchors (`scene_origin`, `player`, `actor_a`, `actor_b`) + rig offsets/FOV/motion (`fixed`, `follow`, `dolly`, `orbit`), and drive `RE::PlayerCamera` cleanly during take preview or re-rendering from alternative camera rigs (`1:wide`, `2:speaker-a`, `3:speaker-b`, `4:shoulder`).

### Verification Gate
- **Milestone C1:** 60-second single-actor live capture and replay fidelity check (`position error < 1.0 unit`, `rotation error < 0.5 deg`, zero CTD across save/load transitions).
- **Milestone C2:** 4-actor dialogue scene capture, `.screplay` v2 reload across game restarts, and multi-rig camera switch preview.

---

## Track D — NLE Creator Polish & Export Management [COMPLETED]

**Goal:** Complete creator-facing timeline productivity, quick short-clip finishing, and export file management inside Skyrim (tailored to legacy 4-core / 4 GB VRAM hardware as well as modern PCs).  
**Implemented:** `ExportConfig` INI persistence for `MasterFadeInSec` / `MasterFadeOutSec` / `TitleText` / `TitleDurationSec` / `TitlePosition`, allocation-free `burn_title_overlay_rgba` 5x7 pixel-font lower-third generator in `video_compositor`, synchronized audio+video master fade envelopes & 16:10 `1920x1200` export resolution support, `Ctrl+=`/`Ctrl+-`/`Ctrl+Wheel` timeline zoom, **Rendered Exports Manager** table inside `DirectorUI`'s Export tab (`Refresh`, `Open Exports Folder`, `Play`, safe two-step `Del` cleanup), and `track_d_creator_finishing_tests` in `tests/director_tests.cpp`.

### Architecture
1. **Exports Management Panel (`Export` Tab):**
   - List rendered exports in `Outputs` folder with duration, resolution/audio badge, file size, `Open Folder`, and two-step **`Del` -> `Confirm`** cleanup (matching Media Bin safety).
2. **Timeline & Audio Finishing:**
   - Keyboard timeline zoom (`Ctrl+=` / `Ctrl+-`) and mouse-wheel zoom over `TimelineCanvasScroll`.
   - Master **Fade-In** / **Fade-Out** video & audio sliders (`0.0s–3.0s`) and simple **Music/Dialogue Auto-Ducking** threshold control on export.
   - Lightweight RGBA **Title / Lower-Third Burn-In** text & backdrop generator composited directly in [`video_compositor.h`](../include/skyrim_cinema/video_compositor.h).

### Verification Gate
- Offline CTest coverage in `director_tests` asserting exported fade-in/out audio envelopes and RGBA lower-third pixel bounds across 720p/1080p renders.

---

## Track E — Direct-Install & Local Mod Manager Release Packaging (No Nexus Mods) [COMPLETED]

**Goal:** Repeatable, verifiable offline release bundles for direct Steam installs and local Mod Organizer 2 users — intentionally omitting Nexus Mods and Nexus FOMOD infrastructure.  
**Implemented & Verified:** [`scripts/package_release.ps1`](../scripts/package_release.ps1) validates all 4 CMake presets (`/W4 /WX`), asserts via `dumpbin` that `SkyrimCinema.dll` exports strictly `SKSEPlugin_Load`, `SKSEPlugin_Query`, `SKSEPlugin_Version` with inbox Windows DLLs only (zero dynamic CRT/FFmpeg), executes `launch_and_test_skyrim_cinema.bat --check-only` (8/8 read-only checks), stages zero-`.pdb` / zero-FOMOD files, and outputs `out\releases\SkyrimCinema-v0.2.0-ae1.7.104.zip` + `out\releases\SHA256SUMS.txt`.

### Architecture
1. **Release Packaging Script (`scripts/package_release.ps1`):**
   - Runs all 4 CMake preset builds (`/W4 /WX`), full CTest suites, `dumpbin /exports /dependents` dependency audit, and `launch_and_test_skyrim_cinema.bat --check-only`.
   - Generates `out\releases\SkyrimCinema-v<version>-ae1.7.104.zip` containing:
     - `Data\SKSE\Plugins\SkyrimCinema.dll` (strictly Release binary, **zero `.pdb`**)
     - `Data\SKSE\Plugins\SkyrimCinema\profiles\*.json` (built-in 2-camera defaults + custom sample)
     - `README.md`, `CHANGELOG.md`, `documents\USER_GUIDE.md`, `documents\OPERATOR_EDITOR_GUIDE.md`, `LICENSE`, `THIRD_PARTY_NOTICES.md`
   - Generates `SHA256SUMS.txt` alongside the archive for integrity verification.
2. **Supported Install Paths:**
   - **Direct Steam SE/AE Folder:** Extract into Skyrim root or sync via included batch utility.
   - **Mod Organizer 2 (Local Manual Archive):** Install `.zip` directly via MO2's *Install a new mod from an archive* (`Data` structure pre-aligned, no FOMOD scripts required).
   - **Explicitly Unsupported:** Nexus Mods upload manifests, Vortex extension wrappers, and Nexus update APIs are excluded permanently by design.

---

## Phases 2–3C (`v0.2.0`) — Director's Blocking Mode, 35mm Lenses & Still Stills [COMPLETED]

- **Director's Blocking Mode (`Live 3D Cam`, `Shift+F11`):** Framed studio toggle card with icy-blue/white screen-edge glow, `Esc`/`Shift+F8` seamless toggle between panel and full-screen flying, 3rd-Person Set Observer + 3D wireframe cinema camera props, Camera Lock-Off (`L`), Tripod World Lock, and tick-enforced `RE::ControlMap::ToggleControls` gameplay suspension (`F9` Quickload eliminated).
- **35mm Optical Physics (`camera_operator.h/.cpp`):** Real `8mm–200mm` prime detents (`Shift+Ctrl+Z + Scroll`), Focus Pull (`Shift+Ctrl+F + Scroll`), and T-Stop pulls (`Shift+Ctrl+V + Scroll`, `f/1.4`–`f/16`) mapped onto Skyrim ImageSpace DoF/exposure.
- **Acquisition & Finishing Upgrades:** Built-in profiles streamlined to 2 cameras (`Camera 1`, `Camera 2`) with editable `Camera Label` + `+ Add Cam`/`- Remove Cam` (`1–4`); resizable Record Live Monitor + collapsible Takes pane; HUD-free & NLE Video Monitor WIC PNG `Screenshot` capture (`4.0s` V1 stills); `Safe`, `Thirds`, and `Golden` (`Rot 0/90/180/270`) framing guides; Win32 Browse Folder pickers; and hover tooltips.

## Phase 4 (Upcoming) — Keyframed Camera & Lens Choreography (`A → B → C`)

- Save multi-keyframe camera sweeps, whip pans, eased dolly/crane moves, and synchronized focal-length / focus pulls inside custom `profiles\*.json` setups and timeline keyframes.
