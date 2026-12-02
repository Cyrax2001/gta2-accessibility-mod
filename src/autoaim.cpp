#include "autoaim.h"
#include "audio_cues.h"
#include "game_api.h"
#include "i18n.h"
#include "logger.h"
#include "nav_common.h"
#include "scanner.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace AutoAim {

using NavCommon::ClampD;
using NavCommon::CompassToSpriteRot;
using NavCommon::DEG2RAD;
using NavCommon::NormalizeDeg360;
using NavCommon::RAD2DEG;
using NavCommon::SpriteRotToCompass;
using NavCommon::WrapDeg180;

namespace {

SpeakFn g_speak = nullptr;
bool    g_enabled = false;
Filter  g_filter  = Filter::Enemies;

enum class DestructibleType {
    Ped = 0,
    EmptyVehicle,
    OccupiedVehicle,
    DestructibleObject
};

struct WeaponProfile {
    double maxRange      = 9.0;
    double minSafeDist   = 0.0;
    double projSpeed     = 30.0; // blocks/sec (99 = instant/hitscan)
    double splashRadius  = 0.0;  // > 0 for AoE / multi-target weapons
    bool   isMelee       = false;
    bool   isExplosive   = false;
    bool   isThrown      = false;
    bool   isMultiTarget = false;
    bool   isTurret      = false;
    bool   isCarFixed    = false;
    bool   isRearDrop    = false;
    bool   canHitCars    = false;
    bool   supported     = true;
};

WeaponProfile GetWeaponProfile(int16_t wid, bool inCar) {
    WeaponProfile wp;
    if (inCar) {
        switch (wid) {
            case 16: // Oil slick
            case 17: // Vehicle mine
                wp.maxRange = 5.5;
                wp.isRearDrop = true;
                wp.canHitCars = true;
                return wp;
            case 18: // Vehicle machine guns (fixed forward)
                wp.maxRange = 11.5;
                wp.projSpeed = 30.0;
                wp.isCarFixed = true;
                wp.canHitCars = true;
                return wp;
            case 19: // Tank cannon (360 turret + explosive splash)
                wp.maxRange = 13.0;
                wp.minSafeDist = 3.0;
                wp.projSpeed = 18.0;
                wp.splashRadius = 3.6;
                wp.isTurret = true;
                wp.isExplosive = true;
                wp.isMultiTarget = true;
                wp.canHitCars = true;
                return wp;
            case 20: // Fire truck water cannon (360 turret)
                wp.maxRange = 7.5;
                wp.projSpeed = 16.0;
                wp.isTurret = true;
                wp.canHitCars = true;
                return wp;
            case 21: // Vehicle flamethrower (360 turret + fire cone)
                wp.maxRange = 7.5;
                wp.projSpeed = 15.0;
                wp.splashRadius = 2.8;
                wp.isTurret = true;
                wp.isMultiTarget = true;
                wp.canHitCars = true;
                return wp;
            case 22: // Army Jeep gun (360 turret)
                wp.maxRange = 12.0;
                wp.projSpeed = 28.0;
                wp.isTurret = true;
                wp.canHitCars = true;
                return wp;
            default:
                wp.supported = false;
                return wp;
        }
    }

    // On foot weapons
    switch (wid) {
        case -1: // Fists
            wp.maxRange = 1.65;
            wp.projSpeed = 99.0;
            wp.isMelee = true;
            return wp;
        case 0:  // Pistol
        case 10: // Dual Pistol
            wp.maxRange = 9.5;
            wp.projSpeed = 28.0;
            wp.canHitCars = true;
            return wp;
        case 1:  // S-Uzi
        case 9:  // Silenced S-Uzi
            wp.maxRange = 9.8;
            wp.projSpeed = 30.0;
            wp.canHitCars = true;
            return wp;
        case 2:  // Rocket Launcher (splash explosive!)
            wp.maxRange = 12.0;
            wp.minSafeDist = 3.2;
            wp.projSpeed = 16.0;
            wp.splashRadius = 3.5;
            wp.isExplosive = true;
            wp.isMultiTarget = true;
            wp.canHitCars = true;
            return wp;
        case 3:  // ElectroGun (chains to multiple nearby targets!)
            wp.maxRange = 5.4;
            wp.projSpeed = 99.0;
            wp.splashRadius = 3.2;
            wp.isMultiTarget = true;
            wp.canHitCars = true;
            return wp;
        case 4:  // Molotov (area fire!)
            wp.maxRange = 8.5;
            wp.minSafeDist = 2.6;
            wp.projSpeed = 12.0;
            wp.splashRadius = 3.0;
            wp.isThrown = true;
            wp.isExplosive = true;
            wp.isMultiTarget = true;
            wp.canHitCars = true;
            return wp;
        case 5:  // Grenade (blast radius!)
            wp.maxRange = 8.5;
            wp.minSafeDist = 2.6;
            wp.projSpeed = 12.0;
            wp.splashRadius = 3.5;
            wp.isThrown = true;
            wp.isExplosive = true;
            wp.isMultiTarget = true;
            wp.canHitCars = true;
            return wp;
        case 6:  // Shotgun (pellet spread!)
            wp.maxRange = 6.8;
            wp.projSpeed = 24.0;
            wp.splashRadius = 2.0;
            wp.isMultiTarget = true;
            wp.canHitCars = true;
            return wp;
        case 7:  // ElectroBaton
            wp.maxRange = 1.95;
            wp.projSpeed = 99.0;
            wp.isMelee = true;
            return wp;
        case 8:  // Flamethrower (fire area!)
            wp.maxRange = 4.2;
            wp.projSpeed = 13.0;
            wp.splashRadius = 2.4;
            wp.isMultiTarget = true;
            wp.canHitCars = true;
            return wp;
        default:
            wp.maxRange = 8.5;
            wp.projSpeed = 26.0;
            wp.canHitCars = true;
            return wp;
    }
}

struct AimCandidate {
    void*            entityPtr = nullptr;
    DestructibleType dtype     = DestructibleType::Ped;
    int32_t          x         = 0;
    int32_t          y         = 0;
    int32_t          z         = 0;
    double           dist      = 999.0;
    int              priority  = 0;
    bool             inRange   = false;
    bool             hasLos    = false;
    std::wstring     label;
};

// Persistent lock / telemetry state
void*            g_lockedEntity      = nullptr;
DestructibleType g_lockedType        = DestructibleType::Ped;
bool             g_lockedHadLos      = false;
bool             g_activelyTracking  = false;
int32_t          g_lastHealthOrDmg   = 0;
void*            g_burningWarnedCar  = nullptr;
double           g_prevTgtX          = 0.0;
double           g_prevTgtY          = 0.0;
double           g_tgtVx             = 0.0;
double           g_tgtVy             = 0.0;
bool             g_hasPrevTgtPos     = false;
DWORD            g_lastTgtKinTick    = 0;

// Axial crosshair sweep state (when rotating on axis!)
void*            g_sweptEntity       = nullptr;
DestructibleType g_sweptType         = DestructibleType::Ped;
DWORD            g_lastSweptTick     = 0;
DWORD            g_lastSweepCueTick  = 0;
bool             g_lastSweepWasMulti = false;

DWORD            g_lastLockCueTick   = 0;
DWORD            g_lastBlockCueTick  = 0;
DWORD            g_lastHitCueTick    = 0;
DWORD            g_lastDangerTick    = 0;
DWORD            g_lastRearCueTick   = 0;
DWORD            g_lastAnnounceTick  = 0;
bool             g_prevAttackDown    = false;
DWORD            g_throwStartTick    = 0;
bool             g_throwReadyPlayed  = false;
void*            g_lastBlockedEntity = nullptr;

inline bool IsVehicleType(DestructibleType t) {
    return (t == DestructibleType::EmptyVehicle || t == DestructibleType::OccupiedVehicle);
}

void Say(const char* tag, const std::wstring& msg, bool interrupt = true) {
    if (g_speak && !msg.empty()) g_speak(tag, msg, interrupt);
}

bool IsLawEnforcementPed(const void* ped) {
    int32_t occ = Gta2::GetPedOccupation(ped);
    int8_t remap = Gta2::GetPedRemap(ped);
    return (occ == 0x17 || occ == 0x18 || occ == 0x19 || occ == 0x1A || occ == 0x1B || occ == 0x25 ||
            (remap >= 0 && remap <= 3));
}

bool IsCarOccupied(const void* car) {
    if (!Gta2::IsPlausiblePtr(car)) return false;
    void* drv = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(car) + 0x54);
    return Gta2::IsPlausiblePtr(drv) && Gta2::GetPedHealth(drv) > 0;
}

int GetGangRespectForIcon(void* localPlayer, uint8_t iconId) {
    if (iconId < 1 || iconId > 7 || !Gta2::IsPlausiblePtr(localPlayer)) return 0;
    void* gm = Gta2::GetGangManager();
    if (!Gta2::IsPlausiblePtr(gm)) return 0;
    uint8_t pid = Gta2::Fn_PlayerGetId(localPlayer);
    const uint8_t* base = reinterpret_cast<const uint8_t*>(gm);
    for (int i = 0; i < 10; ++i) {
        const uint8_t* g = base + i * 0x144;
        if (g[0] != 0 && g[0x138] == iconId) {
            return static_cast<int>(*reinterpret_cast<const int8_t*>(g + 0x11C + pid));
        }
    }
    return 0;
}

std::wstring ShortPedLabel(const void* ped) {
    uint8_t gi = Gta2::GetPedGangIconId(ped);
    if (gi >= 1 && gi <= 7) {
        const wchar_t* gn = Gta2::GetGangName(gi);
        if (gn) return gn;
    }
    int32_t occ = Gta2::GetPedOccupation(ped);
    int8_t remap = Gta2::GetPedRemap(ped);
    if (occ == 0x19 || remap == 1) return L"SWAT";
    if (occ == 0x1A || remap == 2) return L"FBI";
    if (occ == 0x1B || remap == 3) return I18n::Pick(L"Militar", L"Soldier");
    if (occ == 0x17 || occ == 0x18 || occ == 0x25 || remap == 0) return I18n::Pick(L"Polic\u00EDa", L"Police");
    if (occ == 0x0E || occ == 0x0F) return I18n::Pick(L"Ladr\u00F3n", L"Thief");
    return I18n::Pick(L"Enemigo", L"Enemy");
}

// Resolve a Scanner target (Ped, Vehicle, or Mission Arrow pointing to Ped/Vehicle/Object) into a combat entity
bool ResolveScannerCombatEntity(const Scanner::SceneTarget& st, void* localPed, void* localCar,
                                void*& outPtr, DestructibleType& outType, std::wstring& outLabel) {
    outPtr = nullptr;
    outType = DestructibleType::Ped;
    outLabel = st.name;

    if (st.kind == Scanner::TargetKind::Ped) {
        if (!Gta2::IsPlausiblePtr(st.entityPtr) || st.entityPtr == localPed) return false;
        if (Gta2::GetPedHealth(st.entityPtr) <= 0) return false;
        void* pcar = Gta2::GetPedCar(st.entityPtr);
        if (pcar && pcar != localCar) {
            outPtr = pcar;
            outType = DestructibleType::OccupiedVehicle;
            return !Gta2::IsCarBurningOrWrecked(pcar);
        }
        outPtr = st.entityPtr;
        outType = DestructibleType::Ped;
        return true;
    }
    if (st.kind == Scanner::TargetKind::Vehicle) {
        if (!Gta2::IsPlausiblePtr(st.entityPtr) || st.entityPtr == localCar) return false;
        if (Gta2::IsCarBurningOrWrecked(st.entityPtr)) return false;
        outPtr = st.entityPtr;
        outType = IsCarOccupied(st.entityPtr) ? DestructibleType::OccupiedVehicle : DestructibleType::EmptyVehicle;
        return true;
    }
    if (st.kind == Scanner::TargetKind::Arrow && st.isMissionArrow) {
        int slotIdx = static_cast<int>(st.stableId & 0xFFu);
        void* hud = Gta2::GetHud();
        if (!Gta2::IsPlausiblePtr(hud) || slotIdx < 0 || slotIdx >= 17) return false;
        uint8_t* arrow = reinterpret_cast<uint8_t*>(hud) + 0x1F18 + slotIdx * 0x7C;
        if (arrow[0] == 0) return false;
        uint8_t* ts = arrow + 0x0C;
        int32_t ttype = *reinterpret_cast<int32_t*>(ts + 0x00);
        void* ent = *reinterpret_cast<void**>(ts + 0x08);
        if (ttype == 2 && Gta2::IsPlausiblePtr(ent) && ent != localPed) {
            if (Gta2::GetPedHealth(ent) <= 0) return false;
            void* pcar = Gta2::GetPedCar(ent);
            if (pcar && pcar != localCar) {
                outPtr = pcar;
                outType = DestructibleType::OccupiedVehicle;
                return !Gta2::IsCarBurningOrWrecked(pcar);
            }
            outPtr = ent;
            outType = DestructibleType::Ped;
            return true;
        }
        if (ttype == 3 && Gta2::IsPlausiblePtr(ent) && ent != localCar) {
            if (Gta2::IsCarBurningOrWrecked(ent)) return false;
            outPtr = ent;
            outType = IsCarOccupied(ent) ? DestructibleType::OccupiedVehicle : DestructibleType::EmptyVehicle;
            return true;
        }
        if (ttype == 4 && Gta2::IsPlausiblePtr(ent)) {
            void* spr = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(ent) + 0x04);
            if (!Gta2::IsPlausiblePtr(spr)) return false;
            outPtr = ent;
            outType = DestructibleType::DestructibleObject;
            return true;
        }
    }
    return false;
}

bool GetEntityPose(void* ptr, DestructibleType dtype, int32_t& x, int32_t& y, int32_t& z,
                   bool& outAlive, int32_t& outHealthOrDmg) {
    outAlive = false;
    outHealthOrDmg = 0;
    if (!Gta2::IsPlausiblePtr(ptr)) return false;
    if (IsVehicleType(dtype)) {
        int16_t rot = 0;
        if (!Gta2::GetCarPosAndRot(ptr, x, y, z, rot)) return false;
        outAlive = !Gta2::IsCarBurningOrWrecked(ptr) && Gta2::GetCarDamageRaw(ptr) < 32000;
        outHealthOrDmg = static_cast<int32_t>(Gta2::GetCarDamageRaw(ptr));
        return true;
    }
    if (dtype == DestructibleType::DestructibleObject) {
        const uint8_t* o = reinterpret_cast<const uint8_t*>(ptr);
        int32_t poolState = *reinterpret_cast<const int32_t*>(o + 0x20);
        void* spr = *reinterpret_cast<void* const*>(o + 0x04);
        if ((poolState != 1 && poolState != 2) || !Gta2::IsPlausiblePtr(spr)) return false;
        int16_t rot = 0;
        if (!Gta2::GetSpritePosAndRot(spr, x, y, z, rot)) return false;
        outAlive = true;
        outHealthOrDmg = 100;
        return true;
    }
    int16_t hp = Gta2::GetPedHealth(ptr);
    Gta2::GetPedPos(ptr, x, y, z);
    if (x == 0 && y == 0) return false;
    outAlive = (hp > 0);
    outHealthOrDmg = static_cast<int32_t>(hp);
    return true;
}

bool CheckEntityLOS(int32_t px, int32_t py, int32_t pz, int32_t tx, int32_t ty, int32_t tz, double dist) {
    int dzFloors = std::abs((tz >> 14) - (pz >> 14));
    if (dzFloors >= 2) return false;
    if (dist <= 1.2 && dzFloors == 0) return true;
    int32_t z1 = pz + (Gta2::FP_ONE / 4);
    int32_t z2 = tz + (Gta2::FP_ONE / 4);
    return Gta2::HasLineOfSight3D(px, py, z1, tx, ty, z2);
}

// Collect active mission arrows pointing to live Peds, Cars, or destructible Objects
void CollectMissionCombatPtrs(void* localPed, void* localCar,
                              std::vector<void*>& outPeds,
                              std::vector<void*>& outCars,
                              std::vector<void*>& outObjs) {
    void* hud = Gta2::GetHud();
    if (!Gta2::IsPlausiblePtr(hud)) return;
    uint8_t* base = reinterpret_cast<uint8_t*>(hud) + 0x1F18;
    for (int i = 0; i < 17; ++i) {
        uint8_t* arrow = base + i * 0x7C;
        if (arrow[0] == 0) continue;
        void* gangPtr = *reinterpret_cast<void**>(arrow + 0x08);
        if (gangPtr != nullptr) continue; // only active mission arrows
        uint8_t* ts = arrow + 0x0C;
        int32_t ttype = *reinterpret_cast<int32_t*>(ts + 0x00);
        void* ent = *reinterpret_cast<void**>(ts + 0x08);
        if (ttype == 2 && Gta2::IsPlausiblePtr(ent) && ent != localPed && Gta2::GetPedHealth(ent) > 0) {
            outPeds.push_back(ent);
        } else if (ttype == 3 && Gta2::IsPlausiblePtr(ent) && ent != localCar && !Gta2::IsCarBurningOrWrecked(ent)) {
            outCars.push_back(ent);
        } else if (ttype == 4 && Gta2::IsPlausiblePtr(ent)) {
            void* spr = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(ent) + 0x04);
            if (Gta2::IsPlausiblePtr(spr)) outObjs.push_back(ent);
        }
    }
}

// Count how many destructible targets would be hit by an AoE / multi-target shot centered at (cx, cy, cz):
// - Each living ped on foot inside splashRadius counts as 1
// - Each empty car counts as 1; an OCCUPIED car counts as 2 (vehicle + driver inside!)
// - Destructible mission objects inside splashRadius count as 1
int CountBlastTargets(double cx, double cy, int cz, double radius,
                      void* localPed, void* localCar,
                      const std::vector<void*>& missionObjs) {
    if (radius <= 0.1) return 1;
    double r2 = radius * radius;
    int count = 0;

    void* pedMgr = Gta2::GetPedManager();
    if (Gta2::IsPlausiblePtr(pedMgr)) {
        void* p = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(pedMgr) + 0x04);
        int guard = 0;
        while (Gta2::IsPlausiblePtr(p) && guard++ < 512) {
            void* nextP = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(p) + 0x160);
            if (p != localPed && Gta2::GetPedHealth(p) > 0 && Gta2::GetPedCar(p) == nullptr) {
                int32_t ex = 0, ey = 0, ez = 0;
                Gta2::GetPedPos(p, ex, ey, ez);
                if (std::abs((ez >> 14) - cz) <= 1) {
                    double dx = ex * Gta2::FP_INV - cx;
                    double dy = ey * Gta2::FP_INV - cy;
                    if (dx * dx + dy * dy <= r2) count++;
                }
            }
            p = nextP;
        }
    }

    void* carMgr = Gta2::GetCarManager();
    if (Gta2::IsPlausiblePtr(carMgr)) {
        void* oc = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(carMgr) + 0x04);
        int guard = 0;
        while (Gta2::IsPlausiblePtr(oc) && guard++ < 512) {
            void* nextC = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(oc) + 0x4C);
            if (oc != localCar && !Gta2::IsCarBurningOrWrecked(oc)) {
                int32_t ox = 0, oy = 0, oz = 0; int16_t orot = 0;
                if (Gta2::GetCarPosAndRot(oc, ox, oy, oz, orot) && std::abs((oz >> 14) - cz) <= 1) {
                    double dx = ox * Gta2::FP_INV - cx;
                    double dy = oy * Gta2::FP_INV - cy;
                    if (dx * dx + dy * dy <= r2) {
                        count += IsCarOccupied(oc) ? 2 : 1;
                    }
                }
            }
            oc = nextC;
        }
    }

    for (void* obj : missionObjs) {
        int32_t ox = 0, oy = 0, oz = 0;
        bool alive = false; int32_t dummy = 0;
        if (GetEntityPose(obj, DestructibleType::DestructibleObject, ox, oy, oz, alive, dummy) &&
            alive && std::abs((oz >> 14) - cz) <= 1) {
            double dx = ox * Gta2::FP_INV - cx;
            double dy = oy * Gta2::FP_INV - cy;
            if (dx * dx + dy * dy <= r2) count++;
        }
    }

    return count;
}

AudioCues::Cue ChooseCueForTarget(DestructibleType dtype, int blastCount, bool isMultiWeapon) {
    if (isMultiWeapon && blastCount >= 2) {
        return AudioCues::Cue::MultiTargetBlast;
    }
    switch (dtype) {
        case DestructibleType::Ped:                return AudioCues::Cue::ScanPed;
        case DestructibleType::EmptyVehicle:       return AudioCues::Cue::ScanVehicle;
        case DestructibleType::OccupiedVehicle:    return AudioCues::Cue::ScanOccupiedVehicle;
        case DestructibleType::DestructibleObject: return AudioCues::Cue::ScanObject;
    }
    return AudioCues::Cue::TargetLock;
}

void ClearLockState() {
    g_lockedEntity = nullptr;
    g_lockedType = DestructibleType::Ped;
    g_lockedHadLos = false;
    g_activelyTracking = false;
    g_lastHealthOrDmg = 0;
    g_hasPrevTgtPos = false;
    g_tgtVx = 0.0;
    g_tgtVy = 0.0;
}

float ComputeStereoPan(double playerCompass, double targetCompass, float& outGain) {
    double rel = WrapDeg180(targetCompass - playerCompass);
    float pan = static_cast<float>(std::sin(rel * DEG2RAD));
    outGain = (std::fabs(rel) > 105.0) ? 0.72f : 1.0f;
    return pan;
}

// Global combat hitmarker snapshot (works BOTH when Auto-Aim is ON and OFF!)
struct TrackedDamageEntry {
    void*   ptr = nullptr;
    int32_t val = 0; // ped HP or car damageRaw
    bool    wasBurning = false;
};
constexpr int kMaxTrackedPeds = 64;
constexpr int kMaxTrackedCars = 48;
TrackedDamageEntry g_trackedPeds[kMaxTrackedPeds];
int                g_trackedPedCount = 0;
TrackedDamageEntry g_trackedCars[kMaxTrackedCars];
int                g_trackedCarCount = 0;
DWORD              g_lastPlayerFireTick = 0;
DWORD              g_lastGlobalHitTick = 0;
DWORD              g_lastGlobalKillTick = 0;

void ResetGlobalHitTracker() {
    g_trackedPedCount = 0;
    g_trackedCarCount = 0;
    g_lastPlayerFireTick = 0;
}

} // namespace

void SetSpeakCallback(SpeakFn fn) {
    g_speak = fn;
}

bool IsEnabled() {
    return g_enabled;
}

bool IsActivelyTracking() {
    return g_enabled && g_activelyTracking;
}

Filter GetFilter() {
    return g_filter;
}

const wchar_t* GetFilterName() {
    switch (g_filter) {
        case Filter::Enemies:  return I18n::Pick(L"Enemigos", L"Enemies");
        case Filter::Selected: return I18n::Pick(L"Objetivo fijado", L"Selected target");
        case Filter::All:      return I18n::Pick(L"Todos", L"All");
    }
    return I18n::Pick(L"Enemigos", L"Enemies");
}

std::wstring Toggle() {
    g_enabled = !g_enabled;
    if (!g_enabled) {
        ClearLockState();
        g_sweptEntity = nullptr;
        g_lastBlockedEntity = nullptr;
        g_burningWarnedCar = nullptr;
        g_throwStartTick = 0;
        g_throwReadyPlayed = false;
        AudioCues::Play(AudioCues::Cue::ToggleOff, 0.0f, 0.80f);
        AccessLog::FormatA(AccessLog::Level::Info, "AUTOAIM", "Auto-Aim DISABLED");
        return I18n::Pick(L"Autoapuntado desactivado", L"Auto-aim off");
    }
    ClearLockState();
    g_sweptEntity = nullptr;
    AudioCues::Play(AudioCues::Cue::ToggleOn, 0.0f, 0.85f);
    AccessLog::FormatA(AccessLog::Level::Info, "AUTOAIM", "Auto-Aim ENABLED (filter=%d)", static_cast<int>(g_filter));
    std::wstring msg = I18n::Pick(L"Autoapuntado activado, ", L"Auto-aim on, ");
    msg += GetFilterName();
    return msg;
}

std::wstring CycleFilter() {
    int next = (static_cast<int>(g_filter) + 1) % 3;
    g_filter = static_cast<Filter>(next);
    ClearLockState();
    g_sweptEntity = nullptr;
    g_lastBlockedEntity = nullptr;
    AccessLog::FormatA(AccessLog::Level::Info, "AUTOAIM", "Filter switched -> %d", next);
    if (g_enabled) {
        AudioCues::Play(AudioCues::Cue::ToggleOn, 0.0f, 0.65f);
    }
    return GetFilterName();
}

void Reset() {
    ClearLockState();
    ResetGlobalHitTracker();
    g_sweptEntity = nullptr;
    g_lastBlockedEntity = nullptr;
    g_burningWarnedCar = nullptr;
    g_prevAttackDown = false;
    g_throwStartTick = 0;
    g_throwReadyPlayed = false;
}

void AimAtSelectedNow(void* localPlayer, const Scanner::SceneTarget& target) {
    if (target.kind != Scanner::TargetKind::Ped && target.kind != Scanner::TargetKind::Vehicle) return;
    if (!Gta2::IsPlausiblePtr(target.entityPtr)) return;
    void* ped = localPlayer ? Gta2::Fn_PlayerGetPed(localPlayer) : nullptr;
    if (!Gta2::IsPlausiblePtr(ped) || Gta2::GetPedHealth(ped) <= 0) return;

    void* car = Gta2::GetPedCar(ped);
    bool inCar = (car != nullptr);
    if (inCar && target.entityPtr == car) return;

    int16_t wid = Gta2::GetPlayerWeaponId(localPlayer);
    WeaponProfile wp = GetWeaponProfile(wid, inCar);
    if (inCar && !wp.isTurret) return;

    int32_t px = 0, py = 0, pz = 0;
    int16_t curRot = 0;
    if (inCar) {
        if (!Gta2::GetCarPosAndRot(car, px, py, pz, curRot)) return;
    } else {
        Gta2::GetPedPos(ped, px, py, pz);
        if (!Gta2::GetPedRotation(ped, curRot)) return;
    }

    DestructibleType dtype = DestructibleType::Ped;
    if (target.kind == Scanner::TargetKind::Vehicle) {
        dtype = IsCarOccupied(target.entityPtr) ? DestructibleType::OccupiedVehicle : DestructibleType::EmptyVehicle;
    }

    int32_t tx = 0, ty = 0, tz = 0;
    bool alive = false;
    int32_t hpOrDmg = 0;
    if (!GetEntityPose(target.entityPtr, dtype, tx, ty, tz, alive, hpOrDmg) || !alive) return;

    int dzFloors = std::abs((tz >> 14) - (pz >> 14));
    if (dzFloors > 1) return;

    double pxd = px * Gta2::FP_INV;
    double pyd = py * Gta2::FP_INV;
    double txd = tx * Gta2::FP_INV;
    double tyd = ty * Gta2::FP_INV;
    double dx = txd - pxd;
    double dy = tyd - pyd;
    double dist = std::sqrt(dx * dx + dy * dy);

    double reach = std::max(wp.maxRange, 12.5);
    if (dist < 0.25 || dist > reach) return;

    bool los = (dist <= 3.5) || Gta2::HasLineOfSight3D(px, py, pz + 4096, tx, ty, tz + 4096);
    if (!los) return;

    double aimCompass = NormalizeDeg360(std::atan2(dx, -dy) * RAD2DEG);
    int16_t aimRot = CompassToSpriteRot(aimCompass);

    if (inCar) {
        int16_t rotOffset = 0;
        void* turSpr = Gta2::GetCarTurretSprite(car, wid, rotOffset);
        if (turSpr) {
            int tr = static_cast<int>(aimRot) - static_cast<int>(rotOffset);
            tr %= 1440;
            if (tr < 0) tr += 1440;
            *reinterpret_cast<int16_t*>(turSpr) = static_cast<int16_t>(tr);
        }
    } else {
        Gta2::SetPedAimRotation(ped, aimRot);
    }

    // Play concise type-specific lock chime so the player hears instant aim confirmation!
    AudioCues::Cue cue = ChooseCueForTarget(dtype, 1, false);
    AudioCues::Play(cue, 0.0f, 0.85f);

    if (g_enabled) {
        g_lockedEntity = target.entityPtr;
        g_lockedType = dtype;
        g_lockedHadLos = true;
        g_lastHealthOrDmg = hpOrDmg;
        g_hasPrevTgtPos = false;
        g_lastLockCueTick = GetTickCount();
    }

    AccessLog::FormatA(AccessLog::Level::Debug, "AUTOAIM",
        "Auto-faced selected buffer target type=%d ptr=%p dist=%.2f compass=%.1f rot=%d (autoAim=%d)",
        static_cast<int>(dtype), target.entityPtr, dist, aimCompass, static_cast<int>(aimRot), g_enabled ? 1 : 0);
}

void TickCombatFeedback(void* localPlayer, uint32_t controlBits) {
    void* ped = localPlayer ? Gta2::Fn_PlayerGetPed(localPlayer) : nullptr;
    if (!Gta2::IsPlausiblePtr(ped) || Gta2::GetPedHealth(ped) <= 0) {
        ResetGlobalHitTracker();
        return;
    }

    DWORD now = GetTickCount();
    if ((controlBits & Gta2::CTRL_ATTACK) != 0) {
        g_lastPlayerFireTick = now;
    }

    void* localCar = Gta2::GetPedCar(ped);
    int32_t px = 0, py = 0, pz = 0;
    int16_t curRot = 0;
    if (localCar) {
        if (!Gta2::GetCarPosAndRot(localCar, px, py, pz, curRot)) return;
    } else {
        Gta2::GetPedPos(ped, px, py, pz);
        Gta2::GetPedRotation(ped, curRot);
    }
    double pxd = px * Gta2::FP_INV;
    double pyd = py * Gta2::FP_INV;
    double playerComp = SpriteRotToCompass(curRot);
    bool recentFire = (g_lastPlayerFireTick != 0 && (now - g_lastPlayerFireTick) <= 1500);

    bool hitTriggered = false;
    bool killTriggered = false;

    // 1. Track nearby living pedestrians (detect ANY damage/kill caused by player gunfire/melee/explosions!)
    TrackedDamageEntry nextPeds[kMaxTrackedPeds];
    int nextPedCount = 0;

    auto findPrevPed = [](void* ptr) -> const TrackedDamageEntry* {
        for (int i = 0; i < g_trackedPedCount; ++i) {
            if (g_trackedPeds[i].ptr == ptr) return &g_trackedPeds[i];
        }
        return nullptr;
    };

    void* pedMgr = Gta2::GetPedManager();
    if (Gta2::IsPlausiblePtr(pedMgr)) {
        void* p = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(pedMgr) + 0x04);
        int guard = 0;
        while (Gta2::IsPlausiblePtr(p) && guard++ < 512) {
            void* nextP = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(p) + 0x160);
            if (p != ped) {
                int32_t ex = 0, ey = 0, ez = 0;
                Gta2::GetPedPos(p, ex, ey, ez);
                double dx = ex * Gta2::FP_INV - pxd;
                double dy = ey * Gta2::FP_INV - pyd;
                double d2 = dx * dx + dy * dy;
                if (d2 <= 22.0 * 22.0) {
                    int16_t hp = Gta2::GetPedHealth(p);
                    const TrackedDamageEntry* prev = findPrevPed(p);
                    if (prev && hp < prev->val) {
                        bool attributed = (Gta2::GetPedAttackerPed(p) == ped) || (p == g_lockedEntity);
                        if (!attributed && recentFire) {
                            double comp = NormalizeDeg360(std::atan2(dx, -dy) * RAD2DEG);
                            double err = std::fabs(WrapDeg180(comp - playerComp));
                            if (err <= 55.0 || d2 <= 25.0) attributed = true;
                        }
                        if (attributed) {
                            if (hp <= 0) killTriggered = true;
                            else         hitTriggered = true;
                        }
                    }
                    if (hp > 0 && nextPedCount < kMaxTrackedPeds) {
                        nextPeds[nextPedCount++] = {p, static_cast<int32_t>(hp), false};
                    }
                }
            }
            p = nextP;
        }
    }
    std::memcpy(g_trackedPeds, nextPeds, static_cast<size_t>(nextPedCount) * sizeof(TrackedDamageEntry));
    g_trackedPedCount = nextPedCount;

    // 2. Track nearby vehicles (detect ANY damage/wreck caused by player weapons!)
    TrackedDamageEntry nextCars[kMaxTrackedCars];
    int nextCarCount = 0;

    auto findPrevCar = [](void* ptr) -> const TrackedDamageEntry* {
        for (int i = 0; i < g_trackedCarCount; ++i) {
            if (g_trackedCars[i].ptr == ptr) return &g_trackedCars[i];
        }
        return nullptr;
    };

    void* carMgr = Gta2::GetCarManager();
    if (Gta2::IsPlausiblePtr(carMgr)) {
        void* oc = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(carMgr) + 0x04);
        int guard = 0;
        while (Gta2::IsPlausiblePtr(oc) && guard++ < 512) {
            void* nextC = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(oc) + 0x4C);
            if (oc != localCar) {
                int32_t cx = 0, cy = 0, cz = 0; int16_t crot = 0;
                if (Gta2::GetCarPosAndRot(oc, cx, cy, cz, crot)) {
                    double dx = cx * Gta2::FP_INV - pxd;
                    double dy = cy * Gta2::FP_INV - pyd;
                    double d2 = dx * dx + dy * dy;
                    if (d2 <= 24.0 * 24.0) {
                        int32_t dmg = static_cast<int32_t>(Gta2::GetCarDamageRaw(oc));
                        bool burning = Gta2::IsCarBurningOrWrecked(oc);
                        const TrackedDamageEntry* prev = findPrevCar(oc);
                        if (prev && (recentFire || oc == g_lockedEntity)) {
                            bool attributed = (oc == g_lockedEntity);
                            if (!attributed && recentFire) {
                                double comp = NormalizeDeg360(std::atan2(dx, -dy) * RAD2DEG);
                                double err = std::fabs(WrapDeg180(comp - playerComp));
                                if (err <= 48.0 || d2 <= 25.0) attributed = true;
                            }
                            if (attributed) {
                                if (burning && !prev->wasBurning) {
                                    killTriggered = true;
                                } else if (!burning && dmg > prev->val + 80) {
                                    hitTriggered = true;
                                }
                            }
                        }
                        if (nextCarCount < kMaxTrackedCars) {
                            nextCars[nextCarCount++] = {oc, dmg, burning};
                        }
                    }
                }
            }
            oc = nextC;
        }
    }
    std::memcpy(g_trackedCars, nextCars, static_cast<size_t>(nextCarCount) * sizeof(TrackedDamageEntry));
    g_trackedCarCount = nextCarCount;

    if (hitTriggered && (now - g_lastGlobalHitTick) >= 65) {
        g_lastGlobalHitTick = now;
        g_lastHitCueTick = now;
        AudioCues::Play(AudioCues::Cue::HitMarker, 0.0f, 1.15f);
    }
    if (killTriggered && !g_enabled && (now - g_lastGlobalKillTick) >= 180) {
        // When Auto-Aim is OFF, still celebrate kills cleanly with KillConfirm!
        g_lastGlobalKillTick = now;
        AudioCues::Play(AudioCues::Cue::KillConfirm, 0.0f, 1.00f);
    }
}

uint32_t ProcessControls(void* localPlayer, uint32_t controlBits, bool autoWalkActive, bool autoDriveActive) {
    if (!g_enabled) {
        g_activelyTracking = false;
        return controlBits;
    }

    void* ped = localPlayer ? Gta2::Fn_PlayerGetPed(localPlayer) : nullptr;
    if (!Gta2::IsPlausiblePtr(ped) || Gta2::GetPedHealth(ped) <= 0) {
        ClearLockState();
        return controlBits;
    }

    DWORD now = GetTickCount();
    void* car = Gta2::GetPedCar(ped);
    bool inCar = (car != nullptr);
    int16_t wid = Gta2::GetPlayerWeaponId(localPlayer);
    WeaponProfile wp = GetWeaponProfile(wid, inCar);

    int32_t px = 0, py = 0, pz = 0;
    int16_t curRot = 0;
    if (inCar) {
        if (!Gta2::GetCarPosAndRot(car, px, py, pz, curRot)) {
            g_activelyTracking = false;
            return controlBits;
        }
    } else {
        Gta2::GetPedPos(ped, px, py, pz);
        if (!Gta2::GetPedRotation(ped, curRot)) {
            g_activelyTracking = false;
            return controlBits;
        }
    }

    double pxd = px * Gta2::FP_INV;
    double pyd = py * Gta2::FP_INV;
    double playerCompass = SpriteRotToCompass(curRot);
    bool attackDown = (controlBits & Gta2::CTRL_ATTACK) != 0;
    bool freshAttack = attackDown && !g_prevAttackDown;
    g_prevAttackDown = attackDown;

    // -----------------------------------------------------------------------
    // 0. Live Hitmarker, KillConfirm, and Burning Vehicle Explosion Warning!
    // -----------------------------------------------------------------------
    if (g_lockedEntity != nullptr) {
        // Immediate blast warning if a targeted car catches fire while player is standing close!
        if (IsVehicleType(g_lockedType) && Gta2::IsPlausiblePtr(g_lockedEntity)) {
            if (Gta2::GetCarPhysicsState(g_lockedEntity) == 6 && g_burningWarnedCar != g_lockedEntity) {
                int32_t bx = 0, by = 0, bz = 0; int16_t brot = 0;
                if (Gta2::GetCarPosAndRot(g_lockedEntity, bx, by, bz, brot)) {
                    double bdist = std::sqrt((bx * Gta2::FP_INV - pxd) * (bx * Gta2::FP_INV - pxd) +
                                             (by * Gta2::FP_INV - pyd) * (by * Gta2::FP_INV - pyd));
                    if (bdist <= 4.5) {
                        g_burningWarnedCar = g_lockedEntity;
                        AudioCues::Play(AudioCues::Cue::DangerClose, 0.0f, 1.15f);
                        Say("AUTOAIM", I18n::Pick(L"\u00A1Al\u00E9jate!", L"Get back!"), true);
                    }
                }
            }
        }

        int32_t lx = 0, ly = 0, lz = 0;
        bool alive = false;
        int32_t hpOrDmg = 0;
        bool valid = GetEntityPose(g_lockedEntity, g_lockedType, lx, ly, lz, alive, hpOrDmg);
        if (!valid || !alive) {
            bool wasCar = IsVehicleType(g_lockedType);
            AudioCues::Play(AudioCues::Cue::KillConfirm, 0.0f, 1.05f);
            AccessLog::FormatA(AccessLog::Level::Info, "AUTOAIM",
                "Target eliminated (type=%d ptr=%p)", static_cast<int>(g_lockedType), g_lockedEntity);
            if (!AudioCues::IsEnabled()) {
                Say("AUTOAIM", wasCar
                    ? I18n::Pick(L"Destruido", L"Destroyed")
                    : I18n::Pick(L"Abatido", L"Eliminated"), true);
            }
            ClearLockState();
        } else {
            bool damaged = IsVehicleType(g_lockedType) ? (hpOrDmg > g_lastHealthOrDmg + 120)
                                                       : (hpOrDmg < g_lastHealthOrDmg);
            if (damaged && (now - g_lastHitCueTick) >= 70) {
                g_lastHitCueTick = now;
                AudioCues::Play(AudioCues::Cue::HitMarker, 0.0f, 0.95f);
            }
            g_lastHealthOrDmg = hpOrDmg;
        }
    }

    // -----------------------------------------------------------------------
    // 1. Special vehicle rear-drop weapons (Mines 17 / Oil Slick 16): Rear pursuer radar cue!
    // -----------------------------------------------------------------------
    if (inCar && wp.isRearDrop) {
        g_activelyTracking = false;
        double rad = playerCompass * DEG2RAD;
        double fwdX = std::sin(rad);
        double fwdY = -std::cos(rad);
        double rightX = std::cos(rad);
        double rightY = std::sin(rad);
        uint8_t wanted = Gta2::GetPedWantedLevel(ped);

        void* carMgr = Gta2::GetCarManager();
        bool rearEnemy = false;
        if (Gta2::IsPlausiblePtr(carMgr)) {
            void* oc = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(carMgr) + 0x04);
            int guard = 0;
            while (Gta2::IsPlausiblePtr(oc) && guard++ < 512) {
                if (oc != car && !Gta2::IsCarBurningOrWrecked(oc)) {
                    void* drv = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(oc) + 0x54);
                    bool isThreat = (g_filter == Filter::All && Gta2::IsPlausiblePtr(drv));
                    if (!isThreat && Gta2::IsPlausiblePtr(drv)) {
                        if (Gta2::GetPedTargetPed(drv) == ped || Gta2::GetPedAttackerPed(drv) == ped) isThreat = true;
                        else if (wanted > 0 && IsLawEnforcementPed(drv)) isThreat = true;
                    }
                    if (isThreat) {
                        int32_t ox = 0, oy = 0, oz = 0; int16_t orot = 0;
                        if (Gta2::GetCarPosAndRot(oc, ox, oy, oz, orot) &&
                            std::abs((oz >> 14) - (pz >> 14)) <= 1) {
                            double rx = ox * Gta2::FP_INV - pxd;
                            double ry = oy * Gta2::FP_INV - pyd;
                            double along = rx * fwdX + ry * fwdY;
                            double lat   = rx * rightX + ry * rightY;
                            if (along <= -1.2 && along >= -5.8 && std::fabs(lat) <= 2.3) {
                                rearEnemy = true;
                                break;
                            }
                        }
                    }
                }
                oc = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(oc) + 0x4C);
            }
        }
        if (rearEnemy && (now - g_lastRearCueTick) >= 1800) {
            g_lastRearCueTick = now;
            AudioCues::Play(AudioCues::Cue::RearThreat, 0.0f, 0.90f);
        }
        return controlBits;
    }

    if (!wp.supported) {
        g_activelyTracking = false;
        return controlBits;
    }

    // Check ammo (warn on fresh fire press if empty)
    bool hasAmmo = true;
    if (wid >= 0) {
        uint8_t ammo = Gta2::GetPlayerWeaponDisplayAmmo(localPlayer, wid);
        hasAmmo = (ammo > 0);
    }
    if (!hasAmmo) {
        g_activelyTracking = false;
        if (freshAttack) {
            AudioCues::Play(AudioCues::Cue::NoTarget, 0.0f, 0.90f);
            if ((now - g_lastAnnounceTick) >= 1600) {
                g_lastAnnounceTick = now;
                Say("AUTOAIM", I18n::Pick(L"Sin munici\u00F3n", L"Out of ammo"), true);
            }
        }
        return controlBits;
    }

    // Collect mission combat targets once per frame (O(17) HUD arrow scan, zero BFS!)
    std::vector<void*> missionPeds;
    std::vector<void*> missionCars;
    std::vector<void*> missionObjs;
    CollectMissionCombatPtrs(ped, car, missionPeds, missionCars, missionObjs);

    // -----------------------------------------------------------------------
    // 2. AXIAL CROSSHAIR SWEEP SCANNER:
    //    Whenever the player rotates on their axis (Left/Right held) with Auto-Aim ON,
    //    emit distinct sounds when pointing straight at any destructible Ped, Empty Car,
    //    Occupied Car, Mission Object, or Multi-Target Splash Group (for AoE weapons)!
    // -----------------------------------------------------------------------
    bool turnLeftDown  = (GetAsyncKeyState(VK_LEFT) & 0x8000) != 0;
    bool turnRightDown = (GetAsyncKeyState(VK_RIGHT) & 0x8000) != 0;
    bool moveFwdBack   = ((GetAsyncKeyState(VK_UP) & 0x8000) != 0) ||
                         ((GetAsyncKeyState(VK_DOWN) & 0x8000) != 0);
    bool turningOnAxis = (turnLeftDown || turnRightDown) && !autoWalkActive && (!inCar || !autoDriveActive);

    if (turningOnAxis && !attackDown) {
        double sweepRange = std::max(wp.maxRange, 10.5); // Let axis sweep feel generous even with short weapons
        constexpr double kHalfConeDeg = 13.5;

        void* bestSweepPtr = nullptr;
        DestructibleType bestSweepType = DestructibleType::Ped;
        double bestSweepDist = 999.0;
        double bestSweepX = 0.0, bestSweepY = 0.0;
        int bestSweepZ = pz >> 14;

        auto testSweep = [&](void* ptr, DestructibleType dtype) {
            int32_t tx = 0, ty = 0, tz = 0;
            bool alive = false; int32_t dummy = 0;
            if (!GetEntityPose(ptr, dtype, tx, ty, tz, alive, dummy) || !alive) return;
            double txd = tx * Gta2::FP_INV;
            double tyd = ty * Gta2::FP_INV;
            double dx = txd - pxd;
            double dy = tyd - pyd;
            double d = std::sqrt(dx * dx + dy * dy);
            if (d < 0.35 || d > sweepRange || d >= bestSweepDist) return;
            double comp = NormalizeDeg360(std::atan2(dx, -dy) * RAD2DEG);
            double angErr = std::fabs(WrapDeg180(comp - playerCompass));
            // Vehicles are wider than peds, so allow slightly wider crosshair hit cone when close
            double cone = IsVehicleType(dtype) ? (kHalfConeDeg + (d < 4.0 ? 5.0 : 2.0)) : kHalfConeDeg;
            if (angErr > cone) return;
            if (!CheckEntityLOS(px, py, pz, tx, ty, tz, d)) return;
            bestSweepPtr = ptr;
            bestSweepType = dtype;
            bestSweepDist = d;
            bestSweepX = txd;
            bestSweepY = tyd;
            bestSweepZ = tz >> 14;
        };

        // Sweep pedestrians on foot
        void* pedMgr = Gta2::GetPedManager();
        if (Gta2::IsPlausiblePtr(pedMgr)) {
            void* p = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(pedMgr) + 0x04);
            int guard = 0;
            while (Gta2::IsPlausiblePtr(p) && guard++ < 512) {
                void* nextP = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(p) + 0x160);
                if (p != ped && Gta2::GetPedHealth(p) > 0 && Gta2::GetPedCar(p) == nullptr) {
                    testSweep(p, DestructibleType::Ped);
                }
                p = nextP;
            }
        }
        // Sweep non-wrecked vehicles (distinguishing empty vs occupied!)
        void* carMgr = Gta2::GetCarManager();
        if (Gta2::IsPlausiblePtr(carMgr)) {
            void* oc = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(carMgr) + 0x04);
            int guard = 0;
            while (Gta2::IsPlausiblePtr(oc) && guard++ < 512) {
                void* nextC = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(oc) + 0x4C);
                if (oc != car && !Gta2::IsCarBurningOrWrecked(oc)) {
                    DestructibleType vt = IsCarOccupied(oc) ? DestructibleType::OccupiedVehicle
                                                            : DestructibleType::EmptyVehicle;
                    testSweep(oc, vt);
                }
                oc = nextC;
            }
        }
        // Sweep destructible mission objects (ttype == 4)
        for (void* obj : missionObjs) {
            testSweep(obj, DestructibleType::DestructibleObject);
        }

        if (bestSweepPtr != nullptr) {
            int blastCount = wp.isMultiTarget
                ? CountBlastTargets(bestSweepX, bestSweepY, bestSweepZ, wp.splashRadius, ped, car, missionObjs)
                : 1;
            bool isMulti = wp.isMultiTarget && (blastCount >= 2);
            bool entityChanged = (bestSweepPtr != g_sweptEntity) || (isMulti && !g_lastSweepWasMulti);
            DWORD minInterval = entityChanged ? 110 : 420;
            if ((now - g_lastSweepCueTick) >= minInterval) {
                g_lastSweepCueTick = now;
                AudioCues::Cue cue = ChooseCueForTarget(bestSweepType, blastCount, wp.isMultiTarget);
                // Slightly louder when closer!
                float distGain = static_cast<float>(ClampD(1.10 - (bestSweepDist / (sweepRange * 2.2)), 0.65, 1.05));
                AudioCues::Play(cue, 0.0f, distGain);
            }
            g_sweptEntity = bestSweepPtr;
            g_sweptType = bestSweepType;
            g_lastSweptTick = now;
            g_lastSweepWasMulti = isMulti;
        } else if ((now - g_lastSweptTick) >= 240) {
            g_sweptEntity = nullptr;
            g_lastSweepWasMulti = false;
        }

        // While manually sweeping on axis (without firing & not in turret), do NOT fight the player's rotation!
        if (!inCar || !wp.isTurret) {
            g_activelyTracking = false;
            return controlBits;
        }
    }

    // -----------------------------------------------------------------------
    // 3. Build candidate list using O(1) explicit selection (NO 30Hz ScanScene / BFS!)
    // -----------------------------------------------------------------------
    void* selEntity = nullptr;
    DestructibleType selType = DestructibleType::Ped;
    std::wstring selLabel;
    {
        Scanner::SceneTarget st;
        if (Scanner::GetExplicitSelectedTarget(st)) {
            ResolveScannerCombatEntity(st, ped, car, selEntity, selType, selLabel);
        }
    }

    AimCandidate bestClear;
    bool hasBestClear = false;
    AimCandidate selectedStatus;
    bool hasSelectedStatus = false;

    auto considerCandidate = [&](void* ptr, DestructibleType dtype, int basePriority, const std::wstring& label) {
        if (IsVehicleType(dtype) && !wp.canHitCars) return;
        int32_t tx = 0, ty = 0, tz = 0;
        bool alive = false;
        int32_t hpOrDmg = 0;
        if (!GetEntityPose(ptr, dtype, tx, ty, tz, alive, hpOrDmg) || !alive) return;

        double dx = tx * Gta2::FP_INV - pxd;
        double dy = ty * Gta2::FP_INV - pyd;
        double dist = std::sqrt(dx * dx + dy * dy);
        bool inRange = (dist <= wp.maxRange);
        bool los = inRange && CheckEntityLOS(px, py, pz, tx, ty, tz, dist);

        if (ptr == selEntity) {
            selectedStatus = {ptr, dtype, tx, ty, tz, dist, basePriority, inRange, los, label};
            hasSelectedStatus = true;
        }
        if (!inRange || !los) return;

        // Hysteresis bonus to keep locked onto current target instead of jittering
        int prio = basePriority;
        if (ptr == g_lockedEntity) prio += 18;
        // Magnetic handoff: if player JUST swept over this target with Left/Right and released (< 850ms),
        // strongly prefer locking onto the exact target they stopped on!
        if (ptr == g_sweptEntity && (now - g_lastSweptTick) <= 850) prio += 45;

        double effDist = dist;
        if (wp.isExplosive && dist < wp.minSafeDist) effDist += 20.0;

        if (!hasBestClear ||
            prio > bestClear.priority ||
            (prio == bestClear.priority && effDist < bestClear.dist)) {
            bestClear = {ptr, dtype, tx, ty, tz, dist, prio, true, true, label};
            hasBestClear = true;
        }
    };

    // Always evaluate explicitly selected combat target & recently swept crosshair target first!
    if (selEntity != nullptr) {
        considerCandidate(selEntity, selType, 120, selLabel);
    }
    if (g_sweptEntity != nullptr && g_sweptEntity != selEntity && (now - g_lastSweptTick) <= 850) {
        // In Enemies mode, NEVER hijack Auto-Aim onto empty parked cars during axis sweeps!
        bool allowSweepHandoff = (g_filter == Filter::All) ||
                                 (g_sweptType != DestructibleType::EmptyVehicle);
        if (allowSweepHandoff) {
            int sweepPrio = (g_filter == Filter::All) ? 102 : 72;
            considerCandidate(g_sweptEntity, g_sweptType, sweepPrio, I18n::Pick(L"Objetivo", L"Target"));
        }
    }

    if (g_filter != Filter::Selected) {
        uint8_t wanted = Gta2::GetPedWantedLevel(ped);

        auto isMissionPed = [&](void* p) {
            return std::find(missionPeds.begin(), missionPeds.end(), p) != missionPeds.end();
        };
        auto isMissionCar = [&](void* c) {
            return std::find(missionCars.begin(), missionCars.end(), c) != missionCars.end();
        };

        // Scan pedestrians
        void* pedMgr = Gta2::GetPedManager();
        if (Gta2::IsPlausiblePtr(pedMgr)) {
            void* p = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(pedMgr) + 0x04);
            int guard = 0;
            while (Gta2::IsPlausiblePtr(p) && guard++ < 512) {
                void* nextP = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(p) + 0x160);
                if (p != ped && p != selEntity && Gta2::GetPedHealth(p) > 0 && Gta2::GetPedCar(p) == nullptr) {
                    int prio = -1;
                    if (isMissionPed(p)) {
                        prio = 110;
                    } else if (Gta2::GetPedTargetPed(p) == ped || Gta2::GetPedAttackerPed(p) == ped) {
                        prio = 100;
                    } else if (wanted > 0 && IsLawEnforcementPed(p)) {
                        prio = 90;
                    } else {
                        uint8_t gi = Gta2::GetPedGangIconId(p);
                        if (gi >= 1 && gi <= 7 && Gta2::PedHasWeapon(p) &&
                            GetGangRespectForIcon(localPlayer, gi) < 0) {
                            prio = 80;
                        } else if (g_filter == Filter::All) {
                            prio = Gta2::PedHasWeapon(p) ? 55 : 40;
                        }
                    }

                    if (prio >= 0) {
                        considerCandidate(p, DestructibleType::Ped, prio, ShortPedLabel(p));
                    }
                }
                p = nextP;
            }
        }

        // Scan vehicles
        if (wp.canHitCars) {
            void* carMgr = Gta2::GetCarManager();
            if (Gta2::IsPlausiblePtr(carMgr)) {
                void* oc = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(carMgr) + 0x04);
                int guard = 0;
                while (Gta2::IsPlausiblePtr(oc) && guard++ < 512) {
                    void* nextC = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(oc) + 0x4C);
                    if (oc != car && oc != selEntity && !Gta2::IsCarBurningOrWrecked(oc)) {
                        int prio = -1;
                        std::wstring cname = I18n::Pick(L"Veh\u00EDculo", L"Vehicle");
                        bool occupied = IsCarOccupied(oc);
                        if (isMissionCar(oc)) {
                            prio = 105;
                            cname = I18n::Pick(L"Veh\u00EDculo objetivo", L"Target vehicle");
                        } else if (inCar || wp.isExplosive || g_filter == Filter::All) {
                            void* drv = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(oc) + 0x54);
                            if (Gta2::IsPlausiblePtr(drv)) {
                                if (Gta2::GetPedTargetPed(drv) == ped || Gta2::GetPedAttackerPed(drv) == ped) {
                                    prio = 85;
                                    cname = I18n::Pick(L"Veh\u00EDculo enemigo", L"Enemy vehicle");
                                } else if (wanted > 0 && IsLawEnforcementPed(drv)) {
                                    prio = 78;
                                    cname = I18n::Pick(L"Patrulla", L"Police car");
                                } else if (g_filter == Filter::All) {
                                    prio = 35;
                                }
                            } else if (g_filter == Filter::All && wp.isExplosive) {
                                prio = 22;
                            }
                        }
                        if (prio >= 0) {
                            considerCandidate(oc,
                                              occupied ? DestructibleType::OccupiedVehicle : DestructibleType::EmptyVehicle,
                                              prio, cname);
                        }
                    }
                    oc = nextC;
                }
            }
        }

        // Scan destructible mission objects
        for (void* obj : missionObjs) {
            if (obj != selEntity) {
                considerCandidate(obj, DestructibleType::DestructibleObject, 108,
                                  I18n::Pick(L"Objeto objetivo", L"Target object"));
            }
        }
    }

    // -----------------------------------------------------------------------
    // 4. No clear target in range + LOS
    // -----------------------------------------------------------------------
    if (!hasBestClear) {
        g_activelyTracking = false;
        g_lockedHadLos = false;
        g_throwStartTick = 0;
        g_throwReadyPlayed = false;

        if (hasSelectedStatus && (!selectedStatus.inRange || !selectedStatus.hasLos)) {
            if (g_lastBlockedEntity != selectedStatus.entityPtr && (now - g_lastBlockCueTick) >= 1200) {
                g_lastBlockedEntity = selectedStatus.entityPtr;
                g_lastBlockCueTick = now;
                double bdx = selectedStatus.x * Gta2::FP_INV - pxd;
                double bdy = selectedStatus.y * Gta2::FP_INV - pyd;
                double bComp = NormalizeDeg360(std::atan2(bdx, -bdy) * RAD2DEG);
                float gain = 1.0f;
                float pan = ComputeStereoPan(playerCompass, bComp, gain);
                AudioCues::Play(AudioCues::Cue::TargetBlocked, pan, gain * 0.85f);
            }
        } else {
            g_lastBlockedEntity = nullptr;
        }

        if (freshAttack && g_filter == Filter::Selected) {
            AudioCues::Play(AudioCues::Cue::NoTarget, 0.0f, 0.80f);
        }
        return controlBits;
    }

    // -----------------------------------------------------------------------
    // 5. Live target acquired -> track kinematics, compute exact aim angle & play type-specific cue!
    // -----------------------------------------------------------------------
    g_lastBlockedEntity = nullptr;
    double txd = bestClear.x * Gta2::FP_INV;
    double tyd = bestClear.y * Gta2::FP_INV;

    bool newLock = (bestClear.entityPtr != g_lockedEntity) || !g_lockedHadLos;
    if (bestClear.entityPtr != g_lockedEntity) {
        g_lockedEntity = bestClear.entityPtr;
        g_lockedType = bestClear.dtype;
        g_hasPrevTgtPos = false;
        g_tgtVx = 0.0;
        g_tgtVy = 0.0;
        int32_t dummyX = 0, dummyY = 0, dummyZ = 0;
        bool dummyAlive = false;
        GetEntityPose(g_lockedEntity, g_lockedType, dummyX, dummyY, dummyZ, dummyAlive, g_lastHealthOrDmg);
    } else {
        g_lockedType = bestClear.dtype;
    }
    g_lockedHadLos = true;

    if (g_hasPrevTgtPos) {
        DWORD dms = (now >= g_lastTgtKinTick) ? (now - g_lastTgtKinTick) : 33;
        double dt = ClampD(dms * 0.001, 0.015, 0.15);
        double ivx = (txd - g_prevTgtX) / dt;
        double ivy = (tyd - g_prevTgtY) / dt;
        if (std::fabs(ivx) < 30.0 && std::fabs(ivy) < 30.0) {
            g_tgtVx = g_tgtVx * 0.60 + ivx * 0.40;
            g_tgtVy = g_tgtVy * 0.60 + ivy * 0.40;
        }
    }
    g_prevTgtX = txd;
    g_prevTgtY = tyd;
    g_lastTgtKinTick = now;
    g_hasPrevTgtPos = true;

    double leadT = 0.0;
    if (wp.projSpeed < 80.0 && bestClear.dist > 1.5) {
        leadT = ClampD(bestClear.dist / wp.projSpeed, 0.0, 0.42);
    }
    double aimX = txd + g_tgtVx * leadT;
    double aimY = tyd + g_tgtVy * leadT;
    double aimCompass = NormalizeDeg360(std::atan2(aimX - pxd, -(aimY - pyd)) * RAD2DEG);
    int16_t aimRot = CompassToSpriteRot(aimCompass);

    // Stereo type-specific Lock-on (or MultiTargetBlast for AoE weapons!) when acquiring a new target / regaining LOS
    if (newLock && (now - g_lastLockCueTick) >= 240) {
        g_lastLockCueTick = now;
        int blastCount = wp.isMultiTarget
            ? CountBlastTargets(txd, tyd, bestClear.z >> 14, wp.splashRadius, ped, car, missionObjs)
            : 1;
        AudioCues::Cue lockCue = ChooseCueForTarget(bestClear.dtype, blastCount, wp.isMultiTarget);
        float gain = 1.0f;
        float pan = ComputeStereoPan(playerCompass, aimCompass, gain);
        AudioCues::Play(lockCue, pan, gain);
        AccessLog::FormatA(AccessLog::Level::Debug, "AUTOAIM",
            "Locked type=%d ptr=%p dist=%.2f blast=%d compass=%.1f rot=%d (inCar=%d)",
            static_cast<int>(bestClear.dtype), bestClear.entityPtr, bestClear.dist,
            blastCount, aimCompass, static_cast<int>(aimRot), inCar ? 1 : 0);
        if (!AudioCues::IsEnabled() && (now - g_lastAnnounceTick) >= 1500 && !bestClear.label.empty()) {
            g_lastAnnounceTick = now;
            Say("AUTOAIM", bestClear.label, false);
        }
    }

    // -----------------------------------------------------------------------
    // 6. Explosive self-damage guard (Rocket Launcher, Tank, Molotov, Grenade)
    // -----------------------------------------------------------------------
    if (wp.isExplosive && attackDown) {
        if (bestClear.dist < wp.minSafeDist) {
            controlBits &= ~Gta2::CTRL_ATTACK;
            if ((now - g_lastDangerTick) >= 900) {
                g_lastDangerTick = now;
                AudioCues::Play(AudioCues::Cue::DangerClose, 0.0f, 1.0f);
                if ((now - g_lastAnnounceTick) >= 1800) {
                    g_lastAnnounceTick = now;
                    Say("AUTOAIM", I18n::Pick(L"Muy cerca", L"Too close"), true);
                }
            }
        }
    }

    // -----------------------------------------------------------------------
    // 7. Grenade / Molotov hold-to-charge release ping (Cue::ThrowReady)
    // -----------------------------------------------------------------------
    if (wp.isThrown && !inCar) {
        if (attackDown && (controlBits & Gta2::CTRL_ATTACK) != 0) {
            if (g_throwStartTick == 0) {
                g_throwStartTick = now;
                g_throwReadyPlayed = false;
            }
            double normDist = ClampD((bestClear.dist - 2.5) / 6.0, 0.0, 1.0);
            DWORD optHoldMs = static_cast<DWORD>(180.0 + normDist * 900.0);
            if (!g_throwReadyPlayed && (now - g_throwStartTick) >= optHoldMs) {
                g_throwReadyPlayed = true;
                AudioCues::Play(AudioCues::Cue::ThrowReady, 0.0f, 1.0f);
            }
        } else {
            g_throwStartTick = 0;
            g_throwReadyPlayed = false;
        }
    }

    // -----------------------------------------------------------------------
    // 8. Apply continuous automatic aiming (NO CTRL_ATTACK and NO Auto-Walk required!)
    // -----------------------------------------------------------------------
    if (inCar) {
        if (wp.isTurret) {
            int16_t rotOffset = 0;
            void* turSpr = Gta2::GetCarTurretSprite(car, wid, rotOffset);
            if (Gta2::IsPlausiblePtr(turSpr)) {
                int r = (static_cast<int>(aimRot) - static_cast<int>(rotOffset)) % 1440;
                if (r < 0) r += 1440;
                *reinterpret_cast<int16_t*>(turSpr) = static_cast<int16_t>(r);
                g_activelyTracking = true;
            }
        } else if (wp.isCarFixed) {
            double err = WrapDeg180(aimCompass - playerCompass);
            bool manualSteer = turnLeftDown || turnRightDown;
            if (std::fabs(err) <= 10.0 && (now - g_lastLockCueTick) >= 650) {
                g_lastLockCueTick = now;
                AudioCues::Cue c = ChooseCueForTarget(bestClear.dtype, 1, false);
                AudioCues::Play(c, 0.0f, 0.90f);
            }
            if ((attackDown || autoDriveActive) && !manualSteer && std::fabs(err) > 4.0 && std::fabs(err) < 65.0) {
                controlBits &= ~(Gta2::CTRL_LEFT | Gta2::CTRL_RIGHT);
                if (err > 0.0) controlBits |= Gta2::CTRL_RIGHT;
                else           controlBits |= Gta2::CTRL_LEFT;
                g_activelyTracking = true;
            } else {
                g_activelyTracking = (std::fabs(err) <= 10.0);
            }
        }
    } else {
        bool manualMove = moveFwdBack || turnLeftDown || turnRightDown;
        if (attackDown) {
            if (autoWalkActive && !manualMove) {
                controlBits &= ~(Gta2::CTRL_UP | Gta2::CTRL_DOWN | Gta2::CTRL_LEFT | Gta2::CTRL_RIGHT);
            }
            Gta2::SetPedAimRotation(ped, aimRot);
            g_activelyTracking = true;
        } else if (!manualMove && !autoWalkActive) {
            Gta2::SetPedAimRotation(ped, aimRot);
            g_activelyTracking = true;
        } else {
            *reinterpret_cast<int16_t*>(reinterpret_cast<uint8_t*>(ped) + 0x130) = aimRot;
            g_activelyTracking = false;
        }
    }

    return controlBits;
}

} // namespace AutoAim
