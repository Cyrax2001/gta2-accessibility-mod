# GTA 2 Accessibility Mod — Controls (English)

## Language
- **`Shift + L`** — Toggle between **English** and **Spanish** anytime (menus, pause, or gameplay). Automatically matches GTA 2's language on startup.

## Smart Mission Objectives
- **`O`** — Lock the nearest active mission objective, or read live distance, cardinal direction, and elevation (`above` / `below`).
- **`Shift + O`** — Cycle between multiple simultaneous active mission objectives (instantly reroutes Auto-Walk / Auto-Drive if running).

## Map-Wide Object Scanner
- **`Shift + ,` / `Shift + .`** — Switch scanner category:
  - `All`
  - `Objectives` (active radar arrows)
  - `Phones`
  - `Weapons and pickups`
  - `Vehicles` (includes passenger trains with live `Train, stopped, boardable` / `Train, moving` status)
  - `Pedestrians`
  - `Buildings` (Save game, Respray / Bomb / Mine / Oil slick / Machine gun shops, Cranes, Crushers, Train stations, Bus stops, Churches, Hospitals, Police stations, landmarks with district)
  - `Districts`
- **`,` / `.`** — Cycle items in the current category. Selecting a pedestrian or vehicle within reach automatically turns and aims at them right away (no Auto-Walk required).

## Autonomous Navigation
- **`W`** — Toggle **Auto-Walk** (on foot) or **Auto-Drive** (in vehicle) toward the selected or locked target.
  - Driving to any Car Shop automatically drives through the garage bay and rolls out into open ground so both doors stay clear.
  - Walking to a boardable train automatically snaps to the adjacent station platform.
- **`Shift + W`** — Cycle autopilot profile:
  - On foot: `Normal` / `Fast`
  - In vehicle: `Normal` / `Fast` / `Follow`
- **`D`** *(in vehicle)* — Toggle **Run-Over** pursuit toward the selected pedestrian or on-foot mission target.
- **Arrow keys (or Space in vehicle)** — Immediately cancel autopilot and resume manual control.

## Combat, Auto-Aim & Audio Cues
- **Global Hitmarker** — Always active (with Auto-Aim ON or OFF): crisp dual-snap sound whenever any shot or blast damages a pedestrian or vehicle, plus a kill confirmation chime on elimination.
- **`F`** — Toggle continuous **Auto-Aim** (on foot & vehicle weapons/360° turrets; no Auto-Walk or Fire hold required).
  - Rotating with `Left` / `Right` while Auto-Aim is ON emits distinct cues per target type:
    - Pedestrian: warm high blip
    - Empty vehicle: resonant low metallic ping
    - Occupied vehicle: metallic ping + bright chime
    - Destructible mission object: dry hollow knock
    - Multi-target AoE blast (2+ targets / occupied vehicle with explosive/AoE weapon): ascending 4-note power arpeggio
- **`Shift + F`** — Cycle Auto-Aim filter: `Enemies` / `Selected target` / `All`.
- **`Shift + C`** — Mute or unmute stereo audio cues.

## Trains & Blocked Door Alerts
- **Trains:** Plays a station chime and announces `"Train stopped, boardable"` when a nearby train stops while you are on foot, and `"Train stopped, you can exit"` at each stop while riding.
- **Blocked Doors:** Pressing `Enter` in a stopped car whose doors are blocked by walls or obstacles announces `"Doors blocked, move forward or back"`.

## Message History Buffers (Works While Paused)
- **`Shift + PageUp` / `Shift + PageDown`** — Switch category (`All`, `Missions`, `Alerts`, `Events`, `Loot`, `Navigation`).
- **`PageUp` / `PageDown`** — Previous / next message.
- **`Home` / `End`** — Oldest / newest message.

## Quick HUD Queries & Speech Control
- **`A`** — Equipped weapon ammo
- **`S`** — Police wanted level
- **`H`** — Health, armor, and vehicle integrity
- **`T`** — Active mission timer and counter
- **`M`** — Money, multiplier, and lives
- **`G`** — Gang respect levels
- **`V`** — Quick status summary (vehicle/on foot, zone, coordinates, autopilot, Auto-Aim)
- **`Backspace`** — Silence speech immediately (works while paused)
- **`Shift + D`** — Save full diagnostic scene snapshot to `gta2_access.log`
