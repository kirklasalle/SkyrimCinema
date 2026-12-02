# Skyrim Cinema: development roadmap

## Vision and scope

Create a Skyrim filmmaking tool inspired by Call of Duty's Theater mode:
use a hotkey or reusable inventory item to run preflight, record a timed
20-minute take of eligible gameplay, revisit it, and film the reconstructed
action from new angles. An optional rolling mode retains the most recent
20 minutes while recording remains armed.
The first target is a controlled, local scene with up to four selected
humanoid actors, including either the player or NPCs. Eventually, capture
enough of the surrounding scene to make a wider camera view convincing.

A scene-state recording is **not video**. Video and game audio are exported
from a replay separately. The initial prototype cannot reconstruct a full
world or promise frame-perfect animations, effects, or sound.

### Working assumptions

- Target PC Steam Skyrim Special Edition / Anniversary Edition first.
- Default to a timed take: start the clock only after preflight and setup
  succeed, stop at 1,200 seconds of active capture, and finalize the take.
  Optional rolling mode continues until stopped and retains the latest
  1,200 seconds. Neither mode recovers action from before capture started.
- Start with one loaded test location at normal speed. The intended clock is
  elapsed active time, not Skyrim calendar hours; pause, loading, and
  time-dilation semantics need in-game verification.
- Support up to four selected actors in the initial replay; other actors and
  dynamic objects are not automatically captured until the world-capture
  milestones. Never imply that an uncaptured background is a faithful replay.
- Start with one rendered viewpoint at a time, two to four saved virtual camera
  rigs, and later expand to ten. Persist the array and editable profiles
  across game sessions. Multiple simultaneous live views are separate,
  more expensive work; persistence does not keep distant cells loaded.
- Use a separate test profile and disposable saves. Development builds do not
  automatically copy files into the game or alter the user's main playthrough.

## Production process: front to back

The intended filmmaker workflow, one take to one finished clip. Each stage
has a single output and a gate that must pass before the next stage.
**Status** is honest: only the profile tooling is usable today.

| # | Stage | Where | What you do | Output | Gate to continue | Status |
| --- | ------- | ------- | ------------- | -------- | ------------------ | -------- |
| 0 | Install | Mod manager | Install SKSE, Address Library, Skyrim Cinema in a test profile | Loaded plugin | Plugin log shows clean load | Separate test setup prepared; launch blocked by Windows error 5 |
| 1 | Plan | Desktop or Director | Pick a built-in camera profile or copy and edit a custom one | Profile JSON | `cinema_profiles validate` passes | **Works (CLI)** |
| 2 | Stage | In game | Go to the location, choose 1–4 actors, place the camera array from the profile | Scene array | Anchors resolve; array saved | Planned |
| 3 | Preflight | Hotkey or Director's Slate | Run checks: runtime, actors, storage, camera support | Pass/fail report | All checks pass; limits acknowledged | Logic only |
| 4 | Record | In game | Play the scene; 20-minute clock runs (or rolling mode) | Take on disk | Status reads SAVED, not PARTIAL/ERROR | Buffer/clock only |
| 5 | Review | Director → Record | Scrub the take, switch cameras 1–4, adjust lens/position | Approved take | Replay looks acceptable | Planned |
| 6 | Log clips | Director → Edit | Mark In/Out per camera; add to clip bin | Clips | Clips reference a valid take | Planned |
| 7 | Cut | Director → Edit | Order, trim, remove clips on the one-track timeline; save project | Project file | Timeline plays through without gaps | Edit core only |
| 8 | Export | Director → Export | Choose preset (resolution, fps, codec); render | Video + audio files | File plays in an external player | Planned |
| 9 | Finish | External NLE | Grade, mix, title, publish | Final film | — | Out of scope |
| 10 | Archive | Desktop | Keep take, project, profile, and mod manifest together | Re-openable package | Reopens on the same mod list | Planned |

Rules that hold across all stages:

- Nothing records until preflight passes; the hotkey/Slate never skips it.
- Source takes are never modified by editing; the timeline references them.
- Replay data (lossless state) and exported video (lossy media) are separate
  files with separate compression settings.
- A take is only reproducible with the same game version and mod list;
  stage 10 records that manifest.
- Any interruption (loading screen, lost actor) ends the take as PARTIAL,
  labelled, and still editable up to the interruption.

## Local baseline checked on 2026-11-09

- `SkyrimSE.exe`: Steam runtime **1.7.104.0**.
- SKSE loader and the matching `skse64_1_7_104.dll`: version **2.3.1**.
- An Address Library file named `versionlib-1-7-104-0.bin` is present.
  File presence alone does not prove that the library or all other mods load.
- Visual Studio 2022 C++ Build Tools, CMake, Ninja, and vcpkg are available.
  The CMake found during inspection is a release candidate.
- The [SKSE plugin template](https://github.com/Zzyxz/CommonLibSSE-NG/tree/4e39be7a64dc397ac853bd60eabb848dbe1d468b)
  documents compatibility with Skyrim 1.7 and Address Library V5. The
  optional plugin build pins this audited commit, compiles its CommonLib
  subdirectory for AE, and stages its output under `build`, not in the game.
- The game was not running when inspected. No in-game test has been performed.

Runtime-specific compatibility is important. Older CommonLib templates can
fail on this runtime's Address Library format. A candidate to evaluate is the
[CommonLibSSE NG template with 1.7 and Address Library V5 support](https://github.com/Zzyxz/CommonLibSSE-NG);
its claimed compatibility, exact commit, license, dependencies, and hooks
must be checked before adoption. See also the
[official SKSE downloads](https://skse.silverlock.org/).

## Architecture

```text
Skyrim game update
  -> version-checked capture adapter
  -> timestamped actor / event tracks -> bounded rolling buffer
  -> save a selected take -> versioned project data

Project data -> isolated replay controller -> temporary replay actors / world
             -> director cameras and timeline -> game-only audio / video export
```

The adapter must use supported engine access on the appropriate game thread,
not assume that the render loop is a safe place to mutate game state. Engine
references must be validated on unload. Replay must not advance quests, run
normal AI on duplicates, or persist changes to the original save. Animation,
physics, and audio need explicit capture strategies; actor positions alone are
not enough.

## Player activation and recording preflight

These are planned features, not capabilities of the current logging-only DLL.
Both entry points call one recording controller; neither bypasses validation.

- **Rebindable quick key:** open the recording panel when idle. Ignore held-key
  repeats and gameplay shortcuts while typing, in menus, or outside gameplay.
  Show binding conflicts and provide a disabled/unbound setting rather than
  assuming a function key is free in every mod list.
- **Director's Slate inventory item:** a reusable, nonconsumed item opens the
  same panel. Provision it once per save after initialization, avoid duplicate
  items on reload, and provide a recovery action if it is missing. Choose its
  item type and use-event implementation in the game integration spike; do not
  assume a usable item requires no plugin records or scripts.
- **Panel:** choose a profile, camera array, actor selection, and timed or
  rolling recording. Provide explicit Start, Stop, and Cancel controls.
  During capture, either entry point opens status/transport controls, not a
  second recorder. Starting another take never silently overwrites one.

### Shared start sequence

```text
Idle -> Configure -> Preflight -> Ready -> Recording -> Finalizing -> Take ready
                         |                   |
                         v                   v
                    Blocked/Cancel      Interrupted/Error
```

1. Verify the supported game runtime, SKSE and required dependencies, initialized
   capture adapter, and gameplay state. Reject activation during loading,
   playback, export, or an existing start/finalize operation.
2. Validate the profile and array: supported schema, rig count, finite transforms,
   valid FOV and supported lens settings, resolved anchors, target actors, and
   eligible loaded locations. Flag cameras that would reveal uncaptured action.
3. Resolve one to four distinct eligible actor references. Check availability
   and the supported animation/skeleton scope; do not retain raw pointers across
   unloads. A preset label such as "combat" is not a promise of combat fidelity.
4. Check writable take storage, available disk space against the estimated
   capture budget, and allocated buffer capacity. Load and validate templates
   and resolve setup before starting the clock; report failed allocation or I/O.
5. Display blocking failures separately from warnings. Unsupported essential
   settings block Start; optional limitations require explicit acknowledgement.
   Report estimated storage and the recording scope, not an unconditional
   "everything checked" success message.
6. Snapshot the selected profile and instantiated rigs into the take, prepare
   output safely, then start capture at `00:00`. Preflight/setup time does not
   consume the 20 minutes. Editing a library profile later must not alter a
   previously recorded take.

During recording, display REC, elapsed/remaining active time, track availability,
gaps, and storage failures. In timed mode, use the capture clock to stop at
1,200 seconds and finalize without collecting later samples; users can stop
early. Finalization time is separate and must not display "saved" before the
write succeeds. In rolling mode, Stop preserves the retained window.

Pause the active clock in pause menus. For the initial one-location version,
a load, cell transition outside the supported scope, or lost required actor
interrupts capture and offers a clearly marked partial take; it does not
pretend to record unloaded action. Disk or adapter failures similarly stop
capture with an actionable error. Do not auto-resume after reloading a save.
These clock and lifecycle policies need actual in-game tests.

## Persistent camera arrays and setup profiles

A **profile** is a reusable template of framing/lens/path defaults and camera
roles. An **array** is a named set of instantiated rigs placed in a particular
scene. A **take** stores the selected array/profile snapshot and replay tracks.
Keeping these distinct allows reuse without moving another scene's cameras.

### Persistence and editing

- Start with two to four rigs per array; expand to ten after performance tests.
  Rig definitions remain saved until deleted, even when their visual markers
  are hidden. Initially render one active rig at a time.
- Persist scene arrays per save/project, with location identity and transforms.
  Offer a shared profile library across saves, but resolve actor and scene
  anchors separately in each save. Unavailable locations/assets make a rig
  unresolved, not silently relocated.
- Support world-fixed rigs, actor-relative offsets, and a user-placed scene
  origin. Reconstruct markers when their location is loaded; do not force all
  camera locations to stay loaded. Keep markers invisible in clean output.
- Allow Create, Duplicate/Save As, Rename, Edit, Preview, Reset, Delete, and
  Import/Export. Ship built-ins as templates; editing one creates a custom
  copy. Confirm destructive edits and save validated changes atomically.
- Editable properties: name/notes, rig role, position/orientation or anchor
  offset, look-at target, FOV, supported focus/DoF settings, path/keyframes,
  and default shot order. Exposure/iris controls remain renderer-dependent.
- Add schema versions, stable profile/rig IDs, units and coordinate conventions,
  required capabilities, and supported-value validation. Store profiles as
  human-readable JSON; reject malformed, nonfinite, oversized, or incompatible
  imports with useful errors. Persist game references through resolvable
  identities, not process pointers or bare load-order-dependent IDs.
- Separate editing from applying a profile. Applying an array to an existing
  scene previews its placement and requires confirmation; it does not move
  the player or original actors. Camera framing alone cannot enlarge the
  captured area or reconstruct an unseen/unrecorded actor.

### Initial built-in profile series

Each preset defines roles and editable defaults, not universal world
coordinates. Place or resolve its scene origin/targets before use. Lens
defaults are tuned in-game rather than treated as physically calibrated lenses.

| Profile | Initial camera roles | Intended use / limitations |
| --- | --- | --- |
| Dialogue coverage | Wide two-shot, speaker A close-up, speaker B close-up, over-shoulder | Two actors; swap speakers and edit offsets |
| Action coverage | Wide master, player medium, opponent medium, elevated overview | Controlled action; effects/combat replay support is a separate gate |
| Exploration | Rear follow, side tracking, low-angle detail, establishing wide | One-location traversal first; no seamless cell streaming promise |
| Landscape / establishing | Wide fixed, elevated fixed, slow dolly, detail framing | Supported loaded scenery; capture environmental changes separately |
| Character showcase | Front portrait, three-quarter, full body, orbit | One target; portrait focus requires supported DoF |
| Interior scene | Wide master, reverse wide, subject medium, insert/detail | User-placed rigs; preview clipping and occlusion |

Follow/orbit/dolly roles require the later camera-path and target-tracking
implementation. These templates do not imply those systems exist today.
Custom profiles may change any supported role, placement, or setting, within
the current rig-count and rendering limits.

## Minimum in-game NLE: clips, cuts, and compression

Provide a small non-linear editor (NLE) inside Skyrim, not a full desktop
editing suite. Its first version has one video/replay sequence track and the
associated source audio, hard cuts only, and normal-speed playback. No layers,
transitions, grading, reverse playback, or independent audio mixing are required
for the first release.

### Smallest useful interface

- **Director panel:** opened by the shared key/Slate path; tabs for Record,
  Edit, and Export. Display recording or export state and actionable errors.
- **Clip bin:** saved takes with name, duration, capture scope, completeness,
  and compatibility status. Import/reference a take, rename metadata, and
  delete only with confirmation; distinguish Remove from project from Delete
  source. Do not list an interrupted capture as a fully finalized take.
- **Preview:** active camera, current frame/time, play/pause, frame step,
  and a scrub control. Scrubbing uses recorded state/checkpoints, not live
  gameplay rewind. Disable unsupported/unavailable previews visibly.
- **Single timeline:** append a clip, set source In/Out, trim, reorder, remove
  an occurrence, select a camera/shot, and save/load a named project. Keep
  original takes immutable. Multiple timeline entries may reference one take.
  Provide basic undo/redo for editing actions and an unsaved-change indicator.
- **Transport/status strip:** current sequence time, selected clip duration,
  warnings/gaps, save state, and pending work. Editing must not trigger
  gameplay input; restore focus/controls when closing the editor.
- **Export panel:** sequence range, output folder, resolution/frame rate,
  encoding preset, estimated size, progress, cancel, and explicit failure.
  Validate the full sequence before starting; no success notification until
  output is finalized. Preserve the edit project after cancellation.

### Basic workflow

```text
+--------------------------------------------------------------+
| Director   [Record] [Edit] [Export]     Project: Scene 1 *     |
+--------------------+-----------------------------------------+
| Takes / clips      | Preview             Camera: Wide        |
| Take 01  20:00     |                                         |
| Take 02  02:35     |      [Play/Pause] [Step] [In] [Out]       |
+--------------------+-----------------------------------------+
| Sequence: [Clip A / Wide] [Clip B / Close-up]                 |
| [Trim] [Move] [Remove] [Undo] [Redo] [Save]    00:00 / 00:25   |
+--------------------------------------------------------------+
```

This is a layout specification, not a screenshot of a working in-game editor.
The `*` indicates unsaved edits; closing with edits offers Save/Discard/Cancel.

```text
Key/Slate -> preflight -> record -> finalized take in clip bin
  -> preview from a selected camera -> mark In/Out -> append to sequence
  -> trim/reorder clips -> save edit project
  -> choose output/compression -> validate -> render/encode -> finished movie
```

Keep source take time, edit sequence time, and camera keyframe time distinct.
Define clips with a take ID, source In/Out, and shot/camera reference. Use
half-open ranges `[In, Out)` so adjacent clips do not duplicate their boundary
frame. Start with 1x playback and map sequence time back to a take timestamp.
Reject missing sources, out-of-range edits, gaps that cannot be reconstructed,
and incompatible assets rather than substituting another take. Save project
references, cut order, notes, and camera edits separately from source samples.

### Compression controls

1. **Replay-state storage:** evaluate lossless, versioned, independently
   compressed chunks (for example Zstandard), with seek indexes/checkpoints,
   bounded decompression, and integrity checking. Small profile/project JSON
   stays editable. Compression must not drop state or quantize motion without
   an explicit future policy. Never overwrite source takes while recompressing;
   validate the new file and preserve references.
2. **Rendered video/audio:** expose encoder-specific Fast Preview, Balanced,
   and High Quality presets after selecting a supported encoder. Show
   resolution, frame rate, quality/bitrate, and estimated size; do not imply a
   universal CRF/quality scale across codecs. Keep synchronized game audio
   included by default and support explicit mute.
3. **Scope:** a state replay is not a video clip, so video compression does not
   solve replay storage. Actual replay compression, encoding, and size/speed
   tradeoffs need benchmarks on real takes. A source reference in a timeline
   does not copy, compress, or render it.

**Minimum acceptance:** capture/finalize a supported take, preview it, cut two
non-destructive excerpts into one sequence, reorder them, save/reload the
project, and export a clean movie with synchronized game audio. Test missing
sources, invalid trims, cut boundaries, save failures, full disk, cancel,
codec unavailability, corrupt compressed chunks, and editor input isolation.
This gate depends on the capture/replay and audio/render adapters; a timeline
unit test or drawn panel alone does not satisfy it.

## Suggested in-game interface and controls

This is the recommended UX specification, not a working game interface.
Keep the first implementation keyboard/mouse oriented, with three tabs:
**Record**, **Edit**, and **Export**. Camera setup is a drawer shared by Record
and Edit, not another application or a mandatory fourth tab.

### Four interaction contexts

| Context | What the player sees | Input/world policy |
| --- | --- | --- |
| Normal gameplay / recording | Small recording status strip; no editor panels | Normal Skyrim controls; no camera takeover or unsolicited modal prompts |
| Director panel | Record/Edit/Export, cursor, contextual controls | Route input to the panel; pause normal gameplay and active capture time using the verified pause path |
| Camera adjustment | Scene preview, rig label, framing guides and lens inspector | Explicit camera-control mode; movement keys operate the rig, never the player |
| Replay / render | Recorded scene with transport or export progress | Replay/render controller owns the view; normal AI/gameplay must not drive the reconstructed scene |

Opening a panel does not start recording or change camera placement. Closing
it restores the prior input, HUD, camera, and pause state rather than blindly
setting game speed to normal. Do not pause by assuming an arbitrary game-speed
console command leaves all engine subsystems in a safe state.

### 1. Record: a small setup card

```text
+---------------------------------------------------------------+
| SKYRIM CINEMA        [Record] [Edit] [Export]        [Settings] |
+---------------------------------------------------------------+
| Take name: Whiterun dialogue                                   |
| Mode: [Timed: 20 minutes v]    Profile: [Dialogue coverage v]    |
| Array: [Whiterun square v]                          [Cameras...]|
| Actors: [Player] [Actor A] [Actor B] [Empty]     [Select actors] |
| Scope: Current supported location                              |
|                                                               |
| Preflight                                                     |
| READY   Runtime / dependencies                                 |
| BLOCKED Capture adapter not available                          |
| WARN    Camera 4 looks outside recorded coverage                |
|                                                               |
| [Run checks]              [Start take: disabled]        [Close] |
+---------------------------------------------------------------+
```

Select actors in an explicit selection mode: aim at a supported actor and
confirm the highlighted identity; Escape cancels without changing selection.
The panel shows actor names plus track numbers and removal controls. Include
an Add player action, so selecting the player never requires aiming at self.

Start is enabled only when blocking checks pass and warnings are acknowledged.
Changing actors, mode, profile, array, or storage invalidates the previous
preflight; re-check before committing Start. Keep reasons next to the disabled
button. When start commits successfully, close the panel, restore gameplay,
and show the recording strip:

```text
REC | Take 03 | 02:14 elapsed / 17:46 remaining | Tracks 4/4
Shift+F8: Director
```

Use explicit text states: REC, PAUSED, FINALIZING, SAVED, PARTIAL, and ERROR.
In rolling mode show "last 20 minutes retained" instead of a countdown. Storage
or scope problems update the strip without taking input focus; after a safe
stop, offer details/partial-take recovery. Never display SAVED before finalization.

### 2. Cameras: an editable array drawer

List each rig by number, name, and resolved/unresolved status, with a selected
rig inspector. Provide Preview, Place here, Set target, Save array, and
Duplicate profile controls. Place here means the current **preview camera**
transform, not relocating the player or an original actor.

Show position/rotation, anchor, FOV, and supported focus/DoF settings. Hide
advanced lens controls behind an expandable section; unsupported controls are
disabled with an explanation. Built-in profiles offer Save as custom, not
in-place overwrite. Unresolved rigs stay in the saved array but cannot be used
for a shot until resolved. Preview before applying a new profile to an array.

Framing guides, rig markers, and selection outlines are editor-only overlays.
One active preview is enough; do not start with four simultaneous camera feeds.
Show a visible "CAMERA CONTROL" banner while movement belongs to a rig.

### 3. Edit: one-screen, cut-only NLE

```text
+----------------------------------------------------------------+
| [Record] [Edit] [Export]     Project: My scene *       [Save]     |
+-----------------+-------------------------------+--------------+
| TAKES / CLIPS   | PREVIEW                       | SELECTED CLIP|
| Take 01 20:00   | Camera: [Wide v] [Cameras...]  | Name         |
| Take 02 02:35   |                               | Source In    |
| PARTIAL / WARN  | [Play] [Step] [In] [Out] [Add] | Source Out   |
| [Import take]   | Source: 00:12:10               | Camera       |
+-----------------+-------------------------------+--------------+
| SEQUENCE       [Clip A / Wide] [Clip B / Close-up]               |
| Playhead: 00:08 / 00:25     [Trim] [Move] [Remove] [Undo] [Redo] |
+----------------------------------------------------------------+
```

Selecting a take previews source time; selecting a sequence clip previews
sequence time. Label these clocks explicitly. Mark In/Out, then Add to
sequence. Drag clip edges to trim and drag an occurrence to reorder; expose
numeric fields/buttons for precision and users who do not want drag controls.
Camera selection belongs to a clip/shot and does not modify its source take.

Remove only removes the sequence occurrence. Deleting a source take is a
separate confirmed bin action and warns about referencing projects. Surface
missing sources/gaps as labeled timeline warnings, not blank silent playback.
Save/Discard/Cancel handles unsaved edits on exit; undo/redo covers edits, not
recording, source-file deletion, or export.

### 4. Export: simple presets, explicit limits

Show destination, sequence range, resolution, frame rate, and an available
encoder's Preview/Balanced/High Quality presets. A collapsed Advanced section
holds encoder-specific quality or bitrate. Keep game audio enabled by default.
If the encoder is unavailable, disable Export with an explanation.

Put replay-data compression in Settings/Take storage, separate from movie
quality. For the first release use one tested lossless storage default and
show size/seek information; do not overwhelm the player with codec choices.
Recompression remains unavailable until implemented and validated.

While exporting, show frame/time progress, elapsed time, estimated remaining
time when meaningful, and Cancel. Render mode owns the camera and relevant
controls; do not imply the player can continue ordinary gameplay while it
renders. On failure/cancel retain the project and identify unfinished output.

### Proposed keyboard/mouse bindings

All bindings below are suggestions and must be rebindable. Confirm them during
setup; Shift+F8 is not guaranteed conflict-free in every mod list. The reusable
Slate remains an alternative if the quick key is disabled.

| Binding | Context | Action |
| --- | --- | --- |
| Shift+F8 | Gameplay or director panel | Open/close Director; never directly start/stop or discard a take |
| Escape | Panel / selection / camera control | Cancel the current submode first; then close the panel, preserving recording |
| Space | Edit preview | Play/pause replay, not gameplay or recording |
| Left / Right | Edit preview | Step one output frame; reconstruct/interpolate as supported, without claiming extra captured detail |
| I / O | Edit preview | Mark source In / exclusive Out |
| Enter | Focused button/dialog | Confirm the selected action; does not globally trigger recording |
| Ctrl+S | Edit / camera drawer | Save the current project or editable array |
| Ctrl+Z / Ctrl+Y | Edit / camera drawer | Undo / redo supported editing actions |
| Delete | Selected sequence clip | Remove occurrence, never delete the source take |
| 1-4 | Preview/camera mode | Select the corresponding resolved rig |
| Right mouse held | Camera-control mode | Look/rotate rig |
| W/A/S/D and Q/E | Camera-control mode | Move rig horizontally and down/up |
| Shift held | Camera-control mode | Faster rig movement |
| Mouse wheel | Camera-control mode | Adjust movement speed |
| Alt + mouse wheel | Camera-control mode | Adjust FOV within supported bounds |

Do not steal ordinary gameplay, inventory, console, or text-field bindings.
When a text/numeric field has focus, typing and its normal shortcuts take
precedence over transport/camera commands. Held-key repeats must not retrigger
panel toggles, Start, Stop, or other one-shot operations.

If gamepad support follows, provide bumper tab navigation, focus navigation,
confirm/back, and an explicit camera mode. Do not overload Skyrim's normal
movement with camera actions outside that mode; show prompts for the active
device. Mouse buttons and every essential drag action also need a button or
keyboard alternative.

### Visual/accessibility and implementation priorities

- Use restrained charcoal panels, warm light text, readable scalable fonts,
  and a user-adjustable opacity/UI scale. Keep editable fields sufficiently
  opaque for contrast. REC may be red and warnings amber, but always include
  text/icons rather than relying on color alone.
- Keep critical controls and status inside a safe screen margin; scale for
  1080p, ultrawide, and higher resolutions. Provide focus highlighting and
  configurable shortcuts; no external desktop editor is required for basic use.
- Implement input ownership and an inert shell first. Drive enabled states
  from actual capabilities; until the adapter exists, Start is visibly blocked.
  Then integrate camera/profile setup, supported preview, the existing edit
  core, project persistence, and export in that order.
- Verify closing, alt-tab, load/unload, failed setup, and interrupted rendering
  restore input and camera state. Test no recording starts from opening the
  UI, no gameplay input leaks while editing, unsaved edits are protected, and
  all unavailable actions have reasons.

## State data: simple to store, not always simple to acquire

The assertion is **partly correct**: actor IDs, timestamps, positions, rotations,
and many discrete events can be represented as numbers and text. Once copied
into our own structures, basic transforms are relatively inexpensive to buffer.
But a readable representation does not make the engine state accessible,
complete, or reversible.

| Data | Capture/replay difficulty |
| --- | --- |
| Loaded actor position and orientation | Relatively straightforward with validated references and safe update timing |
| Appearance, equipment, actor creation/removal | Requires stable identities, lifecycle events, assets, and checkpoints |
| Animation event names and variables | Useful clues, but not necessarily animation phase, blends, IK, or final pose |
| Skeleton pose, facial state, ragdoll | Higher-frequency and larger data; hook/access and playback feasibility need proof |
| Projectiles, spell/particle effects, physics | Need more than actor transforms; lifetimes and engine-internal state may be difficult to restore |
| Dialogue and other audio | Requires timing and source/event handling; coordinates or text do not contain the sound |
| Unloaded cells and actors | Cannot assume fully simulated, available state just because a camera could later point there |

At 30 Hz, four actors over 1,200 seconds produce **144,000 actor samples**.
If a text representation averaged 200 bytes per actor sample, that alone would
be about 28.8 MB, excluding metadata/events; this is an illustrative assumption,
not a measured JSON size. The current preallocated C++ transform buffer measured
7,488,416 bytes. Neither number includes animation poses, the wider world,
audio, or take-file infrastructure.

Use editable JSON for profiles/notes/metadata, and evaluate versioned binary
chunks for high-frequency tracks. Capture supported state on the appropriate
game update path, copy plain data into bounded queues, and keep formatting and
disk writes off that hot path. Any worker must operate only on owned snapshots,
not dereference Skyrim objects. Profile actual frame-time and storage impact.

The difficult part is obtaining a sufficiently complete, synchronized snapshot
and applying it without live AI/physics/scripts diverging. Saving text does not
solve that. Preflight can validate supported conditions, but only replay tests
can establish visual fidelity; it cannot certify arbitrary mods or world events.

### Longer-term research: a reproducible world archive

The larger idea is to describe all relevant dynamic world state as data and
reconstruct it with the same game engine. Conceptually:

```text
Game assets + exact mod/runtime manifest + initial world snapshot
  + timestamped changes + periodic checkpoints
  -> reconstructed world at a selected time -> independent camera rendering
```

Static terrain and meshes can be referenced from installed assets rather than
recorded repeatedly. Changing actor/object state, inventory, quest and script
state, animation, effects, physics, environmental state, and audio events need
their own representation. Skyrim saves are useful context, but a save is not
already a frame-by-frame, camera-independent replay.

Distinguish "all persisted world state" from "all action everywhere": unloaded
regions are not necessarily being fully simulated. A recorder cannot recover
unobserved physical motion from text or invent offscreen activity and call it
recorded. Re-simulation also risks divergence from AI, physics, randomness,
script scheduling, and third-party plugins.

World-wide reproduction therefore remains research, not a promised extension
of the four-actor recorder. Explore a bounded area's snapshot/change-log replay
first, validate seek fidelity, then assess engine access, cross-cell streaming,
checkpoint costs, and compatible mod/runtime manifests. Keep this direction
out of the first release's acceptance claims.

## Milestones

### Phase 1: risk-reduction vertical slice

**Goal:** establish the time/track foundation, then prove a small replay
inside the actual game before building the full editor.

1. **1A - Standalone timeline foundation (complete):** create a bounded
   four-actor transform buffer and test a simulated 20-minute rolling window,
   seeking, interpolation, invalid input, gaps, and resets. This is not a
   Skyrim integration test.
2. **1B - Version-safe SKSE bootstrap (built; in-game load test pending):**
   pin a 1.7.104-compatible library/toolchain; compile a minimal plugin,
   verify its x64 format and required SKSE exports, and stage it under `build`.
   Load it through SKSE in an isolated profile and verify an explicit load
   message and clean startup/shutdown before adding hooks.
   The separate game copy and portable MO2 profile are prepared; the
   2026-11-11 isolation probe is blocked by `ERROR_ACCESS_DENIED` during
   MO2's hooked process launch. This gate has not passed.
3. **1C - One-actor in-game replay:** record the player's transforms for at
   least 60 seconds on a safe game update path. Play them on a temporary,
   nonpersistent stand-in in one location, view it from another angle, and
   verify that stopping restores normal state. Begin with idle, walking,
   running, and turning.
4. **1D - Animation feasibility spike:** compare the original and replayed
   idle/walk/run and a simple action. Test animation identity, timing, and
   blending; investigate pose capture if animation events/variables are
   insufficient. Record limitations and decide whether the desired visual
   quality is achievable before expanding scope.
5. **1E - Activation/preflight spike:** once 1C's safe adapter exists, wire a
   rebindable hotkey to the shared start controller, then add the reusable
   Slate item using the tested item/event approach. Validate blocked starts,
   cancellation, input contexts, clock boundaries, and cleanup with one
   simple rig definition before building a full camera editor.

**Exit gate:** a repeatable, reversible in-game demonstration with one actor,
an independent view, and documented animation fidelity. Synthetic core tests
and a plugin load alone do not satisfy this gate.

### Phase 2: four actors and a real 20-minute take

- Implement the shared preflight and timed/rolling modes specified above.
  Snapshot setup into each take; finalize automatically at 20 active minutes
  in timed mode. Persist and recover the reusable Slate without duplication.
- Select the player and/or NPCs, with four distinct take-scoped identities.
- Capture track lifecycle, locations, equipment/appearance, animation data,
  explicit discontinuities, and unavailable actors without reusing stale
  engine pointers.
- Add versioned, bounded take files with metadata, recoverable writes, and
  explicit disk/error reporting; save a selected rolling window and reload it.
- Implement pause, play, time seeking, and supported speed control from recorded
  state. Use checkpoints and timestamped tracks; do not run game physics
  backward or assume deterministic re-simulation.

**Exit gate:** record 20 active minutes with four real actors, save and reload,
seek to the start, middle, and end, and replay from a second viewpoint on the
target runtime. Verify synchronization, memory, gaps, and save isolation.

### Phase 3: director cameras and timeline

- Implement the minimum NLE panel and cut-only edit workflow above, backed by
  a validated non-destructive timeline. Save/load project references separately
  from immutable source takes. Compression/export controls remain disabled
  until the appropriate codecs and capture/render adapters are ready.
- Implement persistent scene arrays and the profile library described above:
  ship the six built-ins, custom editable copies, preview, import/export,
  validation, and per-take snapshots.
- Add two to four saved rigs and a free camera, switching the active viewpoint
  without changing recorded events. Later allow up to ten rigs; saved arrays
  survive reloads without retaining live references to unloaded scenes.
- Support camera position/orientation keyframes, smooth paths, target tracking,
  FOV/zoom, and feasible depth-of-field/focus controls. Iris, f-stops,
  aperture, exposure, and lens behavior are cinematic approximations unless
  proven otherwise.
- Add a translucent director overlay, transport/timeline controls, shot
  markers and notes, HUD-free output, and optional in-world camera markers
  that are hidden from final recording.
- Evaluate existing tools such as [FreeCameraFramework](https://github.com/staalo18/FreeCameraFramework)
  as references or possible integrations. Check runtime compatibility and
  licenses/permissions; none are assumed to provide full-world replay.

**Exit gate:** film the same replayed action from two independently authored
cameras, save and reload the array and a custom profile, and produce a clean
camera view. Show that editing the library leaves existing takes unchanged.

### Phase 4: convincing surrounding action

- Define a bounded recording area and priorities for nearby entities; record
  their entry, exit, identity, transforms, and supported actions.
- Incrementally add weapons, equipment changes, projectiles, spells, hit/death
  events, dynamic objects, ragdolls, and environmental state. Track time,
  weather, and lighting changes where available.
- Establish explicit support and visible warnings for incomplete or unsupported
  effects, unloaded references, scene transitions, mod-added content, and
  physics. Do not treat uncaptured entities as faithfully reconstructed.

**Exit gate:** a controlled combat scene remains visually coherent from two
angles, with a documented support matrix and no persistent gameplay side
effects. Expanding actor count/radius is performance-tested, not assumed.

### Phase 5: sound, output, and finishing

- Complete the NLE export panel and separate state-storage compression from
  video/audio encoding. Benchmark lossless chunk storage and encoder-specific
  quality presets; expose progress/cancel and retain the edit on failures.
- Design a synchronized **game-audio-only** capture/export path; do not capture
  microphones or unrelated desktop audio by default. Decide how dialogue,
  music, ambience, and sound effects behave during seeking.
- Evaluate the tradeoff between preserving the original stereo mix and
  reconstructing positional sound for a moved camera; neither is automatic.
- Export a HUD-free render or integrate with a recorder such as OBS. Validate
  frame rate, aspect ratio, audio sync, and repeated renders; add in/out
  points and shot notes.

**Exit gate:** a short exported sequence has stable picture and synchronized
game audio, with documented limitations for seeking and camera-position sound.

### Phase 6: hardening and release

- Test long recordings, low frame rates, full disks, corrupted takes, resets,
  plugin conflicts, missing assets, runtime mismatches, and safe uninstall.
- Profile memory, frame-time impact, and disk usage on representative
  hardware. Provide actionable failures and compatibility documentation.
- Package a versioned test release with reproducible builds, installation and
  recovery instructions, third-party notices, and a clear feature matrix.

**Exit gate:** repeatable acceptance tests pass on the supported runtime and
the release can be installed and removed without damaging ordinary saves.

## First-phase acceptance checks

### Standalone foundation

- At 30 samples per second, simulate at least 22 minutes with four actors;
  verify the accessible window is exactly the most recent 1,200 seconds.
- Verify start/end and interpolated positions, actor identity, rejection of
  expired or invalid samples, discontinuities, large gaps, and reset.
- Keep preallocated **transform-frame storage** below 16 MiB. This is not a
  budget for animations, world state, audio, disk files, or total game memory.

### In-game spike

- Confirm the plugin actually loads on runtime 1.7.104 with SKSE 2.3.1 before
  attempting capture. Log the runtime and report incompatible dependencies.
- Use one controlled location and a disposable save; record at normal speed.
- Compare original versus replay at the same timestamps and from a second
  camera. Measure transform error and timing drift; record visual differences
  for idle, movement, turning, and one representative action.
- As initial engineering targets for the 60-second normal-speed run, aim for
  no more than 2 game units of position error and 2 degrees of rotation error
  at recorded sample times, and no more than one 30 Hz sample interval of
  timeline drift. Report gaps and unsupported animation separately; revisit
  these targets if engine measurements show they need adjustment.
- Exit replay, reload the disposable save, and verify the original actor,
  camera, controls, AI, and save state are restored. Test interruption and
  load/unload paths before attempting longer runs.

### Activation, persistence, and profile gates

- The key and Slate open the same panel and run identical preflight checks.
  Held keys, typing/menu input, and repeated item use cannot start duplicates.
- A failed/cancelled preflight does not start the clock, mutate the array, or
  overwrite a take. Successful setup begins at zero; paused time is excluded.
- Timed capture accepts no sample after 1,200 active seconds and finalizes once.
  Rolling mode continues past that point with a bounded retained window.
- Inject full-disk/write failures and lost actors/locations; report errors or
  partial takes explicitly, and restore the original controls/camera safely.
- Save/reload an array, change locations, and reload the same save: rigs remain
  defined, unavailable anchors are reported, and Slate items do not multiply.
- Exercise each built-in, create/edit/export/import a custom copy, reject
  malformed or unsupported profiles, and verify per-take setup stays unchanged
  after library edits. Rig-count expansion requires measured performance tests.

Initial timing, memory, and visual-quality targets should be refined from this
spike; no delivery schedule or full-world fidelity is promised in advance.

## Current status and next action

The standalone foundation has been tested. On the local x64 MSVC debug and
release builds, tests passed for four synthetic actors across 22 simulated
minutes, including off-grid window boundaries and repeated wraparound.
Preallocated transform-frame storage was 7,488,416 bytes (about 7.14 MiB);
this is not total process or game memory. The logging-only plugin has now
built in both Debug and Release against pinned dependencies. Its Release DLL
is x64, exports `SKSEPlugin_Query`, `SKSEPlugin_Load`, and
`SKSEPlugin_Version`, and matches the staged DLL hash. Replay tests also pass
in the plugin build. The game installation was not modified. The next action
is loading this no-hook bootstrap in an isolated profile and checking the
SKSE log; only after that should work move to 1C's in-game capture test. No
capture, animation playback, or in-game plugin load has been performed.

On 2026-11-11, the bootstrap was rebuilt with logging-only SKSE lifecycle
notifications and a process ID so an actual run can be distinguished from
old logs. The Release core tests still pass. A native, non-game isolation
probe builds and correctly refuses unvirtualized execution before writing.
A portable Mod Organizer 2.5.2 instance and a separate, hash-verified
33-file / 13.56 GB runtime/base-game copy now exist under
`out\bootstrap-test`. The `Cinema Bootstrap` profile is configured for
local INIs, empty local saves, and only the bootstrap plus matching
Address Library. No existing save was copied or loaded.

**Current blocker:** MO2 recognizes the copied game, but its hooked launch
returns Windows error 5 (`ERROR_ACCESS_DENIED`) for both the PowerShell and
native probes. Steam is not running either. Follow-up read-only diagnostics
identified the tool session's Windows job restriction: job limit flags
`0x00002000`, with neither breakaway permission enabled. MO2 2.5.2 requests
`CREATE_BREAKAWAY_FROM_JOB` for child launches, explaining error 5 in this
session. The next launch must be initiated manually from Windows File
Explorer; the assistant will not bypass the job restriction. A desktop
launch still requires all isolation/load checks. Security settings were not
changed. Test processes
were closed and the test copy's Steam DLL was restored and hash-checked
after a diagnostic-only run without it. Skyrim was never launched.
The final protection check confirmed unchanged contents and file membership
for all 502 original game/save/configuration/list files, and unchanged
contents for all 33 copied game files.
Therefore virtual save/INI isolation, an actual plugin load, a disposable
save, and clean game shutdown remain unverified in that historical log; see
[README.md](README.md#installation--live-testing-direct-steam--local-mo2)
for current Direct Steam / MO2 installation and testing instructions.
> **Current Status Note (`v0.2.0`):** The historical bootstrap note above predates Tracks A–E and Phases 2–3C (`SkyrimCinema.dll v0.2.0`), which now ship DX11 swapchain capture, game-only WASAPI audio capture & live monitor playback, `.screplay` v2 30 Hz actor replay, **Director's Blocking Mode** (`Live 3D Cam`, `Shift+F11`), 35mm optical lens physics (`8mm–200mm`, focus/T-stop pulls), 3rd-person Set Observer + wireframe props, Lock-Off (`L`), HUD-free & NLE PNG stills, rotatable framing guides, 3-pane ImGui NLE, and MP4/PNG export. See [CHANGELOG.md](CHANGELOG.md) and [TRACKS_B_TO_E_PLAN.md](documents/TRACKS_B_TO_E_PLAN.md).

The standalone profile foundation added on 2026-11-10 now supplies six built-ins,
custom copies, strict JSON import/validation, and file persistence. The profile
tool and editable custom example are described in [README.md](README.md).
The standalone preflight and capture clock also have tests for blocked starts,
timed/rolling limits, and pending finalization. These are not wired to Skyrim:
preflight conditions must eventually come from real adapter checks rather than
test inputs, and the clock must gate capture frames and actual take writes.
Permanent scene arrays, hotkey/Slate activation, and the profile UI remain
planned. The current DLL has no camera/profile UI or in-game recorder. The immediate
prerequisite remains the isolated-profile load test, followed by 1C's safe
capture adapter; these features must not claim recording success before that
adapter exists.

The minimal NLE has grown into a self-contained Stage 2 micro video NLE inside
`SkyrimCinema.dll`: DX11 staging-ring backbuffer capture into real H.264 `.mp4`
files (`Shift+F6`/`Shift+F7`/`Shift+F10`), frame-accurate Media Foundation `.mp4`
decoding into the ImGui GPU Video Monitor (plus standalone `.mp4` drop-in support
and pixel-level Fade/Dissolve/Dip/Wipe compositing), graphical V1/A1 timeline
editing, Media Bin per-file management (inline safe two-step `Del` with
synchronous `IMFSourceReader` lock release and timeline cleanup, `Ren` label
editing, and `Folder` Explorer launch), `.scproj.json` project save/load, and
background `.mp4` / lossless `.png` sequence export (with game-only WASAPI
Process Loopback 48 kHz AAC audio capture/muxing, real extracted `A1` timeline
waveforms, transition/volume/mute audio mixing on export, non-clobbering export
auto-numbering, and clean `WM_CLOSE`/`WM_DESTROY` thread shutdown), alongside
live `RE::ControlMap` key-conflict resolution, `StorageBudget` monitoring, and
the 28-command non-destructive `scc` console library (`scchelp`, including
`scckeys`). Track B (**Live WASAPI Render NLE Audio Monitoring**, `AudioPlaybackEngine`,
real-time timeline PCM mixing, live Monitor Audio toggle & `0%–150%` gain) and
Track C (**Phase 1C `.screplay` v2 Actor Telemetry & Filmmaker Multi-Camera View
Monitor**, `[1]–[4]` setup camera buttons, `A: Cut & Continue`, `Live Cut`, `Shoot 3D`
via `FreeCameraState`, virtual FOV framing preview, and per-angle export) and Track D
(**Creator Finishing & Rendered Exports Manager**, synchronized Master Fade-In/Out video
and audio envelopes, zero-dependency RGBA lower-third title burn-ins, `1920x1200`
16:10 support, `Ctrl+=`/`Ctrl+-`/`Ctrl+Wheel` timeline zoom, tuned for short-form
acquisition on the verified legacy test rig: Windows 10 Pro x64, Core i5-4460 4C/4T,
32 GB DDR3, GTX 1050 Ti 4 GB VRAM, HP Z24x `1920x1200`) are now implemented and
verified offline. Forward Track E (Direct-Install/Local MO2 Packaging without Nexus Mods)
is specified in [TRACKS_B_TO_E_PLAN.md](documents/TRACKS_B_TO_E_PLAN.md). **Phases 2–3C (`v0.2.0`)** have since added **Director's Blocking Mode** (`Live 3D Cam`, `Shift+F11`), real 35mm prime lenses (`8mm–200mm`), focus & T-stop pulls, 3rd-person wireframe camera props, Camera Lock-Off (`L`), 2-camera defaults + editable labels, HUD-free & NLE PNG screenshots (`4.0s` V1 stills), `Safe`/`Thirds`/`Golden` + `Rot 90°` guides, and Browse Folder dialogs. **Phase 4 (Upcoming)** adds keyframed `A → B → C` camera & lens choreography saved inside custom rig profiles.

Documentation:
- [Changelog (`v0.1.0`–`v0.2.0`)](CHANGELOG.md)
- [Operator-Editor Filmmaking Guide](documents/OPERATOR_EDITOR_GUIDE.md)
- [User Guide](documents/USER_GUIDE.md)
- [Developer Guide](documents/DEVELOPER_GUIDE.md)

Original brainstorming transcript (archived and superseded — do not treat as
current specification):
[Skyrim Filmmaker Mod Development Plan.pdf](documents/archive/Skyrim%20Filmmaker%20Mod%20Development%20Plan.pdf)
and [archive notice](documents/archive/README.md).
Living R&D architecture decisions:
[RD_ARCHITECTURE_DECISIONS.md](documents/RD_ARCHITECTURE_DECISIONS.md).
