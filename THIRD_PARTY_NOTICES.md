# Third-Party Notices

Skyrim Cinema builds against and statically links the following open-source dependencies (all MIT or BSD-3-Clause compatible):

1. **CommonLibSSE-NG (`Zzyxz/CommonLibSSE-NG`)** — MIT License  
   - Upstream: https://github.com/Zzyxz/CommonLibSSE-NG (pinned commit `4e39be7a64dc397ac853bd60eabb848dbe1d468b`)  
   - Includes `extern/CommonLibSSE` (CommonLibSSE NG 3.7.0, Copyright (c) 2018 Ryan-rsm-McKenzie, MIT License).  
   - Note: `extern/CommonLibVR` is carried in the upstream source tree (not compiled when `ENABLE_SKYRIM_VR=OFF`) and includes BSD-3-Clause OpenVR headers.

2. **nlohmann/json** — MIT License  
   - Upstream: https://github.com/nlohmann/json  
   - Installed via vcpkg (`nlohmann-json`).

3. **spdlog** — MIT License  
   - Upstream: https://github.com/gabime/spdlog  
   - Installed via vcpkg (`spdlog`).

4. **fmt** — MIT License  
   - Upstream: https://github.com/fmtlib/fmt  
   - Installed via vcpkg (`fmt`, transitive dependency of `spdlog`).

5. **rapidcsv** — BSD-3-Clause License  
   - Upstream: https://github.com/d99kris/rapidcsv  
   - Installed via vcpkg (`rapidcsv`, required by CommonLibSSE build scripts).

6. **Dear ImGui** — MIT License  
   - Upstream: https://github.com/ocornut/imgui  
   - Installed via vcpkg (`imgui` with `dx11-binding` and `win32-binding` features).

---

### Windows Platform APIs (Inbox OS Components)

`SkyrimCinema.dll` links directly against standard inbox Windows system DLLs with zero external codec binaries or GPL runtime dependencies:
- **DirectX 11 & DXGI** (`d3d11.lib`, `dxgi.lib`, `D3DCOMPILER_47`) — Swapchain backbuffer staging ring & Dear ImGui DX11 backend.
- **Windows Media Foundation** (`mfplat.lib`, `mfreadwrite.lib`, `mfuuid.lib`) — H.264 / AAC `.mp4` hardware/software encoding (`IMFSinkWriter`) and frame-accurate decoding (`IMFSourceReader`).
- **Windows Imaging Component (WIC)** (`windowscodecs.lib`) — Lossless `.png` image sequence export.
- **Windows Core Audio / WASAPI Process Loopback** (`mmdevapi.lib`, `ole32.lib`) — Process-isolated 48 kHz stereo game audio capture (`ActivateAudioInterfaceAsync`).

---

### Distribution Policy

No Nexus Mods packaging, Vortex installer metadata, or external redistributable codec packs are included. Direct Steam folder installs and local Mod Organizer 2 manual archive installs are supported.

---

### External Development / Test Harness (Not Linked or Redistributed)

- **Mod Organizer 2 (v2.5.2)** — GPLv3  
  Used strictly as an external, unlinked local test launcher under `out/bootstrap-test/manager` (excluded from Git and redistribution).
- **Skyrim Special Edition & SKSE64** — Proprietary / SKSE License  
  Base-game files under `out/bootstrap-test/game` are local copies of the user's Steam installation for isolated testing and are excluded from Git and redistribution.
