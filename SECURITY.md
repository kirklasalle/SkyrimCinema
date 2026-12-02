# Security Policy

## Supported Versions

| Version | Skyrim Runtime | Status |
| --- | --- | --- |
| `0.2.x` | Skyrim SE/AE `1.7.104.0` (`SKSE64 2.3.1`, Address Library V5) | Supported |
| `< 0.2.0` | Skyrim SE/AE `1.7.104.0` | Unsupported (upgrade to latest release) |

## Architectural Security & Integrity Guarantees

**Skyrim Cinema** operates strictly locally inside your Skyrim process and Windows desktop environment:
- **Zero Network Access:** `SkyrimCinema.dll` makes no outbound or inbound network calls, contains no auto-updater, and collects zero telemetry.
- **Zero External Codec / Runtime Redistributables:** All video/audio encoding, decoding, imaging, and playback use inbox Windows APIs (DX11, Media Foundation, WIC, WASAPI) with static `/MT` CRT linking. `scripts/package_release.ps1` verifies via `dumpbin` that `SkyrimCinema.dll` exports strictly 3 SKSE symbols (`SKSEPlugin_Load`, `SKSEPlugin_Query`, `SKSEPlugin_Version`) and depends only on Windows system DLLs.
- **Archive Integrity Verification:** Every official release archive (`SkyrimCinema-v<version>-ae1.7.104.zip`) ships with a matching `SHA256SUMS.txt` covering both the `.zip` archive and `Data/SKSE/Plugins/SkyrimCinema.dll`. You can verify downloaded binaries with PowerShell:
  ```powershell
  Get-FileHash .\SkyrimCinema-v0.2.0-ae1.7.104.zip -Algorithm SHA256
  ```
- **Safe File & Path Handling:** Take/export/profile helpers validate filenames, perform atomic `.tmp` + rename writes where applicable, release Media Foundation reader locks synchronously (`invalidate_file`) before deletes/renames, and keep the 28-command `scc` console dispatcher free of arbitrary shell execution.

## Reporting a Vulnerability or Binary Issue

If you discover a memory-safety issue, path-handling flaw, unexpected DLL dependency, or crash bug:
1. For sensitive security issues, please open a **GitHub Security Advisory** (**Security → Advisories → Report a vulnerability**) on this repository rather than posting an exploit publicly.
2. For general crash/bug reports, open a GitHub Issue using the Bug Report template and attach `Documents\My Games\Skyrim Special Edition\SKSE\SkyrimCinema.log` and `skse64.log` (never include personal tokens or unrelated system files).
