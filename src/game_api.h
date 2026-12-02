#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "i18n.h"

namespace Gta2 {

// Fixed-point unit: 1.0 map block = 16384 (0x4000)
constexpr int32_t FP_ONE = 16384;
constexpr double  FP_INV = 1.0 / 16384.0;

// Verified control_status bitmasks (from gta2.exe 0x00591E9C & 0x0045F65F)
constexpr uint32_t CTRL_UP        = 0x001; // Forward / Accelerate
constexpr uint32_t CTRL_DOWN      = 0x002; // Backward / Brake
constexpr uint32_t CTRL_LEFT      = 0x004; // Turn Left
constexpr uint32_t CTRL_RIGHT     = 0x008; // Turn Right
constexpr uint32_t CTRL_ATTACK    = 0x010; // Attack / Shoot
constexpr uint32_t CTRL_ENTER_CAR = 0x020; // Enter / Exit Car
constexpr uint32_t CTRL_HANDBRAKE = 0x040; // Jump / Handbrake
constexpr uint32_t CTRL_PREV_WEP  = 0x080; // Previous Weapon
constexpr uint32_t CTRL_NEXT_WEP  = 0x100; // Next Weapon
constexpr uint32_t CTRL_SPECIAL   = 0x200; // Horn / Burp / Special
constexpr uint32_t CTRL_SPECIAL2  = 0x400; // Alt
constexpr uint32_t CTRL_RSHIFT    = 0x800; // RShift

// Map block (12 bytes, official GTA 2 GMP block_info layout)
#pragma pack(push, 1)
struct MapBlock {
    uint16_t left;       // bit 0x0400 = solid wall (blocks movement across West edge)
    uint16_t right;      // bit 0x0400 = solid wall (blocks movement across East edge)
    uint16_t top;        // bit 0x0400 = solid wall (blocks movement across North edge)
    uint16_t bottom;     // bit 0x0400 = solid wall (blocks movement across South edge)
    uint16_t lid;        // top surface tile
    uint8_t  arrows;     // traffic arrows
    uint8_t  slopeType;  // bits 0..1: ground type (0=Air,1=Road,2=Pavement,3=Field); bits 2..7: slope/diagonal
};

struct MapZone {
    uint8_t type;        // 1=Navigation, 3=Restart, 4=Police, 5=Hospital, 7=Gang, 14=Save/Church, 15=Info, etc.
    uint8_t x;
    uint8_t y;
    uint8_t w;
    uint8_t h;
    uint8_t nameLen;
    char    name[1];     // variable-length ASCII name (nameLen bytes, not necessarily null-terminated)
};
#pragma pack(pop)

// Verified globals in gta2.exe v9.60 (base 0x00400000)
inline void*    GetGame()        { return *reinterpret_cast<void**>(0x005EB4FC); }
inline void*    GetGxt()         { return *reinterpret_cast<void**>(0x00671550); }
inline void*    GetMap()         { return *reinterpret_cast<void**>(0x00662C08); }
inline void*    GetHud()         { return *reinterpret_cast<void**>(0x00672F40); }
inline void*    GetCarManager()  { return *reinterpret_cast<void**>(0x005E4CA0); }
inline void*    GetPedManager()  { return *reinterpret_cast<void**>(0x005E5BBC); }
inline void*    GetObjectPool()   { return *reinterpret_cast<void**>(0x00665784); }
inline void*    GetGangManager()  { return *reinterpret_cast<void**>(0x005EB898); }
inline void*    GetTrainManager() { return *reinterpret_cast<void**>(0x0066BB50); }
inline uint8_t  IsInFrontend()    { return *reinterpret_cast<uint8_t*>(0x00595018); }
inline HWND     GetMainHwnd()    { return *reinterpret_cast<HWND*>(0x00673D18); }

inline bool IsPlausiblePtr(const void* p) {
    uintptr_t v = reinterpret_cast<uintptr_t>(p);
    return v >= 0x00010000u && v < 0x7FFF0000u;
}

// Verified in gta2.exe 0x004CA7AC -> 0x004C7350: returns true whenever a gang mission script is active
inline bool IsOnMission() {
    void* sm = *reinterpret_cast<void**>(0x006644BC);
    if (!IsPlausiblePtr(sm)) return false;
    const int32_t* flagPtr = *reinterpret_cast<const int32_t* const*>(reinterpret_cast<const uint8_t*>(sm) + 0x344);
    if (!IsPlausiblePtr(flagPtr)) return false;
    return (*flagPtr != 0);
}

// Verified native functions in gta2.exe v9.60
typedef int(__thiscall *FrontendTickFn)(void* frontend);
typedef void(__thiscall *FrontendGetDynTextFn)(void* frontend, uint32_t screenId, uint32_t optIdx, const wchar_t** outText);
typedef int(__stdcall *WrapTextFn)(wchar_t* dst, const wchar_t* src, int maxWidth, int font);
typedef void(__thiscall *VoidThisFn)(void* self);
typedef const wchar_t*(__thiscall *GxtFindFn)(void* gxt, const char* key);
typedef void*(__thiscall *PlayerGetPedFn)(void* player);
typedef const wchar_t*(__thiscall *CarGetNameFn)(void* car);
typedef void(__thiscall *PlayerProcessControlsFn)(void* player, uint32_t controlBits);
typedef MapBlock*(__thiscall *MapGetBlockFn)(void* map, int x, int y, int z);
typedef MapBlock*(__thiscall *MapGetGroundBlockFn)(void* map, int x, int y, int* outZ);
typedef MapZone*(__thiscall *MapGetZoneByIndexFn)(void* map, uint32_t idx);
typedef uint8_t(__thiscall *MapCheckStepBlockedFn)(void* map, int x, int y, int z, int dir, int8_t* outDeltaZ, uint8_t checkFlag);
typedef uint8_t(__thiscall *WeaponGetDisplayAmmoFn)(void* weapon);
typedef uint8_t(__thiscall *PedGetWantedLevelFn)(void* ped);
typedef uint8_t(__thiscall *PlayerGetIdFn)(void* player);
typedef uint8_t(__thiscall *MapHasLineOfSightFn)(
    void* map, int32_t padX, int32_t padY, int32_t padZ,
    int32_t x2, int32_t y2, int32_t z2,
    int32_t x1, int32_t y1, int32_t z1);
typedef void**(__thiscall *CarGetAttachmentSpriteFn)(void* car, int32_t attachId);
typedef void*(__thiscall *TrainGetLeadCarFn)(void* trainMgr, void* car);
typedef int32_t*(__thiscall *CarGetSpeedFn)(void* car, int32_t* outSpeed);

static const FrontendTickFn          Orig_FrontendTick      = reinterpret_cast<FrontendTickFn>(0x0045A320);
static const FrontendGetDynTextFn    Fn_GetDynamicOptText   = reinterpret_cast<FrontendGetDynTextFn>(0x00452200);
static const WrapTextFn              Orig_WrapText          = reinterpret_cast<WrapTextFn>(0x004C2450);
static const VoidThisFn              Orig_HudBigWrap        = reinterpret_cast<VoidThisFn>(0x004C5FE0);
static const VoidThisFn              Orig_HudPickupMeasure  = reinterpret_cast<VoidThisFn>(0x004C69D0);
static const VoidThisFn              Orig_HudTickerMeasure  = reinterpret_cast<VoidThisFn>(0x004C6A60);
static const VoidThisFn              Orig_HudZoneMeasure    = reinterpret_cast<VoidThisFn>(0x004C6AD0);
static const GxtFindFn               Orig_GxtFind           = reinterpret_cast<GxtFindFn>(0x004C23A0);
static const VoidThisFn              Orig_HudZoneUpdate     = reinterpret_cast<VoidThisFn>(0x004C6B70);
static const PlayerGetPedFn          Fn_PlayerGetPed        = reinterpret_cast<PlayerGetPedFn>(0x004A5150);
static const CarGetNameFn            Fn_CarGetName          = reinterpret_cast<CarGetNameFn>(0x0041F700);
static const PlayerProcessControlsFn Orig_PlayerControls    = reinterpret_cast<PlayerProcessControlsFn>(0x004A4930);
static const MapGetBlockFn           Fn_MapGetBlock             = reinterpret_cast<MapGetBlockFn>(0x004653C0);
static const MapGetGroundBlockFn     Fn_MapGetGroundBlock       = reinterpret_cast<MapGetGroundBlockFn>(0x00466990);
static const MapGetGroundBlockFn     Fn_MapGetGroundBlockBelowZ = reinterpret_cast<MapGetGroundBlockFn>(0x00466A00);
static const MapGetZoneByIndexFn     Fn_MapGetZoneByIndex       = reinterpret_cast<MapGetZoneByIndexFn>(0x00462E40);
static const MapCheckStepBlockedFn   Fn_MapCheckStepBlocked     = reinterpret_cast<MapCheckStepBlockedFn>(0x004656D0);
static const MapHasLineOfSightFn     Fn_MapHasLineOfSight       = reinterpret_cast<MapHasLineOfSightFn>(0x00469F90);
static const CarGetAttachmentSpriteFn Fn_CarGetAttachmentSprite = reinterpret_cast<CarGetAttachmentSpriteFn>(0x004BE980);
static const TrainGetLeadCarFn       Fn_TrainGetLeadCar         = reinterpret_cast<TrainGetLeadCarFn>(0x004B1B40);
static const CarGetSpeedFn           Fn_CarGetSpeed             = reinterpret_cast<CarGetSpeedFn>(0x00421D90);
static const WeaponGetDisplayAmmoFn  Fn_WeaponGetDisplayAmmo    = reinterpret_cast<WeaponGetDisplayAmmoFn>(0x004A4FB0);
static const PedGetWantedLevelFn     Fn_PedGetWantedLevel       = reinterpret_cast<PedGetWantedLevelFn>(0x00434C00);
static const PlayerGetIdFn           Fn_PlayerGetId             = reinterpret_cast<PlayerGetIdFn>(0x004219D0);

// Inline entity accessors (verified from disassembly)
inline void* GetLocalPlayer() {
    void* g = GetGame();
    if (!IsPlausiblePtr(g)) return nullptr;
    void* p = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(g) + 0x38);
    return IsPlausiblePtr(p) ? p : nullptr;
}

inline void* GetLocalPed() {
    void* player = GetLocalPlayer();
    if (!player) return nullptr;
    void* ped = Fn_PlayerGetPed(player);
    return IsPlausiblePtr(ped) ? ped : nullptr;
}

inline void GetPedPos(const void* ped, int32_t& x, int32_t& y, int32_t& z) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(ped);
    x = *reinterpret_cast<const int32_t*>(p + 0x1AC);
    y = *reinterpret_cast<const int32_t*>(p + 0x1B0);
    z = *reinterpret_cast<const int32_t*>(p + 0x1B4);
}

inline void* GetPedCar(const void* ped) {
    if (!IsPlausiblePtr(ped)) return nullptr;
    void* c = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(ped) + 0x16C);
    return IsPlausiblePtr(c) ? c : nullptr;
}

inline void* GetPedSprite(const void* ped) {
    if (!IsPlausiblePtr(ped)) return nullptr;
    void* b4 = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(ped) + 0x168);
    if (!IsPlausiblePtr(b4)) return nullptr;
    void* spr = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(b4) + 0x80);
    return IsPlausiblePtr(spr) ? spr : nullptr;
}

inline int16_t GetPedHealth(const void* ped) {
    if (!IsPlausiblePtr(ped)) return 0;
    return *reinterpret_cast<const int16_t*>(reinterpret_cast<const uint8_t*>(ped) + 0x216);
}

inline int32_t GetPedOccupation(const void* ped) {
    if (!IsPlausiblePtr(ped)) return 0;
    return *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(ped) + 0x240);
}

inline bool GetSpritePosAndRot(const void* spr, int32_t& x, int32_t& y, int32_t& z, int16_t& rot) {
    if (!IsPlausiblePtr(spr)) return false;
    const uint8_t* s = reinterpret_cast<const uint8_t*>(spr);
    rot = *reinterpret_cast<const int16_t*>(s + 0x00);
    x   = *reinterpret_cast<const int32_t*>(s + 0x14);
    y   = *reinterpret_cast<const int32_t*>(s + 0x18);
    z   = *reinterpret_cast<const int32_t*>(s + 0x1C);
    return true;
}

inline bool GetCarPosAndRot(const void* car, int32_t& x, int32_t& y, int32_t& z, int16_t& rot) {
    if (!IsPlausiblePtr(car)) return false;
    void* cspr = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(car) + 0x50);
    return GetSpritePosAndRot(cspr, x, y, z, rot);
}

inline bool GetPedRotation(const void* ped, int16_t& rot) {
    void* car = GetPedCar(ped);
    if (car) {
        void* cspr = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(car) + 0x50);
        if (IsPlausiblePtr(cspr)) {
            rot = *reinterpret_cast<int16_t*>(cspr);
            return true;
        }
    }
    void* spr = GetPedSprite(ped);
    if (spr) {
        rot = *reinterpret_cast<int16_t*>(spr);
        return true;
    }
    return false;
}

inline int32_t GetCarModelId(const void* car) {
    if (!IsPlausiblePtr(car)) return -1;
    return *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(car) + 0x84);
}

// Verified in gta2.exe 0x00421610 & 0x00424FC9:
// 59 (0x3B) = passenger train coach (ONLY train carriage the player can board!)
// 60 (0x3C) = locomotive (TRAINCAB), 61 (0x3D) = flatbed (TRAINFB), 6 (0x06) = boxcar
inline bool IsTrainModel(int32_t modelId) {
    return (modelId == 59 || modelId == 60 || modelId == 61 || modelId == 6);
}

inline bool IsTrainPassengerCoach(const void* car) {
    return GetCarModelId(car) == 59;
}

inline void* GetTrainLeadCar(void* car) {
    if (!IsPlausiblePtr(car)) return nullptr;
    void* tm = GetTrainManager();
    if (!IsPlausiblePtr(tm)) return nullptr;
    void* lead = Fn_TrainGetLeadCar(tm, car);
    return IsPlausiblePtr(lead) ? lead : nullptr;
}

// Verified in gta2.exe 0x00421D90 & 0x00424F33: returns fixed-point speed magnitude (0 = stopped).
inline int32_t GetCarSpeedFixed(void* car) {
    if (!IsPlausiblePtr(car)) return 0;
    int32_t spd = 0;
    Fn_CarGetSpeed(car, &spd);
    return (spd < 0) ? -spd : spd;
}

inline int32_t GetCarLockStatus(const void* car) {
    if (!IsPlausiblePtr(car)) return 0;
    return *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(car) + 0x98);
}

inline int32_t GetCarPhysicsState(const void* car) {
    if (!IsPlausiblePtr(car)) return 0;
    return *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(car) + 0x9C);
}

inline bool IsCarLockedForPlayer(const void* car) {
    // Verified in gta2.exe:
    // car + 0x98: door lock (6 = LOCKED / LOCKOUT_PLAYER, 8 = LOCKED_OUTSIDE)
    // car + 0x9C: physics/damage state (7 = destroyed/wrecked hulk)
    int32_t lock = GetCarLockStatus(car);
    int32_t state = GetCarPhysicsState(car);
    return (lock == 6 || lock == 8 || state == 7);
}

inline bool IsCarBurningOrWrecked(const void* car) {
    if (!IsPlausiblePtr(car)) return false;
    int32_t state = GetCarPhysicsState(car);
    return (state == 6 || state == 7);
}

// Verified in gta2.exe 0x00424F25..0x00424FE2:
// A passenger train coach (model 59) is boardable iff it is not burning/wrecked
// and its train's lead locomotive has zero speed (stopped at a station).
inline bool IsTrainBoardable(void* car) {
    if (!IsTrainPassengerCoach(car)) return false;
    if (IsCarBurningOrWrecked(car)) return false;
    int32_t spd = GetCarSpeedFixed(car);
    return spd <= 64; // ~0.004 blocks/tick (stopped at station)
}

inline bool IsCarSmoking(const void* car) {
    if (!IsPlausiblePtr(car)) return false;
    return GetCarPhysicsState(car) == 5;
}

// Verified in gta2.exe 0x00421B90 & 0x004248A0:
// car + 0x74 = int16_t carDamage (0 = 100% healthy, 0x3E80 = 50% engine degrade, 0x7D00 = 32000 destroyed)
inline int16_t GetCarDamageRaw(const void* car) {
    if (!IsPlausiblePtr(car)) return 0;
    return *reinterpret_cast<const int16_t*>(reinterpret_cast<const uint8_t*>(car) + 0x74);
}

inline int GetCarHealthPercent(const void* car) {
    if (!IsPlausiblePtr(car)) return 100;
    int32_t st = GetCarPhysicsState(car);
    if (st == 6 || st == 7) return 0;
    int32_t dmg = static_cast<int32_t>(GetCarDamageRaw(car));
    if (dmg <= 0) return 100;
    if (dmg >= 32000) return 0;
    int pct = 100 - (dmg * 100) / 32000;
    if (pct < 1) pct = 1;
    if (pct > 100) pct = 100;
    return pct;
}

// Verified in gta2.exe 0x00433190, 0x004331E0, 0x0043574E, 0x00435762, 0x0043C8AD:
inline int8_t GetPedRemap(const void* ped) {
    if (!IsPlausiblePtr(ped)) return -1;
    return *reinterpret_cast<const int8_t*>(reinterpret_cast<const uint8_t*>(ped) + 0x244);
}

inline int32_t GetPedGangCarModel(const void* ped) {
    if (!IsPlausiblePtr(ped)) return 0;
    return *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(ped) + 0x274);
}

inline bool PedHasWeapon(const void* ped) {
    if (!IsPlausiblePtr(ped)) return false;
    void* w = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(ped) + 0x170);
    return IsPlausiblePtr(w);
}

// Verified in gta2.exe 0x00403AF0, 0x00403B10, 0x00433DD0, 0x00436468, 0x004364A0:
inline void* GetPedTargetPed(const void* ped) {
    if (!IsPlausiblePtr(ped)) return nullptr;
    void* t = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(ped) + 0x14C);
    return IsPlausiblePtr(t) ? t : nullptr;
}

inline void* GetPedAttackerPed(const void* ped) {
    if (!IsPlausiblePtr(ped)) return nullptr;
    void* a = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(ped) + 0x154);
    return IsPlausiblePtr(a) ? a : nullptr;
}

inline int32_t GetPedObjective(const void* ped) {
    if (!IsPlausiblePtr(ped)) return 0;
    return *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(ped) + 0x258);
}

inline int32_t GetPedState(const void* ped) {
    if (!IsPlausiblePtr(ped)) return 0;
    return *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(ped) + 0x278);
}

inline int32_t GetPedWeaponId(const void* ped) {
    if (!IsPlausiblePtr(ped)) return -1;
    void* w = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(ped) + 0x170);
    if (!IsPlausiblePtr(w)) return -1;
    return *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(w) + 0x1C);
}

// Verified in gta2.exe 0x00433A30 (b4+0x40), 0x004361B0, 0x0043E3A0 (ped+0x12C/0x130) & 0x004CF4E2 (spr+0x00):
// Sets the canonical on-foot aim/facing angle (0..1439 quarter-degrees) used by ALL GTA 2 on-foot weapons!
inline bool SetPedAimRotation(void* ped, int16_t rot) {
    if (!IsPlausiblePtr(ped)) return false;
    int r = static_cast<int>(rot) % 1440;
    if (r < 0) r += 1440;
    int16_t norm = static_cast<int16_t>(r);
    uint8_t* p = reinterpret_cast<uint8_t*>(ped);
    *reinterpret_cast<int16_t*>(p + 0x12C) = norm;
    *reinterpret_cast<int16_t*>(p + 0x130) = norm;
    void* b4 = *reinterpret_cast<void**>(p + 0x168);
    if (IsPlausiblePtr(b4)) {
        *reinterpret_cast<int16_t*>(reinterpret_cast<uint8_t*>(b4) + 0x40) = norm;
        void* spr = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(b4) + 0x80);
        if (IsPlausiblePtr(spr)) {
            *reinterpret_cast<int16_t*>(spr) = norm;
        }
        return true;
    }
    return false;
}

// Verified in gta2.exe 0x004CFEE5 (Tank 0x94), 0x004D00A5 (Jeep 0xF8), 0x004CFD9A (FireTruck 0x72):
inline void* GetCarTurretSprite(void* car, int16_t weaponId, int16_t& outRotOffset) {
    outRotOffset = 0;
    if (!IsPlausiblePtr(car)) return nullptr;
    int32_t attachId = 0;
    if (weaponId == 19) {
        attachId = 0x94; // Tank cannon turret
    } else if (weaponId == 22) {
        attachId = 0xF8; // Army Jeep gun turret
    } else if (weaponId == 20 || weaponId == 21) {
        attachId = 0x72; // Fire Truck water / flame turret
        outRotOffset = *reinterpret_cast<const int16_t*>(0x00673B78);
    } else {
        return nullptr;
    }
    void** slot = Fn_CarGetAttachmentSprite(car, attachId);
    if (!IsPlausiblePtr(slot)) return nullptr;
    void* spr = *slot;
    return IsPlausiblePtr(spr) ? spr : nullptr;
}

// Verified in gta2.exe 0x00469F90 (called by char.cpp 0x437B1A & weapon.cpp 0x4CF22B):
// Native 3D line-of-sight raycaster against GTA 2 map geometry & bullet-blocking walls.
inline bool HasLineOfSight3D(int32_t x1, int32_t y1, int32_t z1, int32_t x2, int32_t y2, int32_t z2) {
    void* map = GetMap();
    void* scratchMgr = *reinterpret_cast<void**>(0x00665788);
    if (!IsPlausiblePtr(map) || !IsPlausiblePtr(scratchMgr)) return true;
    void* scratchSpr = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(scratchMgr) + 0x58);
    if (!IsPlausiblePtr(scratchSpr)) return true;
    int32_t pad = *reinterpret_cast<const int32_t*>(0x0067395C);
    if (pad <= 0 || pad > FP_ONE) pad = 0x0400; // 1/16 block fallback
    return Fn_MapHasLineOfSight(map, pad, pad, pad, x2, y2, z2, x1, y1, z1) != 0;
}

// Resolve a ped's exact gang iconId (1..7) via GangManager (0x5EB898) or active-district remap fallback
inline uint8_t GetPedGangIconId(const void* ped) {
    if (!IsPlausiblePtr(ped)) return 0;
    int32_t carModel = GetPedGangCarModel(ped);
    void* gm = GetGangManager();
    if (carModel > 0 && IsPlausiblePtr(gm)) {
        for (int i = 0; i < 10; ++i) {
            const uint8_t* g = reinterpret_cast<const uint8_t*>(gm) + i * 0x144;
            if (g[0] != 0) {
                int32_t gCar = *reinterpret_cast<const int32_t*>(g + 0x13C);
                if (gCar == carModel) {
                    uint8_t icon = g[0x138];
                    if (icon >= 1 && icon <= 7) return icon;
                }
            }
        }
    }
    // Remap fallback: ONLY accept if ped is NOT a generic civilian (occ 3=Dummy, 42=DummyDriver)
    // AND that gang icon actually exists in the current district's GangManager!
    int32_t occ = GetPedOccupation(ped);
    if (occ == 3 || occ == 42) return 0;
    int8_t remap = GetPedRemap(ped);
    uint8_t candidateIcon = 0;
    switch (remap) {
        case 8:  candidateIcon = 3; break; // Zaibatsu
        case 9:  candidateIcon = 1; break; // Loonies / Piraos
        case 10: candidateIcon = 2; break; // Yakuza
        case 11: candidateIcon = 4; break; // Rednecks
        case 12: candidateIcon = 5; break; // SRS Scientists
        case 13: candidateIcon = 6; break; // Hare Krishna
        case 14: candidateIcon = 7; break; // Russian Mafia
        default: return 0;
    }
    if (IsPlausiblePtr(gm)) {
        bool existsInDistrict = false;
        for (int i = 0; i < 10; ++i) {
            const uint8_t* g = reinterpret_cast<const uint8_t*>(gm) + i * 0x144;
            if (g[0] != 0 && g[0x138] == candidateIcon) {
                existsInDistrict = true;
                break;
            }
        }
        if (!existsInDistrict) return 0;
    }
    return candidateIcon;
}

// Verified in gta2.exe 0x004C6290, 0x004C8CA0, 0x004C9310:
// Hud + 0x7E8 holds 4 slots of 12 bytes (0x0C):
//   +0x00: int32_t timerTicks (>= 0 active at 30 ticks/sec, -1 inactive)
//   +0x04: int32_t* counterPtr (non-null -> deref for live on-screen mission counter)
struct HudTimerInfo {
    bool    hasTimer = false;
    int32_t timerSeconds = 0;
    int32_t timerTicks = -1;
    bool    hasCounter = false;
    int32_t counterValue = 0;
    int     counterCount = 0;
    int32_t allCounters[4] = {0, 0, 0, 0};
};

inline HudTimerInfo ReadHudTimersAndCounters() {
    HudTimerInfo info;
    void* hud = GetHud();
    if (!IsPlausiblePtr(hud)) return info;
    const uint8_t* base = reinterpret_cast<const uint8_t*>(hud) + 0x7E8;
    for (int i = 0; i < 4; ++i) {
        const uint8_t* slot = base + i * 0x0C;
        int32_t ticks = *reinterpret_cast<const int32_t*>(slot + 0x00);
        if (ticks >= 0 && ticks < 30 * 3600) {
            if (!info.hasTimer || ticks < info.timerTicks) {
                info.hasTimer = true;
                info.timerTicks = ticks;
                info.timerSeconds = (ticks + 29) / 30;
            }
        }
        const int32_t* cntPtr = *reinterpret_cast<const int32_t* const*>(slot + 0x04);
        if (IsPlausiblePtr(cntPtr)) {
            int32_t val = *cntPtr;
            if (!info.hasCounter) {
                info.hasCounter = true;
                info.counterValue = val;
            }
            if (info.counterCount < 4) {
                info.allCounters[info.counterCount++] = val;
            }
        }
    }
    return info;
}

// Player HUD stats (all offsets verified from Hud::DrawPlayerStats 0x4C9C20 & Player::AddScore 0x41DC40)
inline int16_t GetPlayerWeaponId(const void* localPlayer) {
    if (!IsPlausiblePtr(localPlayer)) return -1;
    return *reinterpret_cast<const int16_t*>(reinterpret_cast<const uint8_t*>(localPlayer) + 0x788);
}

inline void* GetPlayerWeaponPtr(const void* localPlayer, int16_t weaponId) {
    if (!IsPlausiblePtr(localPlayer) || weaponId < 0 || weaponId >= 28) return nullptr;
    void* w = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(localPlayer) + 0x718 + 4 * weaponId);
    return IsPlausiblePtr(w) ? w : nullptr;
}

inline uint8_t GetPlayerWeaponDisplayAmmo(const void* localPlayer, int16_t weaponId) {
    void* w = GetPlayerWeaponPtr(localPlayer, weaponId);
    if (!w) return 0;
    return Fn_WeaponGetDisplayAmmo(w); // 0xFF = infinite, else 0..99 bullets
}

inline uint32_t GetPlayerMoney(const void* localPlayer) {
    if (!IsPlausiblePtr(localPlayer)) return 0;
    return *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(localPlayer) + 0x2D4);
}

inline uint32_t GetPlayerLives(const void* localPlayer) {
    if (!IsPlausiblePtr(localPlayer)) return 0;
    return *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(localPlayer) + 0x684);
}

inline uint32_t GetPlayerMultiplier(const void* localPlayer) {
    if (!IsPlausiblePtr(localPlayer)) return 1;
    return *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(localPlayer) + 0x6BC);
}

inline uint16_t GetPlayerArmor(const void* localPlayer) {
    if (!IsPlausiblePtr(localPlayer)) return 0;
    return *reinterpret_cast<const uint16_t*>(reinterpret_cast<const uint8_t*>(localPlayer) + 0x6FA);
}

inline uint8_t GetPedWantedLevel(const void* ped) {
    if (!IsPlausiblePtr(ped)) return 0;
    return Fn_PedGetWantedLevel(const_cast<void*>(ped));
}

inline uint16_t GetMapZoneCount() {
    void* map = GetMap();
    if (!IsPlausiblePtr(map)) return 0;
    void* zt = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(map) + 0x32C);
    if (!IsPlausiblePtr(zt)) return 0;
    uint16_t cnt = *reinterpret_cast<uint16_t*>(zt);
    return (cnt <= 1000) ? cnt : 0;
}

// Text decoder (GTA 2 Spanish/European custom glyph indices -> Standard Unicode)
inline std::wstring DecodeGta2Text(const wchar_t* raw) {
    if (!raw || !IsPlausiblePtr(raw)) return L"";
    std::wstring out;
    out.reserve(128);
    bool lastWasSpace = true;
    for (size_t i = 0; i < 1024 && raw[i] != 0; ++i) {
        wchar_t ch = raw[i];
        if (ch == L'#') continue;
        if (ch >= 0x2150 && ch <= 0x217F) continue;
        switch (static_cast<uint16_t>(ch)) {
            case 0x0081: ch = L'\u00C1'; break; // Á
            case 0x0087: ch = L'\u00C9'; break; // É
            case 0x008B: ch = L'\u00CD'; break; // Í
            case 0x008F: ch = L'\u00D3'; break; // Ó
            case 0x0093: ch = L'\u00DA'; break; // Ú
            case 0x0098: ch = L'\u00E1'; break; // á
            case 0x009E: ch = L'\u00E9'; break; // é
            case 0x00A2: ch = L'\u00ED'; break; // í
            case 0x00A6: ch = L'\u00F3'; break; // ó
            case 0x00AA: ch = L'\u00FA'; break; // ú
            case 0x00AD: ch = L'\u00D1'; break; // Ñ
            case 0x00AE: ch = L'\u00F1'; break; // ñ
            case 0x00AF: ch = L'\u00BF'; break; // ¿
            case 0x00B0: ch = L'\u00A1'; break; // ¡
            case L'\r': case L'\n': case L'\t': ch = L' '; break;
            default: if (ch < 0x20) continue; break;
        }
        if (ch == L' ') {
            if (!lastWasSpace) { out.push_back(L' '); lastWasSpace = true; }
        } else {
            out.push_back(ch);
            lastWasSpace = false;
        }
    }
    while (!out.empty() && (out.back() == L' ' || out.back() == L'>')) out.pop_back();
    return out;
}

inline std::wstring LookupGxtKey(const char* key) {
    void* gxt = GetGxt();
    if (!IsPlausiblePtr(gxt) || !key || !key[0]) return L"";
    const wchar_t* raw = Orig_GxtFind(gxt, key);
    return DecodeGta2Text(raw);
}

inline const wchar_t* GetGangName(uint8_t iconId) {
    switch (iconId) {
        case 1: return I18n::Pick(L"Piraos", L"Loonies");
        case 2: return L"Yakuza";
        case 3: return L"Zaibatsu";
        case 4: return L"Rednecks";
        case 5: return I18n::Pick(L"Cient\u00EDficos SRS", L"SRS Scientists");
        case 6: return L"Hare Krishna";
        case 7: return I18n::Pick(L"Mafia Rusa", L"Russian Mafia");
        case 9: return I18n::Pick(L"Polic\u00EDa", L"Police");
        default: return nullptr;
    }
}

inline std::wstring GetWeaponName(int16_t weaponId) {
    if (weaponId < 0) return I18n::Pick(L"Pu\u00F1os", L"Fists");
    char key[16];
    snprintf(key, sizeof(key), "c%02d", static_cast<int>(weaponId));
    std::wstring name = LookupGxtKey(key);
    if (!name.empty() && name != L"na") return name;
    wchar_t fb[32];
    swprintf_s(fb, I18n::Pick(L"Arma %d", L"Weapon %d"), static_cast<int>(weaponId));
    return fb;
}

// Concise cardinal direction in GTA 2 world coordinates (+X = East, +Y = South, -Y = North)
inline int CompassDegToOctant(double deg) {
    deg = std::fmod(deg, 360.0);
    if (deg < 0.0) deg += 360.0;
    return static_cast<int>((deg + 22.5) / 45.0) % 8;
}

inline const wchar_t* GetOctantName(int oct) {
    static const wchar_t* kDirsEs[8] = {
        L"Norte", L"Noreste", L"Este", L"Sureste",
        L"Sur", L"Suroeste", L"Oeste", L"Noroeste"
    };
    static const wchar_t* kDirsEn[8] = {
        L"North", L"Northeast", L"East", L"Southeast",
        L"South", L"Southwest", L"West", L"Northwest"
    };
    int idx = ((oct % 8) + 8) % 8;
    return I18n::IsEnglish() ? kDirsEn[idx] : kDirsEs[idx];
}

inline const wchar_t* GetCardinalDirection(double dx, double dy) {
    if (std::fabs(dx) < 0.05 && std::fabs(dy) < 0.05) return I18n::Pick(L"aqu\u00ED", L"here");
    // Angle where 0 = North (-Y), 90 = East (+X), 180 = South (+Y), 270 = West (-X)
    double deg = std::atan2(dx, -dy) * (180.0 / 3.14159265358979323846);
    return GetOctantName(CompassDegToOctant(deg));
}

// Check if tile (tx, ty) has walkable ground (optional maxZ >= 0 scans under bridges/overpasses!)
// Returns groundZ (block index, where ped stands at pedZ = groundZ + 1) and groundType: 1=Road, 2=Pavement, 3=Field
inline bool QueryWalkableTile(int tx, int ty, int& outZ, uint8_t& outGroundType, MapBlock*& outBlock, int maxZ = -1) {
    outZ = 0; outGroundType = 0; outBlock = nullptr;
    if (tx < 1 || tx >= 255 || ty < 1 || ty >= 255) return false;
    void* map = GetMap();
    if (!IsPlausiblePtr(map)) return false;
    int gz = (maxZ >= 0) ? maxZ : 7;
    MapBlock* blk = (maxZ >= 0) ? Fn_MapGetGroundBlockBelowZ(map, tx, ty, &gz)
                                : Fn_MapGetGroundBlock(map, tx, ty, &gz);
    if (!IsPlausiblePtr(blk)) return false;
    uint8_t gt = blk->slopeType & 0x03;
    if (gt == 0) return false; // Air / void
    // Slopes 0 = flat, 1..40 = 26/7 deg slopes, 41..44 = 45 deg staircases/ramps!
    // Slopes >= 45 are diagonal wall corners / partial solid blocks.
    uint8_t slope = (blk->slopeType >> 2) & 0x3F;
    if (slope >= 45) return false;
    outZ = gz;
    outGroundType = gt;
    outBlock = blk;
    return true;
}

// Query ground info directly beneath a ped standing at integer Z level `pedZ` (where pedZ == ped->z >> 14).
// On a ramp/slope block, the slope lives at (x, y, pedZ) or (x, y, pedZ - 1); on flat ground it lives at (x, y, pedZ - 1).
inline bool QueryPedFloorAtZ(int tx, int ty, int pedZ, uint8_t& outGroundType, bool& outIsSlope) {
    outGroundType = 0;
    outIsSlope = false;
    if (tx < 1 || tx >= 255 || ty < 1 || ty >= 255 || pedZ < 1 || pedZ > 7) return false;
    void* map = GetMap();
    if (!IsPlausiblePtr(map)) return false;

    // 1. Check block at pedZ (ped standing ON a slope/staircase block)
    MapBlock* bCur = Fn_MapGetBlock(map, tx, ty, pedZ);
    if (IsPlausiblePtr(bCur)) {
        uint8_t gt = bCur->slopeType & 0x03;
        uint8_t sl = (bCur->slopeType >> 2) & 0x3F;
        if (gt != 0 && sl >= 1 && sl <= 44) {
            outGroundType = gt;
            outIsSlope = true;
            return true;
        }
    }

    // 2. Check block at pedZ - 1 (ped standing ON TOP of flat ground or top of a ramp)
    MapBlock* bBelow = Fn_MapGetBlock(map, tx, ty, pedZ - 1);
    if (IsPlausiblePtr(bBelow)) {
        uint8_t gt = bBelow->slopeType & 0x03;
        uint8_t sl = (bBelow->slopeType >> 2) & 0x3F;
        if (gt != 0 && sl < 45) {
            // Avoid drowning on water/void tiles (lid tile 0 with no surface at z=0)
            if (pedZ - 1 == 0 && (bBelow->lid & 0x03FF) == 0 && sl == 0) return false;
            outGroundType = gt;
            outIsSlope = (sl >= 1 && sl <= 44);
            return true;
        }
    }
    return false;
}

// Shared native orthogonal collision step using GTA 2's OWN AI collision engine (0x004656D0).
// Validates bounds, checks walls/fences/closed script doors/ramps, and outputs next integer Z level.
inline bool CheckNativeStep3D(int x, int y, int curZ, int dx, int dy, int& outNextZ) {
    outNextZ = curZ;
    int nx = x + dx;
    int ny = y + dy;
    if (nx < 2 || nx >= 254 || ny < 2 || ny >= 254) return false;
    if (curZ < 1 || curZ > 7) return false;

    int dir = 0;
    if (dx == 0 && dy == -1)      dir = 1; // North (-Y)
    else if (dx == 0 && dy == 1)  dir = 2; // South (+Y)
    else if (dx == 1 && dy == 0)  dir = 3; // East (+X)
    else if (dx == -1 && dy == 0) dir = 4; // West (-X)
    else return false;

    void* map = GetMap();
    if (!IsPlausiblePtr(map)) return false;

    int8_t dz = 0;
    if (Fn_MapCheckStepBlocked(map, x, y, curZ, dir, &dz, 1) != 0) return false;

    int nz = curZ + static_cast<int>(dz);
    if (nz < 1 || nz > 7) return false;
    outNextZ = nz;
    return true;
}

// Native 3D orthogonal step check for peds (handles 7/26/45 deg ramps, staircases, walls, overpasses).
inline bool CanWalkStep3D(int x, int y, int pedZ, int dx, int dy, int& outNextPedZ, uint8_t& outGroundType, bool& outIsSlope) {
    outNextPedZ = pedZ;
    outGroundType = 0;
    outIsSlope = false;
    int nz = pedZ;
    if (!CheckNativeStep3D(x, y, pedZ, dx, dy, nz)) return false;
    if (!QueryPedFloorAtZ(x + dx, y + dy, nz, outGroundType, outIsSlope)) return false;
    outNextPedZ = nz;
    return true;
}

// GMP traffic lane arrow bit for orthogonal step (dx, dy):
// Bit 0 (0x01)=West(-X), Bit 1 (0x02)=East(+X), Bit 2 (0x04)=North(-Y), Bit 3 (0x08)=South(+Y)
// Upper nibble (bits 4..7) mirrors the same 4 directions for red/junction arrows.
inline uint8_t GetTrafficArrowBit(int dx, int dy) {
    if (dx == -1 && dy == 0) return 0x01; // West
    if (dx ==  1 && dy == 0) return 0x02; // East
    if (dx ==  0 && dy == -1) return 0x04; // North
    if (dx ==  0 && dy ==  1) return 0x08; // South
    return 0;
}

// Query drivable ground info for a vehicle at integer Z level `carZ` (carZ == car->z >> 14).
// Strictly rejects 45-degree pedestrian staircases (slopes 41..44) and water/void.
inline bool QueryCarFloorAtZ(int tx, int ty, int carZ, uint8_t& outGroundType, uint8_t& outSlope, uint8_t& outArrows) {
    outGroundType = 0;
    outSlope = 0;
    outArrows = 0;
    if (tx < 1 || tx >= 255 || ty < 1 || ty >= 255 || carZ < 1 || carZ > 7) return false;
    void* map = GetMap();
    if (!IsPlausiblePtr(map)) return false;

    // 1. Check block at carZ (vehicle driving ON a gentle 7/26-deg road ramp)
    MapBlock* bCur = Fn_MapGetBlock(map, tx, ty, carZ);
    if (IsPlausiblePtr(bCur)) {
        uint8_t gt = bCur->slopeType & 0x03;
        uint8_t sl = (bCur->slopeType >> 2) & 0x3F;
        if (gt != 0 && sl >= 1 && sl <= 40) {
            outGroundType = gt;
            outSlope = sl;
            outArrows = bCur->arrows;
            return true;
        }
        // Reject 45-deg staircases & diagonal walls at carZ
        if (gt != 0 && sl >= 41) return false;
    }

    // 2. Check block at carZ - 1 (flat road/field/pavement or top of gentle road ramp)
    MapBlock* bBelow = Fn_MapGetBlock(map, tx, ty, carZ - 1);
    if (IsPlausiblePtr(bBelow)) {
        uint8_t gt = bBelow->slopeType & 0x03;
        uint8_t sl = (bBelow->slopeType >> 2) & 0x3F;
        if (gt != 0 && sl <= 40) {
            // Avoid water/void at z=0
            if (carZ - 1 == 0 && (bBelow->lid & 0x03FF) == 0 && sl == 0) return false;
            outGroundType = gt;
            outSlope = sl;
            outArrows = bBelow->arrows;
            return true;
        }
    }
    return false;
}

// Native 3D orthogonal step check tailored for vehicles (forbids 45-deg staircases, returns road/arrow metadata).
inline bool CanDriveStep3D(int x, int y, int carZ, int dx, int dy, int& outNextZ, uint8_t& outGroundType, uint8_t& outSlope, uint8_t& outArrows) {
    outNextZ = carZ;
    outGroundType = 0;
    outSlope = 0;
    outArrows = 0;
    int nz = carZ;
    if (!CheckNativeStep3D(x, y, carZ, dx, dy, nz)) return false;
    if (!QueryCarFloorAtZ(x + dx, y + dy, nz, outGroundType, outSlope, outArrows)) return false;
    outNextZ = nz;
    return true;
}

} // namespace Gta2
