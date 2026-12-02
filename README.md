# GTA 2 Screen Reader Accessibility Mod

[Leer en español](README.es.md) · [Full Controls Reference (EN)](docs/CONTROLS.md) · [Guía de Controles (ES)](docs/CONTROLES.md)

A comprehensive, zero-external-dependency C++17 screen-reader and audio-navigation accessibility mod for **Grand Theft Auto 2 (Rockstar Classics freeware v9.60)**, enabling blind and visually impaired players to play GTA 2 from startup menus through full free-roam exploration, missions, driving, trains, workshops, and combat.

Loaded transparently as a 32-bit `dplayx.dll` proxy alongside `gta2.exe`, the mod speaks through **Tolk** (NVDA, JAWS, System Access, SuperNova, with automatic Windows SAPI 5 fallback) and synthesizes low-latency 44.1 kHz stereo combat and navigation audio cues directly over WinMM.

## Design Principles

- **Faithful single-player accessibility:** Preserves GTA 2's native rules, 3D physics, line-of-sight checks, and progression while translating visual navigation, combat feedback, and HUD information into speech and stereo audio cues.
- **Clean and 100% reversible:** Never modifies any original GTA 2 files; removing the added DLL files restores the stock installation completely.
- **Screen-reader friendly by default:** Clean, structured announcements with 6-category history buffers, live English/Spanish switching (`Shift + L`), and instant speech interruption (`Backspace`).

---

## Key Features

### Full Screen Reader Coverage & Bilingual Localization (EN / ES)
- **Automatic Language Detection + Live Toggle:** Detects GTA 2's active language on startup and supports instant switching between **English** and **Spanish** anytime (menus, pause, or gameplay) with **`Shift + L`**.
- **Complete UI & HUD Reading:** Main menus, dynamic options, player name input, intro video, pause/quit prompts, mission briefings, big banners (`WASTED`, `BUSTED`, `JOB COMPLETE`, `KILL FRENZY`), tickers, pickups, district names, weapon changes, wanted levels, progressive vehicle damage alerts, and mission timers/counters.
- **6-Category Message History Buffers:** Browse past announcements even while paused (`All`, `Missions`, `Alerts`, `Events`, `Loot`, `Navigation`).

### Map-Wide Scene Scanner, Trains & Smart Mission Tracking
- **8 Map-Wide Categories:** `All`, `Objectives`, `Phones`, `Weapons and pickups`, `Vehicles`, `Pedestrians`, `Buildings`, and `Districts` — with 3D reachability filtering and district disambiguation for all Car Shops (`Respray`, `Bomb`, `Mine`, `Oil slick`, `Machine gun`), Cranes, Crushers, Train Stations, Bus Stops, Hospitals, Churches, Police Stations, and Save Points.
- **Live Passenger Trains:** Passenger train coaches appear in `Vehicles` with real-time boardability (`Train, stopped, boardable` vs `Train, moving`). Automatically plays a station chime and announces when a nearby train stops at your platform or when the train you're riding stops so you can exit.
- **Smart Mission Objective Key (`O` / `Shift + O`):** Locks onto active mission radar arrows, cycles between simultaneous objectives, and reports live distance, cardinal direction, and elevation (`above` / `below`).

### Autonomous 3D Navigation (Auto-Walk & Auto-Drive)
- **3D A\* Auto-Walk (`W` on foot):** Uses GTA 2's native 3D collision checks across ramps, stairs, bridges, and overpasses. Includes `Normal` and `Fast` profiles (`Shift + W`), proactive vehicle-hurdling, anti-wedge recovery, and station-platform snapping for boardable trains.
- **Road-Aware 3D Auto-Drive (`W` in vehicles):** Respects traffic lanes, curves, reactive traffic/pedestrian avoidance, `Normal` / `Fast` / `Follow` profiles (`Shift + W`), and dedicated **Run-Over** pursuit (`D`).
- **Car Shop Drive-Through & Blocked Door Alerts:** Automatically drives *all the way through* narrow 1-tile Car Shop tunnels onto open ground so both doors remain unobstructed. If you press `Enter` inside a stopped car whose doors are blocked by walls or obstacles, the mod immediately announces **"Doors blocked, move forward or back"**.
- **Continuous Debounced Compass:** Announces cardinal direction changes smoothly on foot or in vehicles, automatically quieted during active combat tracking.

### Continuous Passive Auto-Aim, Instant Buffer Aim & Global Hitmarker
- **Instant Aim on Scanner Selection (`,` / `.`):** Selecting any pedestrian or vehicle within reach from the scanner immediately rotates your character (or vehicle turret) to face and aim at them — no Auto-Walk required.
- **Continuous Passive Auto-Aim (`F` / `Shift + F`):** Automatically tracks targets in weapon range and native 3D line of sight without requiring Auto-Walk or holding Fire. Supports on-foot weapons, 360° vehicle turrets (Tank, Army Jeep, Fire Truck), car machine guns, and rear-pursuer radar for Mines / Oil Slick.
- **Axial Crosshair Sweep with Destructible Audio Cues:** Rotating on your axis (`Left` / `Right`) with Auto-Aim enabled plays distinct synthesized cues for pedestrians, empty vehicles, occupied vehicles, destructible mission objects, and an ascending 4-note power arpeggio when an AoE/explosive shot will hit 2+ targets.
- **Global Dual-Snap Hitmarker & Kill Confirm:** Works whether Auto-Aim is ON or OFF — every shot or explosion that damages a pedestrian or vehicle triggers an unmistakable hitmarker snap, plus a kill chime on elimination, explosive self-damage protection (`Too close`), burning car alerts (`Get back!`), and optimal grenade/molotov release pings.

---

## Controls Quick Reference

For the full printable guide, see [docs/CONTROLS.md](docs/CONTROLS.md) (English) or [docs/CONTROLES.md](docs/CONTROLES.md) (Español).

| Key | Action |
| :--- | :--- |
| **`Shift + L`** | Toggle language (**English / Spanish**) anytime (menus, pause, or gameplay) |
| **`O` / `Shift + O`** | Lock/query mission objective / Cycle simultaneous mission objectives |
| **`Shift + ,` / `Shift + .`** | Switch scanner category |
| **`,` / `.`** | Cycle items (auto-aims at pedestrians & vehicles in reach immediately) |
| **`W` / `Shift + W`** | Toggle Auto-Walk or Auto-Drive / Cycle speed/follow profile |
| **`D`** (in vehicle) | Toggle Run-Over mode toward selected pedestrian / mission target |
| **`F` / `Shift + F`** | Toggle continuous Auto-Aim / Cycle filter (`Enemies` / `Selected target` / `All`) |
| **`Shift + C`** | Toggle stereo combat & navigation audio cues |
| **`PgUp` / `PgDn` / `Home` / `End`** | Browse message buffer history (`Shift + PgUp/PgDn` switches category) |
| **`A` / `S` / `H` / `T` / `M` / `G` / `V`** | Quick HUD status: Ammo / Wanted / Health / Timer / Money / Gangs / Summary |
| **`Backspace`** | Silence speech immediately |
| **`Shift + D`** | Save full scene diagnostic snapshot to `gta2_access.log` |

---

## Installation (Players)

1. Obtain **Grand Theft Auto 2 (Rockstar Classics v9.60)**.
2. Download the latest `GTA2_Accessibility_Mod_v1.0.0.zip` from the [GitHub Releases page](https://github.com/Cyrax2001/gta2-accessibility-mod/releases/latest).
3. Extract all DLL files from the ZIP (**`dplayx.dll`**, **`Tolk.dll`**, **`nvdaControllerClient32.dll`**, **`SAAPI32.dll`**, and **`dolapi32.dll`**) into the same folder as `gta2.exe`.
   - Direct support for **NVDA, JAWS, System Access, Dolphin SuperNova**, and automatic **Windows SAPI 5** fallback works out of the box with no extra screen-reader downloads.
4. *(Recommended on Windows 10/11)* Place 32-bit [dgVoodoo 2](http://dege.freeweb.hu/) DirectX 7 DLLs (`DDraw.dll`, `D3DImm.dll`, `dgVoodoo.conf`) next to `gta2.exe` for modern display compatibility.
5. Launch `gta2.exe` normally. Every session writes a diagnostic log to `gta2_access.log` (keeping 2 rotating backups).

### Uninstallation
Delete `dplayx.dll`, `Tolk.dll`, `nvdaControllerClient32.dll`, `SAAPI32.dll`, and `dolapi32.dll` (and optionally `gta2_access*.log`) from your GTA 2 folder. No original game files are ever modified.

---

## Building from Source

GTA 2 is a **32-bit (x86) Windows application**, so `dplayx.dll` must be compiled as **32-bit x86** with the static CRT (`/MT`).

### Option 1: PowerShell Script (LLVM `clang-cl` + `xwin-x86`, or MSVC x86 Prompt)
```powershell
.\scripts\build.ps1
```
Output: `build\dplayx.dll`.

To package a release ZIP (automatically bundling any optional DLLs you place in `redist\`):
```powershell
.\scripts\package.ps1
```

### Option 2: CMake + Visual Studio (Win32)
```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A Win32
cmake --build build --config Release
```

---

## Repository Layout

```text
gta2-accessibility-mod/
├── src/                      # C++17 source modules + DirectPlay proxy export .def
├── scripts/                  # PowerShell build & release packaging scripts
├── docs/                     # Architecture overview & bilingual control sheets
├── .github/workflows/        # GitHub Actions 32-bit Windows CI build
├── CMakeLists.txt            # CMake Win32 build configuration
├── README.md                 # English documentation
├── README.es.md              # Spanish documentation
├── CHANGELOG.md              # Release history
├── THIRD_PARTY_LICENSES.md   # Licenses for screen-reader libraries bundled in Releases
└── LICENSE                   # MIT License
```

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for technical documentation of the hooks, memory layout, and module architecture.

---

## Credits & License

- Released under the **[MIT License](LICENSE)**.
- Release packages bundle open-source 32-bit screen-reader client libraries (`Tolk.dll`, `nvdaControllerClient32.dll`, `SAAPI32.dll`, `dolapi32.dll`) under their respective upstream licenses — see [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).
- Grand Theft Auto 2 is © Rockstar Games / DMA Design. This is an unofficial community accessibility project and contains **zero** copyrighted game assets or proprietary binaries.
