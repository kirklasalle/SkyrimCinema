# Operator-Editor Filmmaking Guide — *Skyrim Cinema*

> **Who this guide is for:** In single-crew virtual filmmaking, **you wear two hats**:
> 1. **Camera Operator (*Acquisition*)** — blocking cameras, selecting focal lengths, pulling focus & T-stops, locking off coverage, and capturing clean video/stills.
> 2. **Editor (*Finishing*)** — assembling takes and stills on Timeline V1/A1, cutting on action, mixing game audio, adding dissolves/titles, and exporting the final **Deliverable**.
>
> Together, that role is the **Operator-Editor**.

---

## 1. Cinema Nomenclature & Quick Glossary

| Term | Plain Meaning | How It Maps in *Skyrim Cinema* |
|---|---|---|
| **Operator-Editor** | A solo filmmaker handling both camera acquisition and editorial assembly. | Record / Camera Operator workflows -> Edit (NLE) & Export tabs. |
| **Acquisition** | Gathering raw camera angles, B-roll, sound, and clean reference stills on set. | Recording `.mp4` + `.sctake.json` + `.screplay` v2 and taking framebuffer PNG screenshots. |
| **Coverage** | All camera angles shot of a scene (Master, Mediums, Over-the-Shoulder, Inserts) so the editor always has clean cutaways. | Built-in profiles default to **2 Cameras (`Camera 1`, `Camera 2`)** with editable labels, expandable up to **4 Cameras (`[1]`–`[4]`)** via `+ Add Cam`. |
| **Blocking** | Deciding where actors stand and where each camera sits before rolling. | Clicking a camera row or turning ON **Director's Blocking Mode (Live 3D Cam)** (checkbox or **`Shift+F11`**, avoiding `F9` Quickload). While ON, `Esc` or `Shift+F8` toggles unobstructed flying vs. the Director NLE panel; toggling Blocking Mode OFF confirms your setup so `Esc` / `Shift+F8` returns full gameplay control. |
| **Lock-Off** (*Locked-Off Camera*) | Locking a camera's position, pan/tilt, and lens down so nothing bumps it out of alignment during action or dialogue. | Pressing **`L`** or clicking **`Lock Off`** on any camera (`[LOCKED]`). Choose **Tripod Lock** (planted in the world) or **Follow Lock** (tracks the actor). |
| **Slate / Reference Still** | A still frame used to mark scenes, build title cards, check lighting, or drop into the timeline as a graphic beat. | Clicking **`Screenshot`** on the Record Live Monitor, Edit (NLE) Video Monitor, or Camera Viewfinder (`screencapture-000.png`) — saved cleanly as a PNG and usable right on Timeline V1! |
| **Framing Guides** | Action-safe / Title-safe boxes (`Guides`), **Rule of Thirds** (`Thirds`), and rotatable **Golden Ratio / Fibonacci Spiral** (`Golden` + `Rot 0/90/180/270`) inside monitors for stronger composition. | Toggle **`Guides`**, **`Thirds`**, **`Golden`**, and click **`Rot 0`** (rotates 90° clockwise per click) in the NLE Video Monitor, Record Live Monitor, Pop-Out Monitor, or Viewfinder. |
| **Focus Pull (Rack Focus)** | Shifting the sharp focal plane smoothly from foreground to background (or one speaker to another). | **`Shift+Ctrl+F` + Scroll** (or the `Focus Pull` slider). |
| **Pulling Stops (Aperture / T-Stop)** | Opening or closing the iris (`f/1.4` to `f/16`) to trade exposure brightness against Depth of Field. | **`Shift+Ctrl+V` + Scroll** (or the `f-Stop` slider). |
| **Whip Pan (Swish Pan)** | A fast, high-velocity camera pan transitioning sharply between two framings (`Key A -> Key B`). | Built into **`whip_pan` / `whip_snap`** rigs & shot `#27 Whip Pan 120-Deg Snap Reveal` inside **Cinematic Shot Library**. |
| **Player POV (1st/3rd Free)** | Live native Skyrim camera keeping player zoom-out, overhead spin, and `F` 1st/3rd toggle completely unbroken while recording. | Select **`Player POV (1st/3rd Free)`** (or load **`#20 Dragon Soul Live`**) + optional **`Hide Game HUD on Rec`** for seamless 3rd->1st soul-absorption sweeps. |
| **Dolly Zoom ("Vertigo Shot")** | Moving the camera physically closer/farther while zooming the lens the opposite way so the subject stays the same size while the background warps. | Combining **WASD dolly (`W/S`)** with **`Shift+Ctrl+Z` + Scroll** lens zoom (`8mm–200mm`). |
| **Safe Guides, Thirds & Golden** | Action-safe / Title-safe interior boxes, 3×3 Rule of Thirds lines, and `0.382 / 0.618` Golden Ratio + rotatable 90° CW Spiral overlays. | Toggle **`Guides`**, **`Thirds`**, or **`Golden`** + click **`Rot 0/90/180/270`** right next to each other in any monitor or viewfinder. |
| **B-Roll** | Cutaway, landscape, or detail footage intercut over dialogue or narration to cover edits and add atmosphere. | Secondary rigs (like `detail`, `wide`, `low`) or `4.0s` still frames on Timeline V1. |
| **Deliverable** | The finished, reviewed master video (`.mp4` or lossless `.png` sequence) + `.scproj.json` project file ready to publish. | Generated from the **Export** tab. |

---

## 2. Lenses & 35mm Full-Frame Focal Lengths (`8mm` – `200mm`)

Focal length (measured in **millimeters**) determines both **how wide the lens sees** (Horizontal Field of View) and **how space compresses** between foreground and background:

| Focal Length | Lens Class | Full-Frame HFOV | Perspective & Feel | Best Skyrim Use |
|---|---|---|---|---|
| **8mm – 12mm** | Ultra-Wide / Fisheye | `~132° – 113°` | Dramatic depth stretch; walls & mountains feel massive; close objects loom large. | Tight tavern interiors, sweeping cavern scale, towering dragons, POV action. |
| **14mm – 24mm** | Wide | `~104° – 74°` | Natural environmental expanse while holding clear spatial layout. | Establishing shots, **Master Wide** two-shots, horseback & dungeon exploration. |
| **28mm – 35mm** | Wide-Standard | `~65° – 54°` | Classic documentary & Spielberg blocking lens; characters sit comfortably inside their world. | Walk-and-talk following, dynamic medium-wide combat coverage. |
| **40mm – 58mm** | Standard ("Human Eye") | `~48° – 35°` | Minimal distortion, natural facial proportions, grounded realism. | Everyday dialogue mediums, honest character observation, neutral narrative beats. |
| **65mm – 100mm** | Portrait / Short Tele | `~31° – 20°` | Flattering facial compression and creamy background blur at wide stops (`f/1.4–f/2.8`). | Close-ups (`speaker-a` / `speaker-b`), over-the-shoulder tension, emotional beats. |
| **120mm – 200mm** | Telephoto | `~17° – 10°` | Strong background compression (distant mountains pull close behind your subject) and razor-thin Depth of Field. | Dramatic vistas, sniper/hunter eavesdropping, isolating armor & sword details. |

> **Operator Tip:** Wide lenses (`14–28mm`) hide camera shake and keep fast action readable. Long lenses (`85–200mm`) compress backgrounds tightly and amplify thin-lens Depth of Field blur — lock them off on a **Tripod** or slow smooth follow!
>
> **Real-Time Live Lens Pulling During Recording:** You are never locked into a single focal length once the red `[REC]` badge appears. While rolling live (`Shift+F6`), use **`Shift+Ctrl+Z/F/V + Scroll`** or open the panel (`Shift+F8`) and drag **Lens Zoom (`8mm–200mm`)**, **Focus Pull**, **f-Stop**, or **Dutch Roll** in real time. For example, load **`15 360-Deg Hero Orbit`**, start recording, and pull progressively through multiple focal lengths (`24mm -> 50mm -> 85mm`) mid-orbit to sweep seamlessly from an environmental reveal into an intimate portrait in one unbroken `1080p30` take (`0` dropped frames).

---

## 3. Aperture (`T-Stops`), Exposure & Focus Pulling

*Skyrim Cinema* simulates a real **22-stop T-stop ladder (`f/1.4` to `f/16`)** paired with **35mm thin-lens hyperfocal Depth of Field**:

- **Wide Aperture (`f/1.4`, `f/2.0`, `f/2.8`):**
  - Lets in maximum light (**brighter exposure**).
  - Creates a **shallow focal plane** (subject crisp, foreground/background melted into smooth bokeh).
  - Requires deliberate **Focus Pulling (`Shift+Ctrl+F` + Scroll)** or **Auto Focus** when subjects move toward/away from camera.
- **Balanced Aperture (`f/4.0`, `f/5.6`):**
  - Neutral `1.0×` exposure (`f/4.0`), clean subject separation on `50mm–85mm` without losing eyes/ears to blur.
- **Stopped Down (`f/8.0`, `f/11`, `f/16`):**
  - Darker exposure, **deep Depth of Field** (both foreground hero and distant Bleak Falls Barrow stay crisp simultaneously). Great for bright exteriors, establishing masters, and deep-focus interiors.

---

## 4. Camera Shots, Angles & Movements

### Essential Shot Sizes
1. **Extreme Wide / Establishing (EWS / LS):** Shows Hold, road, weather, and geography — tells the viewer *where* and *when* the scene happens.
2. **Full Shot (FS) / Master:** Frames the entire character head-to-toe or both actors together so every movement and spatial relationship is clear.
3. **Medium Shot (MS):** Waist-up framing — the workhorse shot for Skyrim dialogue and body language.
4. **Over-the-Shoulder (OTS):** Shoots past Speaker B's shoulder (`shoulder` rig) onto Speaker A — immediately locks the audience into the conversation.
5. **Close-Up (CU) & Insert Detail:** Chest/shoulders-up for emotion, or tight focus (`85mm–135mm`) on a drawn blade, alchemy bottle, lockpick, or shrine.

### Meaningful Camera Angles
- **Eye-Level:** Neutral, empathetic, natural audience perspective.
- **Low Angle (tilted up):** Makes a dragon, Jarl, or armored hero look powerful, heroic, or imposing.
- **High Angle (tilted down):** Makes a character look vulnerable, trapped, outnumbered, or shows tactical battlefield layout.
- **Dutch Angle (Rolled Horizon):** Subtle horizon tilt conveying disorientation, corruption, or dread.

### Classic Camera Movements
- **Pan / Tilt:** Pivoting camera left/right or up/down from a fixed tripod head (`RMB drag` or `Arrow Keys`).
- **Dolly (Forward/Back — `W/S`) & Truck (Left/Right — `A/D`):** Moving the entire camera smoothly toward, away from, or parallel to the subject.
- **Pedestal / Boom (`Space` / `C`):** Raising or lowering the entire rig vertically like a crane/jib.
- **Orbit:** Circling around an anchored character while holding them centered (`3rd-Person RMB` / `orbit` rig).

---

## 5. Long-Time Rules of Thumb for Filmmakers

1. **The Coverage Pyramid (Master -> Mediums -> Close-Ups):** Always establish geography first with a Wide **Master**, cut into **Medium / OTS** pairs for story, and save tight **Close-Ups** (`85mm+`) for the emotional peak of the beat.
2. **The 180-Degree Line of Action:** Imagine an invisible line between two speaking characters. Keep your conversation rigs on **one side** of that line so Speaker A always looks right-to-left and Speaker B always looks left-to-right across cuts. Crossing the line disorients the viewer unless bridged by a neutral front shot or walking move.
3. **The 30-Degree Rule:** When cutting between two shots of the **same character**, change camera angle by at least `30°` or change shot size noticeably (e.g., Medium -> Close-Up). Cutting between nearly identical angles causes a jarring "jump cut".
4. **Rule of Thirds & Look Room:** Place eyes on the upper third line. If an actor is looking left (or walking right), give them **lead / look room** ahead of their gaze rather than jamming their nose against the frame edge.
5. **Watch Your Headroom & Horizon:** Leave subtle breathing room above helmets (`5%–10%`) inside the **Safe Guides**, and keep horizons level unless a Dutch tilt is intentional.
6. **Lock It Off Before You Roll:** Hand-held wiggle feels cheap if unintentional. Once a shot is framed, **Lock Off (`L`)** on a **Tripod Lock** (static tableau) or **Follow Lock** (clean tracking) before clicking **Start Take**.
7. **Cut on Action:** In **Edit (NLE)**, trim clips so cuts happen mid-gesture (raising a shield, turning a head, stepping onto a bridge) — the eye follows the motion seamlessly across the edit!

---

## 6. Quickstart Cheat Sheet: Simple Shot to Export

> Want a one-take test video in 2 minutes? Follow these 6 steps — or scroll to **[Section 7](#7-complete-start-to-finish-operator-editor-tutorial)** for the complete feature-by-feature walkthrough.

1. **`Shift+F8` (Open Studio):** Verify **`Skyrim Cinema Ready`** top-left, then open **Record**.
2. **Block (`Shift+F11`):** Click `[1]` or toggle **`DIRECTOR'S BLOCKING MODE (Live 3D Cam)`** ON → **`Esc`** to fly (`WASD+Space/C` + `RMB`) → **`F`** to see 3D camera props → **`L`** to Lock Off → click **`Exit Blocking`** + **`Esc`**.
3. **Roll & Stop (`Shift+F6` → `Shift+F10`):** Record `15s–45s` of live gameplay + 48 kHz audio; finalize with **`Shift+F10`**.
4. **Cut (`Edit (NLE)`):** Click **`+`** next to your take, preview with **`Space`** / **`J/K/L`**, switch **`[1]`–`[2]`** with **`A: Cut & Continue`**, split with **`C`**, and add a **`Cross Dissolve`**.
5. **Finish & Render (`Export`):** Keep **`Include Game Audio`**, optionally add **Master Fade In/Out (`1.0s`)** and a **Lower-Third Title**, and click **`Render Final MP4 / PNG Video`**.
6. **Review:** Click **`Play`** inside **Rendered Exports**.

---

## 7. Complete Start-to-Finish Operator-Editor Tutorial

<p align="center">
  <img src="screenshots/SkyrimCinema_Director-NLE_Record_UI_05.jpg" alt="Record Studio showing Director's Blocking Mode card, 2-camera blocking table, Live Camera Monitor, and Takes/Stills drawer" width="48%" />
  &nbsp;
  <img src="screenshots/SkyrimCinema_Director-NLE_Record_UI_06.jpg" alt="Record Studio with Takes collapsed and expanded Live Camera Monitor with framing guides" width="48%" />
</p>

### Step 1: Multi-Cam Blocking & Lock-Off (`1`–`4` Cameras, `2` by Default)
1. Launch Skyrim via SKSE64 and confirm the top-left startup badge: **`Skyrim Cinema Ready | Panel: Shift+F8 | Blocking: Shift+F11 | Rec: Shift+F6`**.
2. Press **`Shift+F8`** to open Director NLE on the **Record** tab (all built-in profiles start with **2 Cameras**: `Camera 1` and `Camera 2`, with editable **Camera Label** names and **`+ Add Cam`** / **`- Remove Cam`** for `1`–`4` cameras; collapse the right-hand Takes drawer with **`Hide Takes >>`** anytime).
3. Click any camera row (`[1]`–`[4]`) or toggle the framed **`DIRECTOR'S BLOCKING MODE (Live 3D Cam)`** studio card ON (button **`Enter Blocking Mode (Shift+F11)`** or **`Shift+F11`**) to enter full Blocking Mode.

<p align="center">
  <img src="screenshots/SkyrimCinema_In-Game_Blocking_Cam1.jpg" alt="Director's Blocking Mode 3rd-Person Set Observer — Camera 1 (57mm) active wireframe camera, frustum, and focal plane" width="48%" />
  &nbsp;
  <img src="screenshots/SkyrimCinema_In-Game_Blocking_Cam2.jpg" alt="Director's Blocking Mode 3rd-Person Set Observer — Switched live to Camera 2 (43mm)" width="48%" />
</p>

4. **Full Director's Blocking Mode Workflow:**
   - While **`DIRECTOR'S BLOCKING MODE (Live 3D Cam)`** is **ON**, a subtle **icy-blue/white ambient glow** borders the screen and Skyrim gameplay inputs remain suspended. Click **`Fly Full-Screen (Esc)`** or press **`Esc`** / **`Shift+F8`** anytime to hide the panel for unobstructed full-screen framing, or press **`Esc`** / **`Shift+F8`** again to reopen the panel without losing Blocking Mode.
   - Toggle **`1st-P / 3rd-P` (`F`)**: in **3rd-Person Set Observer**, you see wireframe cinema cameras (`amber` = active cam, `magenta` = focus plane, `cyan` = lens frustum) positioned right around your actors!
   - Use **`WASD` + `Space`/`C`** (`Ctrl` = fine slow precision, `Alt` = fast crane sweep) and **`RMB Drag` / `Arrow Keys`** to compose the shot.
   - Tune optics: **`Shift+Ctrl+Z` + Scroll** (`8mm`–`200mm` real prime detents), **`Shift+Ctrl+F` + Scroll** (Pull Focus), **`Shift+Ctrl+V` + Scroll** (Pull T-Stop).
   - Once framed, press **`L`** (or click **`Lock Off`**) and choose **Tripod Lock** (stays planted right there in Skyrim space) or **Follow Lock** (stays locked relative to your character).
   - **Confirm & Exit Blocking Mode:** Uncheck **`DIRECTOR'S BLOCKING MODE (Live 3D Cam)`** or click **`Exit Blocking`** in the Record card (or click **`Exit Blocking Mode`** in the Viewfinder / press **`Shift+F11`**) to confirm placement and restore Skyrim's camera — then press **`Esc`** or **`Shift+F8`** to close the panel and regain full normal gameplay controls alongside standard **`Shift+F6`** (Record), **`Shift+F7`** (Pause/Resume), and **`Shift+F10`** (Stop).
5. Repeat on **`[2]`** (and **`[3]`–`[4]`** if added). Type a name into the Setup Name box and click **`Save Rig Setup`** to save all locked cameras cleanly into `profiles\*.json` for future scenes!

### Step 2: Acquisition (Video Takes, Live Lens Pulls, Keyframes & Clean Stills)
- Optionally pick any preset from **Record -> Cinematic Shot Library (31 Shots)** (`Load Shot` for manual framing/lens changes, or `Arm Move on Rec` to animate keyframed camera/lens moves automatically on `Shift+F6`), or switch to **`Player POV (1st/3rd Free)`** with **`Hide Game HUD on Rec`** for live 1st/3rd-person Dragon Soul sequences.
- Want custom choreography? Open **Keyframe Choreography Studio** beneath the Shot Library, frame Keyframe A -> click **`+ Capture Key`**, move to Keyframe B at `Time (s)` -> select `Easing` (`smoothstep`, `linear`, `ease_in_out`, `whip_snap`, `hold`) or `POV Snap` -> **`+ Capture Key`**, audition cleanly with **`Live Scrub Preview`**, click **`Arm on Rec`**, or persist via **`Save to Library`** (`custom_*.json`).
- Watch the live pre-overlay camera feed directly inside the Record tab's **Live Camera Monitor** (drag the bottom bar up/down to resize, click **`Hide Takes >>`** to snap compactly to `~680px`, toggle `Safe`, `Thirds`, `Golden` + `Rot 0/90/180/270`, or `Pop-Out`).
- Click **`Screenshot`** in the **Record Live Monitor**, **Camera Viewfinder**, or **Edit (NLE) Video Monitor** any time to save a PNG still (`screencapture-000.png`) directly to your configured **Screenshots Folder** (*Settings -> Project -> Screenshots Folder*) — it automatically appears with `[IMG]` in Takes & the Edit Media Bin.
- Press **`Shift+F6`** to roll H.264+48 kHz AAC `.mp4` + `.screplay` v2 acquisition (`Shift+F7` Pause, `Shift+F10` Stop). You can dynamically pull focal length (`8mm–200mm`), focus distance, T-stop, and Dutch Roll live in real time mid-take (great during **`15 360-Deg Hero Orbit`** or **`360-Deg Center Panorama`**) without stopping capture or dropping frames.

### Step 3: Edit (NLE) & Deliverable Export
1. Switch to **Edit (NLE)** (`Edit (NLE) ->`). Filter takes or `[IMG]` stills in the auto-filling **Media Bin** and drag (or click `+`) onto Timeline **V1** (stills land at your configured **Default Still Clip Duration**, `4.0s` default — trim edges to beat, e.g., `2.5s`, with `Fade Black` Start FX).
2. Switch between `[1]`–`[4]` rigs in the 2-row **Video Monitor** with **`A: Cut & Continue`** (`A`) or **`Live Cut`**, audition game audio via **`Monitor Audio`** + **`Vol`** + stereo L/R meter, capture hero still frames directly from the NLE monitor via **`Screenshot`**, or edit clip Speed, Volume, Opacity, and Transitions (`Cross Dissolve`, `Fade Black`, `Wipe`) in the Clip Inspector.
3. Click **`Proceed to Export ->`**. Your **Active Project** banner automatically informs the deliverable filename (`<ProjectName>_<SceneSlate>.mp4`) and Exports folder (click **`Sync All from Project (Name + Lower-Third)`** anytime to push Project Name + Slate + Director into Lower-Third Broadcast Studio). Set **Master Fade In/Out (`1.0s–1.5s`)**, dial **Master Audio Gain (`0%–200%`)** or enable **Peak Normalize (`-1 dBFS`)**, click **`Render Final MP4 / PNG Video`**, and screen immediately with **Rendered Exports → `Play`**.

> For a button-by-button UI reference (including **Settings** sub-tabs `Project`, `Workspace & Theme`, `Workflow`, `Hotkeys`, and `System & Diagnostics`), see the **[User Guide](./USER_GUIDE.md#4-tab-by-tab-interface-reference)**.
