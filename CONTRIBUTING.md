# Contributing to Skyrim Cinema

Thank you for your interest in contributing to **Skyrim Cinema**! Because `SkyrimCinema.dll` runs directly inside Skyrim SE's DX11 render loop alongside legacy 4-core / 4 GB VRAM hardware, all changes must respect strict performance, thread-safety, and distribution boundaries.

## Quick Onboarding

Read [`AGENTS.md`](AGENTS.md) and [`documents/DEVELOPER_GUIDE.md`](documents/DEVELOPER_GUIDE.md) before making code changes.

### Toolchain Prerequisites (Windows x64)
- **Visual Studio 2022 Build Tools** (x64 MSVC C++20 toolset)
- **CMake 3.21+** and **Ninja**
- **vcpkg** with `VCPKG_ROOT` set to your local vcpkg checkout (manifest dependencies in [`vcpkg.json`](vcpkg.json): `imgui`, `nlohmann-json`, `rapidcsv`, `spdlog`)
- **Windows 10 (2004+) or Windows 11 SDK** (needed for WASAPI Process Loopback headers)

## Mandatory Engineering Guardrails

1. **Compiler & ABI Hygiene (`/W4 /WX` + Static `/MT`):**
   - Zero compiler warnings across all 4 CMake presets: `standalone-debug`, `standalone-release`, `skse-debug`, `skse-release`.
   - Zero dynamic CRT dependencies (`MSVCP140`, `VCRUNTIME140`) and zero external codec/FFmpeg redistributables — inbox Windows Media Foundation, WIC, DX11, and WASAPI only.
2. **Thread & Render-Loop Safety:**
   - Never run blocking file I/O, Media Foundation encode/decode, WASAPI calls, or sleeps on Skyrim's DX11 `Present` thread or Skyrim's main game update thread.
   - All CommonLibSSE-NG (`RE::`) interactions must execute safely inside `SKSE::GetTaskInterface()->AddTask(...)` (`src/skyrim_scene_bridge.cpp`).
3. **File-Lock & VRAM Discipline:**
   - Call synchronous `video_player_.invalidate_file(...)` and `audio_playback_.invalidate_file(...)` before any `std::filesystem::remove` or `rename`.
   - Release DX11 textures/RTVs cleanly in `on_resize_buffers()` / `shutdown()` and keep GPU staging/preview budgets small (~26 MiB baseline).
4. **Distribution Scope:**
   - Release packaging (`scripts/package_release.ps1`) strictly targets **Direct Steam Installation** and **Local Mod Organizer 2 Manual Archives** for Skyrim SE/AE `1.7.104.0` — do not add Nexus Mods / Vortex / FOMOD metadata or `.pdb` files to release archives.

## Verification Checklist Before Opening a PR

Run all 4 preset builds and CTest suites in an x64 VS Developer environment (`VCPKG_ROOT` pointing to your vcpkg checkout):

```bat
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" -arch=amd64 -host_arch=amd64
for %%P in (standalone-debug standalone-release skse-debug skse-release) do (
  cmake --preset %%P && cmake --build --preset %%P && ctest --preset %%P --output-on-failure || exit /b 1
)
```

Also verify release packaging / ABI checks when touching plugin, profile, or doc layout:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\package_release.ps1 -Version "0.2.0"
```

Include deterministic offline unit tests in [`tests/director_tests.cpp`](tests/director_tests.cpp) or [`tests/replay_buffer_tests.cpp`](tests/replay_buffer_tests.cpp) for every new feature or bugfix, and update the relevant user/developer documentation accurately.
