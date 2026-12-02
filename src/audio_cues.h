#pragma once

#include <string>

namespace AudioCues {

enum class Cue {
    TargetLock = 0,       // Clean ascending dual-tone chirp (generic lock-on)
    ScanPed,              // Bright warm blip: aiming at / locking a pedestrian on foot
    ScanVehicle,          // Resonant hollow metallic ping: aiming at an empty/parked vehicle
    ScanOccupiedVehicle,  // Metallic ping + bright upper chime: aiming at an OCCUPIED vehicle
    ScanObject,           // Crisp knock: aiming at a destructible prop / mission object
    MultiTargetBlast,     // Rich ascending power arpeggio: AoE/explosive shot will hit 2+ targets (group or occupied car!)
    TargetBlocked,        // Soft low muted pulse (target occluded by wall / out of range)
    HitMarker,            // Crisp short percussive tick when target takes damage
    KillConfirm,          // Satisfying two-note resolution chime on target kill / wreck
    DangerClose,          // Urgent double low buzz for explosive / burning-car self-damage warning
    ThrowReady,           // High bell ping at optimal grenade/molotov release charge
    NoTarget,             // Dry empty-trigger click (no valid target / out of ammo)
    RearThreat,           // Subtle double rear pulse for vehicle Mines / Oil Slick
    TrainArrived,         // Two-note station chime when a passenger train stops and is boardable
    ToggleOn,             // Soft ascending confirmation
    ToggleOff             // Soft descending confirmation
};

void Init();
void Shutdown();
bool IsEnabled();
std::wstring ToggleEnabled();

// Non-blocking stereo cue trigger:
//   pan  in [-1.0 (full left) .. +1.0 (full right)]
//   gain in [0.1 .. 1.5]
void Play(Cue cue, float pan = 0.0f, float gain = 1.0f);

} // namespace AudioCues
