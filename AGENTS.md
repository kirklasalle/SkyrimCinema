# AGENTS.md — Engineering & Hardware Envelope Brief for AI Agency

> **Project:** Skyrim Cinema (`SkyrimCinema.dll`, Skyrim SE/AE `1.7.104.0` / SKSE64 `2.3.1` / DirectX 11)  
> **Project Lead:** Kirk Allen LaSalle  
> **Scope:** Quick, short-form in-game video acquisition (`15s–120s`) and clean non-destructive NLE finishing on real-world, legacy consumer hardware — with **zero external FFmpeg/codec redistributables**.

---

## 1. Verified Reference Test Machine (Point of Pride & Design Baseline)

All live captures, exports, WASAPI loopback/render tests, and NLE workflows in Skyrim Cinema are built and proven on this **2014-era 4-core / 4 GB VRAM workstation**:

| Component | Exact Reference Specification | Engineering Constraint Imposed |
| --- | --- | --- |
| **OS** | Windows 10 Pro 64-bit | Inbox Media Foundation (`mfplat`, `mfreadwrite`) + Win10 Process Loopback / Shared WASAPI Render only; no Win11-exclusive API assumptions |
| **CPU** | Intel Core i5-4460 @ 3.20 GHz (Haswell, 22nm, 4 cores / 4 threads) | Zero per-frame heap churn or busy-wait spinning; keep capture + ImGui overlay fast on `Present` while background threads share 4 logical CPUs |
| **RAM** | 32.0 GB Dual-Channel DDR3 @ 780 MHz (`11-11-11-28`) | Streaming/bounded caches (`4`-take audio LRU, single active MF reader pair); avoid full-timeline uncompressed frame hoarding |
| **Motherboard** | LENOVO | Legacy PCIe / DDR3 memory bandwidth discipline |
| **GPU / Display** | NVIDIA GeForce GTX 1050 Ti (4,095 MB VRAM, ASUStek) · HP Z24x (`1920×1200 @ 59 Hz`, 16:10) | **Strict 4 GB VRAM co-existence with Skyrim SE:** keep persistent GPU footprint ~26 MB (`3`-slot DX11 staging ring + single `960×540` preview texture) and support native `1920×1200` (`16:10`) cleanly |
| **Storage** | Samsung SSD 850 EVO 250 GB, 860 EVO 500 GB, 870 EVO 250 GB (SATA SSD), Voyager S3 SCSI USB (SATA) SSD | Sequential H.264 writes, atomic `.tmp` + rename writes (`.screplay` v2, `.ini`), synchronous `invalidate_file` before delete |
| **Audio** | Realtek High Definition Audio | Default 48 kHz shared-mode WASAPI loopback capture & render (`AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM \| AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY`) |

---

## 2. Observed Real-World Efficiency Proof (Measured on Reference Hardware)

Because Skyrim Cinema eliminates external screen-recorder duplication and avoids bloated third-party runtime stacks, the verified reference test machine achieved:

- **Zero Dropped Frames at `1080p @ 30fps` + 48 kHz AAC:** Live verification (`SkyrimCinemaExport_test2.mp4` from `take-0002.mp4`) recorded **`1,938` video frames encoded with `0` dropped frames** and **`3,815,520` WASAPI game-audio frames** muxed cleanly alongside `SkyrimSE.exe 1.7.104.0` on a 4C/4T Haswell i5-4460 and GTX 1050 Ti (4 GB VRAM). (`SkyrimCinemaExport (1).mp4` similarly recorded `1,090` frames with `0` dropped frames and `2,056,800` WASAPI audio frames.)
- **4-Way Concurrent In-Game Stress Proof (`SkyrimCinema_Concurrent_LongExport_PopOut_MultiCam.jpg`):** Proven running **simultaneously** inside `SkyrimSE.exe 1.7.104.0` on the i5-4460 + GTX 1050 Ti (4 GB VRAM) reference workstation without crashing or exhausting VRAM/CPU:
  1. Active live DX11 Skyrim gameplay viewport behind the overlay,
  2. Background **`VideoExporter`** actively rendering **`SkyrimCinemaExport_Long_test.mp4`** (`03:10.87` / `5,726` total frames, ~`367.9 MiB` estimated `1920×1080 @ 30fps` `Balanced 16 Mbps` + `AAC 48 kHz`, captured mid-render at `16%`, `Rendering frame 969 / 5726`) alongside Quick Finishing and the `Rendered Exports (2)` manager,
  3. Foreground detached, resizable **`Skyrim Cinema - Video Monitor`** actively playing back `take-0001` (`[CAM: wide 3D] PROGRAM: cut-1`, `[FWD 1x]` at `00:44.14 / 03:10.87`) with `Safe Guides` and `[1] wide *` / `[2] speaker-a` / `[3] speaker-b` / `[4] shoulder` + `Live Cut` / `Live Cam` / `Shoot 3D` / `Link...`, and
  4. Live **`AudioPlaybackEngine`** monitoring (`Monitor Audio` enabled, `Vol 100%`) through Windows 48 kHz WASAPI shared render.
- **Tiny Fixed Memory Budgets:**
  - **Phase 1C `.screplay` Ring (`ReplayBuffer`):** Fixed **`7,488,416` bytes (`~7.14 MiB`)** preallocated (`36,002` frames for 20 minutes @ 30 Hz), drained lock-free via `SpscQueue<SceneFrame, 256>`.
  - **DX11 GPU Footprint:** `3`-slot staging texture ring (~`24 MiB` at `1080p` BGRA) copying **before** ImGui overlay compositing + single `960×540` dynamic preview texture (~`2 MiB`).
  - **Live WASAPI NLE Monitor (`AudioPlaybackEngine`):** Bounded **`100 ms`** WASAPI buffer (`40 ms` queued target lookahead = `1,920` frames @ `48 kHz`) + `4`-take decoded PCM LRU cache with instant `Stop()` + `Reset()` flush on pause/shuttle/panel close.
  - **4-Core Crop & Title Efficiency:** Virtual camera crop decodes scale cleanly (`std::min(1920, width * 2)`) so `720p` quick exports don't waste CPU decoding full `1080p`, and lower-third titles render directly onto RGBA buffers via an allocation-free `5×7` bitmap glyph table (`burn_title_overlay_rgba`).

---

## 3. Mandatory AI Agent Analysis Checklist Before Any Change

Every AI agent analyzing, designing, or modifying code in this repository **MUST** evaluate its design against these constraints:

1. **Mission Fit (Quick & Short Acquisition + Basic Edit):**
   - Favor fast, low-overhead workflows (`15s–120s` takes, `720p`/`1080p`/`1920×1200 @ 30fps`, immediate `[1]–[4]` camera-button cutting via `A: Cut & Continue`, lightweight finishing) over heavyweight workstation bloat.
2. **Thread & Render-Loop Safety (`4C/4T` + DX11 `Present`):**
   - Never perform blocking file I/O, Media Foundation decoding/encoding, WASAPI calls, or sleeps on Skyrim's DX11 `Present` thread or Skyrim's main game update thread.
   - All `RE::` CommonLibSSE-NG calls MUST run strictly inside `SKSE::GetTaskInterface()->AddTask(...)` (`src/skyrim_scene_bridge.cpp`), never from `Present` or background workers, and never mutate game state from `skyrim_cinema_director` / `skyrim_cinema_media`.
3. **VRAM & File-Lock Discipline (`4 GB` GPU / Windows File Sharing):**
   - Keep GPU staging & preview allocations bounded and release DX11 resources cleanly in `on_resize_buffers()` / `shutdown()`.
   - Whenever deleting or renaming a media file, call synchronous `video_player_.invalidate_file(...)` and `audio_playback_.invalidate_file(...)` before `std::filesystem::remove` / `rename`.
4. **Build, ABI & Distribution Guardrails:**
   - All code must compile cleanly under MSVC **`/W4 /WX`** (C++20, static CRT `/MT`) and pass all 4 CMake presets (`standalone-debug`, `standalone-release`, `skse-debug`, `skse-release`).
   - Target runtime is strictly Skyrim SE/AE **`1.7.104.0`** (`SKSE64 2.3.1`, Address Library V5 `versionlib-1-7-104-0.bin`).
   - Distribution scope is strictly **Direct Steam Installation** and **Local Mod Organizer 2 Manual Archives** — **never** bundle, reference, or add Nexus Mods / Vortex / FOMOD metadata.
5. **Testing & Documentation Honesty:**
   - Add deterministic offline CTest coverage in `tests/director_tests.cpp` for any new feature, and verify `launch_and_test_skyrim_cinema.bat --check-only` without claiming live in-game verification until actually observed.
