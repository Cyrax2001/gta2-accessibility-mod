#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace Scanner {

enum class Category : int {
    All = 0,
    Objectives,
    Phones,
    Pickups,
    Vehicles,
    Peds,
    Buildings,
    Neighborhoods,
    Count
};

enum class TargetKind : int {
    Arrow = 0,
    Phone,
    Pickup,
    Vehicle,
    Ped,
    Building,
    Neighborhood
};

struct SceneTarget {
    TargetKind   kind = TargetKind::Pickup;
    void*        entityPtr = nullptr;
    uint32_t     stableId = 0;
    uint64_t     arrowSignature = 0;     // Distinguishes recycled HudArrow slots across mission stages!
    int32_t      modelId = -1;
    int32_t      areaPlaceId = -1;       // >= 0 for multi-rect Barrios & map Buildings (true area arrival!)
    bool         isMissionArrow = false; // true ONLY when HudArrow+0x28 (gangPtr) == NULL
    int32_t      x = 0;
    int32_t      y = 0;
    int32_t      z = 0;
    double       distBlocks = 0.0;
    double       arriveRadius = 1.0;
    std::wstring name;
};

struct ObjectiveQueryResult {
    std::wstring speech;
    bool         lockedNewTarget = false;
    SceneTarget  target;
};

const wchar_t* GetCategoryName(Category cat);

// Cycle category (Shift + , / Shift + .) and return speech text to announce
std::wstring CycleCategory(int delta);

// Cycle object in current category (, / .) and return speech text to announce
std::wstring CycleObject(int delta);

// Get currently selected target (or auto-select nearest in current category if none selected)
bool GetSelectedTarget(SceneTarget& outTarget);

// O(1) non-scanning getter for an explicitly selected or locked target (safe to call every frame in AutoAim!)
bool GetExplicitSelectedTarget(SceneTarget& outTarget);

// Re-query live coordinates of a tracked target; returns false if entity vanished / collected / destroyed
bool RefreshTargetPosition(SceneTarget& target);

// Check if world coordinate (wx, wy) is inside a Neighborhood or multi-rect Building area
bool IsPointInsideTargetArea(const SceneTarget& target, double wx, double wy, double insetBlocks = 0.0);

// Resolve the closest walkable/drivable entrance tile inside a cached Neighborhood/Building area
bool ResolveNearestPointInArea(int32_t areaPlaceId, int playerTileX, int playerTileY, bool forVehicle,
                               int32_t& outX, int32_t& outY, int32_t& outZ);

// Format a nice Spanish description of a target relative to current player position
std::wstring FormatTargetAnnouncement(const SceneTarget& target);

// Dedicated 'O' / 'Shift + O' mission objective button (optionally falls back to active AutoWalk/AutoDrive target)
ObjectiveQueryResult QueryOrLockObjective(bool cycleNext, const SceneTarget* activePilotTarget = nullptr);

// Log mission arrow appear / retarget / disappear transitions (DEBUG diagnostics, zero spam)
void PollMissionArrowDiagnostics();

// Dump full scene diagnostic snapshot into gta2_access.log
void DumpDiagnosticSnapshot();

// Reset selection (e.g. when returning to Frontend)
void Reset();

} // namespace Scanner
