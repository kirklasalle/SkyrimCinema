# Archived Early Design Transcript (Superseded)

**Do NOT treat [Skyrim Filmmaker Mod Development Plan.pdf](Skyrim%20Filmmaker%20Mod%20Development%20Plan.pdf) as the project specification or architecture.**

This PDF is an early, superseded AI brainstorming transcript from 2026-11-09 (`FilmmakerMod`). Its technical proposals contradict [ROADMAP.md](../../ROADMAP.md) and are **explicitly rejected** by the current architecture:

| Superseded Proposal in PDF | Current Architecture Contract ([ROADMAP.md](../../ROADMAP.md) & [RD_ARCHITECTURE_DECISIONS.md](../RD_ARCHITECTURE_DECISIONS.md)) |
|---|---|
| Pause world via console command `sgtm 0` | Never assume `sgtm` leaves engine/physics/audio subsystems safe; use the verified pause path and restore prior state. |
| Capture actor state on the GPU render loop | Capture on the appropriate game update path, copy plain data into a lock-free `SpscQueue`, and keep disk I/O off hot paths. |
| Float timestamps from `RE::Calendar::GetHoursPassed()` | Use monotonic microsecond `Timestamp` (`std::chrono::microseconds`) of active capture time, excluding paused time. |
| Hardcoded `PlayerCamera` VTable index `4` | Never hardcode vtable indices or offsets for AE 1.7.104; resolve/verify via CommonLibSSE-NG / `REL::Callsite.h` and Address Library V5. |
| Retain raw `RE::Actor*` pointers & `kPlaceAtMe` | Never retain raw engine pointers across unloads; use take-scoped IDs and validated references. |
| Unsanitized `filename + ".skymovie"` saves & `CMakeLists.txt` auto-copying to live MO2 `mods/` | Enforce strict `[a-z0-9_-]{1,64}` identifiers, atomic writes, and isolated `build/*/test-profile` staging. Never touch the user's live game installation. |
