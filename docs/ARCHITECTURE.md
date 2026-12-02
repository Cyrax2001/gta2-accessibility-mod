# Architecture Overview

## Loading Mechanism (`dplayx.dll` Proxy)
`gta2.exe` (Rockstar Classics v9.60, 32-bit x86, fixed image base `0x00400000`) imports `DirectPlayCreate` (ordinal 1) and `DirectPlayLobbyCreateA` (ordinal 5) from `dplayx.dll`. Placing our 32-bit `dplayx.dll` next to `gta2.exe` causes Windows to load the mod before the main loop starts while transparently forwarding DirectPlay calls to `%SystemRoot%\System32\dplayx.dll` (or returning `DPERR_UNAVAILABLE` cleanly on Windows 10/11 when DirectPlay is absent).

On `DLL_PROCESS_ATTACH`, `InstallHooks()` validates the executable filename, initializes the crash-safe rotating logger (`gta2_access.log`) and localization (`i18n`), and applies **11 verified `rel32` `CALL` (`0xE8`) patches** (each checking both opcode and exact original target address before patching):

| # | Hook | Patch Site | Original Target | Purpose |
|---:|---|---|---|---|
| 1 | `FrontendTick` | `0x004D1557` | `0x0045A320` | Menu screens, dynamic options, text input, intro video |
| 2 | `HudBriefWrap1` | `0x004C64E2` | `0x004C2450` | Mission briefing & radio text (path 1) |
| 3 | `HudBriefWrap2` | `0x004C6596` | `0x004C2450` | Mission briefing & radio text (path 2) |
| 4 | `HudBriefWrap3` | `0x004C661B` | `0x004C2450` | Mission briefing & radio text (path 3) |
| 5 | `HudBigMessage` | `0x004C609D` | `0x004C5FE0` | Center banners (`WASTED`, `BUSTED`, `JOB COMPLETE`, etc.) |
| 6 | `HudPickup` | `0x004C6A31` | `0x004C69D0` | Weapon / item pickup announcements |
| 7 | `HudTicker` | `0x004C6A99` | `0x004C6A60` | Lower status ticker notifications |
| 8 | `HudZoneName` | `0x004C6B48` | `0x004C6AD0` | District & zone transitions |
| 9 | `PauseOverlayFind` | `0x004CA090` | `0x004C23A0` | In-game pause detection |
| 10 | `HudTick` | `0x004CAB94` | `0x004C6B70` | Per-frame HUD state transitions, train alerts, compass, hotkeys |
| 11 | `PlayerControls` | `0x00462812` | `0x004A4930` | Input pipeline: Auto-Walk, Auto-Drive, Auto-Aim, HitMarker, blocked doors |

---

## Module Breakdown (`src/`)

- **`game_api.h`** — Verified globals, fixed-point constants (`1.0 block = 16384`), native `__thiscall` wrappers (`Map::CheckStepBlocked 0x004656D0`, `Map::HasLineOfSight 0x00469F90`, `Car::GetAttachmentSprite 0x004BE980`, `TrainManager::GetLeadCar 0x004B1B40`, `Car::GetSpeed 0x00421D90`), GXT glyph decoding, gang resolution, and HUD timer/counter readers.
- **`i18n.h / .cpp`** — Lightweight EN/ES localization synced with GTA 2's active language byte (`0x005E9808`) and registry (`HKCU\Software\DMA Design Ltd\GTA2\Option\language`), with manual `Shift + L` override.
- **`audio_cues.h / .cpp`** — Lock-minimal 16-voice stereo 44.1 kHz WinMM PCM synthesizer (`waveOut`) using constant-power panning and soft attack/release envelopes for 16 distinct combat and navigation cues.
- **`scanner.h / .cpp`** — Map-wide entity/zone scanner with cached 3D reachability flood-fill, Pool 2 interactive facility classification (Car Shops `model 130` via `obj+0x26`, Cranes `137`, Crushers `143`), live passenger train deduplication (`model 59`), and `O(1)` explicit selection lookup for real-time combat.
- **`autowalk.h / .cpp`** — 3D `(x, y, z)` A\* foot pathfinder built directly on GTA 2's native step-collision checks, with `Normal` / `Fast` profiles, proactive car jumping, anti-wedge corner recovery, and train platform snapping.
- **`autodrive.h / .cpp`** — 3D road-aware vehicle A\* pathfinder + pure-pursuit lookahead controller, curvature speed control, reactive traffic/pedestrian avoidance, 3-point turnaround, Run-Over pursuit, and 2-phase Car Shop drive-through exit.
- **`autoaim.h / .cpp`** — Continuous passive aiming (on-foot rotation + 360° vehicle turrets + fixed car machine guns), axial crosshair sweep with destructible-type audio cues and AoE blast counting, instant buffer-selection auto-face, explosive safety guard, and global frame-by-frame HitMarker/KillConfirm detection.
- **`buffers.h / .cpp`** — 6-channel ring buffers storing up to 80 recent messages per category, navigable even while paused.
- **`logger.h / .cpp`** — Crash-safe UTF-8 file logger with rotating backups (`_prev1`, `_prev2`), live breadcrumbs, and Vectored/Unhandled exception capture.

---

## Per-Frame Control Pipeline (`Hook_PlayerControls`)

```text
Raw Game Input (controlBits)
        │
        ├──► AutoDrive::ProcessControls (if driving & active)
        │       └──► Car Shop drive-through / Road A* / Run-Over
        ├──► AutoWalk::ProcessControls  (if on foot & active)
        │       └──► 3D A* / Obstacle hurdle / Train platform snap
        │
        ├──► AutoAim::TickCombatFeedback (ALWAYS active)
        │       └──► Global HitMarker & KillConfirm snapshot diff
        │
        ├──► AutoAim::ProcessControls   (if Auto-Aim enabled)
        │       └──► Axial sweep cues / 3D LOS lock / Ped & Turret aim / Blast guard
        │
        ├──► Blocked Car Door & Moving Train exit check
        │
        └──► Orig_PlayerControls(localPlayer, finalBits)
```
