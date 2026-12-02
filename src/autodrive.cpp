#include "autodrive.h"
#include "game_api.h"
#include "i18n.h"
#include "logger.h"
#include "nav_common.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <queue>
#include <vector>

namespace AutoDrive {

using NavCommon::PI;
using NavCommon::DEG2RAD;
using NavCommon::RAD2DEG;
using NavCommon::NormalizeDeg360;
using NavCommon::WrapDeg180;
using NavCommon::SpriteRotToCompass;
using NavCommon::ClampD;
using NavCommon::HasCarOnTile;

// ---------------------------------------------------------------------------
// Modular Driving Profile Configuration
// ---------------------------------------------------------------------------
struct DriveConfig {
    const char* logName;

    // Speed profile (blocks/sec)
    double maxCruiseSpeed;
    double mediumBendSpeed;
    double tightCornerSpeed;
    double tightCornerMidSpeed;
    double tightCornerFarSpeed;
    double errHeavySpeed;       // |headingErr| > 75 deg
    double errMidSpeed;         // |headingErr| > 42 deg
    double errLightSpeed;       // |headingErr| > 20 deg
    double approachDist;
    double approachSpeedScale;
    double crossTrafficSpeedCap;
    bool   checkCrossTraffic;
    bool   avoidPedestrians;

    // Road A* cost weights
    float  roadCost;
    float  fieldCost;
    float  sidewalkCost;
    float  wrongWayPenalty;
    float  laneChangePenalty;
    float  narrowAlleyPenalty;
    float  wallEdgePenalty;
    float  singleLanePenalty;
    float  turnPenalty;
    float  startupUTurnPenalty;
    float  trafficTilePenalty;
    float  nonRoadRampPenalty;

    // Pure-Pursuit & PD steering
    double lookaheadMin;
    double lookaheadGain;
    double lookaheadMax;
    double cornerLookaheadCap;
    double pdDamping;
    double steerFullHighDeg;
    double steerFineHighDeg;
    double steerFullLowDeg;

    // Traffic slalom / overtaking
    double trafficLookBase;
    double trafficLookGain;
    double trafficLookMax;
    double overtakeMinSpeed;
    double overtakeMaxSpeed;
    double followGapDist;

    // Handbrake cornering
    bool   allowHandbrakeTurn;
    double handbrakeMinSpeed;
    double handbrakeMinErrDeg;

    // Recovery timers (ms)
    DWORD  stuckNormalMs;
    DWORD  stuckTrafficWaitMs;
    DWORD  reversePinDelayMs;
    double reversePinMinMove;
    DWORD  threePointCooldownMs;
};

// Profile 0: "Normal" — Conduccion correcta, limpia, fluida y segura
static const DriveConfig kNormalCfg = {
    "Normal",
    /* maxCruiseSpeed      */ 7.8,
    /* mediumBendSpeed     */ 5.0,
    /* tightCornerSpeed    */ 2.8,
    /* tightCornerMidSpeed */ 4.4,
    /* tightCornerFarSpeed */ 6.0,
    /* errHeavySpeed       */ 1.8,
    /* errMidSpeed         */ 2.8,
    /* errLightSpeed       */ 4.6,
    /* approachDist        */ 10.5,
    /* approachSpeedScale  */ 0.72,
    /* crossTrafficSpeedCap*/ 4.4,
    /* checkCrossTraffic   */ true,
    /* avoidPedestrians    */ true,

    /* roadCost            */ 1.0f,
    /* fieldCost           */ 3.0f,
    /* sidewalkCost        */ 12.0f,
    /* wrongWayPenalty     */ 4.8f,
    /* laneChangePenalty   */ 0.35f,
    /* narrowAlleyPenalty  */ 6.5f,
    /* wallEdgePenalty     */ 0.55f,
    /* singleLanePenalty   */ 0.35f,
    /* turnPenalty         */ 0.75f,
    /* startupUTurnPenalty */ 4.2f,
    /* trafficTilePenalty  */ 3.8f,
    /* nonRoadRampPenalty  */ 11.0f,

    /* lookaheadMin        */ 2.0,
    /* lookaheadGain       */ 0.42,
    /* lookaheadMax        */ 5.6,
    /* cornerLookaheadCap  */ 2.3,
    /* pdDamping           */ 0.16,
    /* steerFullHighDeg    */ 7.0,
    /* steerFineHighDeg    */ 3.2,
    /* steerFullLowDeg     */ 9.0,

    /* trafficLookBase     */ 4.6,
    /* trafficLookGain     */ 0.60,
    /* trafficLookMax      */ 9.2,
    /* overtakeMinSpeed    */ 2.2,
    /* overtakeMaxSpeed    */ 5.4,
    /* followGapDist       */ 2.2,

    /* allowHandbrakeTurn  */ true,
    /* handbrakeMinSpeed   */ 4.8,
    /* handbrakeMinErrDeg  */ 64.0,

    /* stuckNormalMs       */ 1350,
    /* stuckTrafficWaitMs  */ 1800,
    /* reversePinDelayMs   */ 850,
    /* reversePinMinMove   */ 0.10,
    /* threePointCooldownMs*/ 3200
};

// Profile 1: "Rapido" — Maxima velocidad real y eficacia (ruta corta en asfalto limpio,
// ambos carriles libres, slalom a fondo, cero frenazos falsos)
static const DriveConfig kFastCfg = {
    "Rapido",
    /* maxCruiseSpeed      */ 20.0, // A fondo total en rectas (velocidad punta real del vehiculo)
    /* mediumBendSpeed     */ 10.5,
    /* tightCornerSpeed    */ 4.6,  // Paso rapido y limpio por esquinas reales de 90 grados
    /* tightCornerMidSpeed */ 7.5,
    /* tightCornerFarSpeed */ 12.5,
    /* errHeavySpeed       */ 2.8,
    /* errMidSpeed         */ 5.0,
    /* errLightSpeed       */ 8.5,
    /* approachDist        */ 6.2,  // Frenado tardio limpio al destino
    /* approachSpeedScale  */ 1.25,
    /* crossTrafficSpeedCap*/ 99.0,
    /* checkCrossTraffic   */ false,
    /* avoidPedestrians    */ false,

    /* roadCost            */ 1.0f,
    /* fieldCost           */ 2.0f,  // Usa plazas/explanadas abiertas solo si ahorran rodeo real
    /* sidewalkCost        */ 8.5f,  // Evita aceras llenas de farolas y cabinas que atascan!
    /* wrongWayPenalty     */ 1.45f, // Prefiere carril a favor para evitar choques frontales, pero recorta si ahorra rodeo!
    /* laneChangePenalty   */ 0.30f, // Lineas rectas limpias a maxima velocidad (sin zigzags)
    /* narrowAlleyPenalty  */ 6.5f,  // Evita callejones trampa de 1 casilla
    /* wallEdgePenalty     */ 0.45f,
    /* singleLanePenalty   */ 0.20f,
    /* turnPenalty         */ 0.55f, // Prefiere rectas largas a fondo en vez de zigzaguear
    /* startupUTurnPenalty */ 2.2f,
    /* trafficTilePenalty  */ 1.6f,
    /* nonRoadRampPenalty  */ 6.5f,

    /* lookaheadMin        */ 2.4,
    /* lookaheadGain       */ 0.55,
    /* lookaheadMax        */ 8.2,   // Lookahead largo a velocidad punta -> trayectoria estable
    /* cornerLookaheadCap  */ 2.8,
    /* pdDamping           */ 0.20,  // Amortiguacion firme a alta velocidad (sin trompos)
    /* steerFullHighDeg    */ 6.0,
    /* steerFineHighDeg    */ 2.6,
    /* steerFullLowDeg     */ 8.0,

    /* trafficLookBase     */ 5.0,   // Esquiva trafico en slalom manteniendo velocidad alta
    /* trafficLookGain     */ 0.60,
    /* trafficLookMax      */ 10.5,
    /* overtakeMinSpeed    */ 6.2,
    /* overtakeMaxSpeed    */ 16.0,
    /* followGapDist       */ 1.5,

    /* allowHandbrakeTurn  */ true,
    /* handbrakeMinSpeed   */ 5.4,   // Giro rapido con freno de mano en curvas reales cerradas
    /* handbrakeMinErrDeg  */ 54.0,

    /* stuckNormalMs       */ 1250,  // Suficiente margen para acelerar tras maniobras sin falsos atascos
    /* stuckTrafficWaitMs  */ 1250,
    /* reversePinDelayMs   */ 820,
    /* reversePinMinMove   */ 0.10,
    /* threePointCooldownMs*/ 2800
};

// Profile 2: "Seguir" — Seguimiento y escolta de vehiculos/objetivos en movimiento
// Mantiene distancia limpia (5.5-8.5 bloques), adapta velocidad al objetivo y nunca lo pierde
static const DriveConfig kFollowCfg = {
    "Seguir",
    /* maxCruiseSpeed      */ 14.0,
    /* mediumBendSpeed     */ 8.0,
    /* tightCornerSpeed    */ 3.8,
    /* tightCornerMidSpeed */ 6.2,
    /* tightCornerFarSpeed */ 9.5,
    /* errHeavySpeed       */ 2.3,
    /* errMidSpeed         */ 4.0,
    /* errLightSpeed       */ 6.8,
    /* approachDist        */ 8.5,
    /* approachSpeedScale  */ 0.85,
    /* crossTrafficSpeedCap*/ 99.0,
    /* checkCrossTraffic   */ false,
    /* avoidPedestrians    */ false,

    /* roadCost            */ 1.0f,
    /* fieldCost           */ 2.4f,
    /* sidewalkCost        */ 10.5f,
    /* wrongWayPenalty     */ 2.4f,
    /* laneChangePenalty   */ 0.30f,
    /* narrowAlleyPenalty  */ 6.5f,
    /* wallEdgePenalty     */ 0.50f,
    /* singleLanePenalty   */ 0.25f,
    /* turnPenalty         */ 0.60f,
    /* startupUTurnPenalty */ 2.5f,
    /* trafficTilePenalty  */ 2.2f,
    /* nonRoadRampPenalty  */ 8.0f,

    /* lookaheadMin        */ 2.2,
    /* lookaheadGain       */ 0.48,
    /* lookaheadMax        */ 6.8,
    /* cornerLookaheadCap  */ 2.5,
    /* pdDamping           */ 0.18,
    /* steerFullHighDeg    */ 6.5,
    /* steerFineHighDeg    */ 2.8,
    /* steerFullLowDeg     */ 8.5,

    /* trafficLookBase     */ 4.8,
    /* trafficLookGain     */ 0.58,
    /* trafficLookMax      */ 9.8,
    /* overtakeMinSpeed    */ 4.5,
    /* overtakeMaxSpeed    */ 12.0,
    /* followGapDist       */ 1.8,

    /* allowHandbrakeTurn  */ true,
    /* handbrakeMinSpeed   */ 5.2,
    /* handbrakeMinErrDeg  */ 58.0,

    /* stuckNormalMs       */ 1250,
    /* stuckTrafficWaitMs  */ 1300,
    /* reversePinDelayMs   */ 820,
    /* reversePinMinMove   */ 0.10,
    /* threePointCooldownMs*/ 2800
};

static Profile g_profile = Profile::Normal;
static bool g_profileDirty = false;

static const DriveConfig& Cfg() {
    switch (g_profile) {
        case Profile::Fast:   return kFastCfg;
        case Profile::Follow: return kFollowCfg;
        default:              return kNormalCfg;
    }
}

struct DrivePoint {
    int x = 0;
    int y = 0;
    int z = 0;       // vehicle integer Z level (car->z >> 14)
    uint8_t gt = 1;  // 1=Road, 2=Pavement, 3=Field
    bool isSlope = false;
};

enum class RecoverMode {
    None = 0,
    ReverseTurn,
    ForwardWiggle
};

static SpeakFn g_speakFn = nullptr;
static bool g_active = false;
static Scanner::SceneTarget g_target;
static bool g_runOverMode = false;
static void* g_runOverPedPtr = nullptr;

// Car Shop (modelId == 130) drive-through exit state:
// Automatically rolls out of the 1-tile-wide garage tunnel after triggering the workshop
// so both car doors are completely clear when Auto-Drive stops!
static bool   g_carShopExiting = false;
static bool   g_carShopReverseExit = false;
static double g_carShopExitX = 0.0;
static double g_carShopExitY = 0.0;
static DWORD  g_carShopExitStartTick = 0;

Profile GetProfile() {
    return g_profile;
}

const wchar_t* GetProfileName(Profile p) {
    switch (p) {
        case Profile::Normal: return L"Normal";
        case Profile::Fast:   return I18n::Pick(L"R\u00E1pido", L"Fast");
        case Profile::Follow: return I18n::Pick(L"Seguir", L"Follow");
        default:              return L"Normal";
    }
}

std::wstring CycleProfile() {
    int next = (static_cast<int>(g_profile) + 1) % static_cast<int>(Profile::Count);
    g_profile = static_cast<Profile>(next);
    if (g_active) {
        g_profileDirty = true; // Trigger immediate live route replan with new profile weights!
    }
    AccessLog::FormatA(AccessLog::Level::Info, "AUTODRIVE",
        "Driving profile switched -> %s (active=%d)", Cfg().logName, g_active ? 1 : 0);
    // Concise speech rule: announce ONLY the profile name!
    return GetProfileName(g_profile);
}

// Dense road-centerline path state
static std::vector<DrivePoint> g_path;
static size_t g_pathIdx = 0;
static int32_t g_lastPlanTargetX = 0;
static int32_t g_lastPlanTargetY = 0;
static DWORD g_lastPlanTick = 0;
static bool g_goalAdjusted = false;
static int g_resolvedGoalX = 0;
static int g_resolvedGoalY = 0;
static int g_resolvedGoalZ = 2;
static bool g_lastPlanReached = false;

// Real-time vehicle kinematics (EMA smoothed from sprite pos/rot every tick)
static bool g_hasPrevKin = false;
static double g_prevX = 0.0;
static double g_prevY = 0.0;
static double g_prevCompass = 0.0;
static double g_vx = 0.0;
static double g_vy = 0.0;
static double g_omegaDegSec = 0.0;
static DWORD g_lastTick = 0;
static uint32_t g_steerPulseCounter = 0;

// Session telemetry
static DWORD g_sessionStartTick = 0;
static double g_sessionDistAccum = 0.0;
static double g_sessionMaxSpeed = 0.0;
static int g_sessionTotalStucks = 0;

// Moving-target velocity tracking (for Follow/Shadowing, Fast Pursuit & Run-Over lead)
static bool g_hasPrevTargetKin = false;
static double g_prevTargetX = 0.0;
static double g_prevTargetY = 0.0;
static double g_targetVx = 0.0;
static double g_targetVy = 0.0;
static double g_targetSpeed = 0.0;
static DWORD g_targetStoppedSinceTick = 0;

// Smooth arrival braking state
static bool g_brakingToStop = false;
static DWORD g_brakeStartTick = 0;

// Stuck detection, traffic wait & 3-point reverse recovery state
static double g_progressAnchorX = 0.0;
static double g_progressAnchorY = 0.0;
static DWORD g_drivingMsAccum = 0;
static DWORD g_stuckGraceUntilTick = 0;
static int g_stuckRetries = 0;
static int g_totalStucksWithoutProgress = 0;
static double g_bestDistSeen = 1e9;
static bool g_hasLastStuck = false;
static double g_lastStuckX = 0.0;
static double g_lastStuckY = 0.0;
static RecoverMode g_recoverMode = RecoverMode::None;
static DWORD g_recoverUntilTick = 0;
static int g_recoverSteerSign = +1;
static double g_recoverStartX = 0.0;
static double g_recoverStartY = 0.0;
static DWORD g_recoverStartTick = 0;
static DWORD g_lastThreePointTick = 0;
static NavCommon::TempObstacleList g_tempBlocks;

// Fast reusable flat-array A* buffers (zero per-search allocation or memset!)
static std::vector<float>    g_gScoreBuf;
static std::vector<uint32_t> g_cameFromBuf;
static std::vector<uint8_t>  g_dirBuf;
static std::vector<uint8_t>  g_gtBuf;
static std::vector<uint8_t>  g_slopeBuf;
static std::vector<uint32_t> g_stampBuf;
static uint32_t g_searchStamp = 1;

static void Say(const wchar_t* msg, bool interrupt = true) {
    if (g_speakFn && msg && msg[0]) {
        g_speakFn("AUTODRIVE", msg, interrupt);
    }
}

void SetSpeakCallback(SpeakFn fn) {
    g_speakFn = fn;
}

bool IsActive() {
    return g_active;
}

bool IsRunOverActive() {
    return g_active && g_runOverMode;
}

static void* ResolveCrushablePed(const Scanner::SceneTarget& t) {
    if (t.kind == Scanner::TargetKind::Ped) {
        if (Gta2::IsPlausiblePtr(t.entityPtr) &&
            Gta2::GetPedHealth(t.entityPtr) > 0 &&
            Gta2::GetPedCar(t.entityPtr) == nullptr) {
            return t.entityPtr;
        }
        return nullptr;
    }
    if (t.kind == Scanner::TargetKind::Arrow && t.isMissionArrow && t.modelId == 2 &&
        Gta2::IsPlausiblePtr(t.entityPtr)) {
        uint8_t* arrow = reinterpret_cast<uint8_t*>(t.entityPtr);
        void* tsPtr = *reinterpret_cast<void**>(arrow + 0x78);
        if (Gta2::IsPlausiblePtr(tsPtr)) {
            void* targetPed = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(tsPtr) + 0x00);
            if (Gta2::IsPlausiblePtr(targetPed) &&
                Gta2::GetPedHealth(targetPed) > 0 &&
                Gta2::GetPedCar(targetPed) == nullptr) {
                return targetPed;
            }
        }
    }
    return nullptr;
}

bool GetActiveTarget(Scanner::SceneTarget& outTarget) {
    if (!g_active) return false;
    outTarget = g_target;
    return true;
}

void Stop(const wchar_t* speakReason) {
    if (!g_active) return;
    DWORD elapsedMs = GetTickCount() - g_sessionStartTick;
    double avgSpd = (elapsedMs > 200) ? (g_sessionDistAccum / (elapsedMs * 0.001)) : 0.0;
    g_active = false;
    g_profileDirty = false;
    g_runOverMode = false;
    g_runOverPedPtr = nullptr;
    g_carShopExiting = false;
    g_carShopReverseExit = false;
    g_path.clear();
    g_pathIdx = 0;
    g_hasPrevKin = false;
    g_brakingToStop = false;
    g_stuckRetries = 0;
    g_totalStucksWithoutProgress = 0;
    g_hasLastStuck = false;
    g_recoverMode = RecoverMode::None;
    g_recoverUntilTick = 0;
    AccessLog::SetBreadcrumb("autodrive", "off");
    AccessLog::FormatA(AccessLog::Level::Info, "AUTODRIVE",
        "Auto-Drive stopped [%s] (time=%.1fs dist=%.1f avgSpd=%.2f maxSpd=%.2f stucks=%d).",
        Cfg().logName, elapsedMs * 0.001, g_sessionDistAccum, avgSpd, g_sessionMaxSpeed, g_sessionTotalStucks);
    if (speakReason && speakReason[0]) {
        Say(speakReason, true);
    }
}

static void EvaluatePerpClearance(int x, int y, int z, int stepDx, int stepDy, int& outOpenSides, bool& outHasAdjRoad) {
    int p1x = (stepDx == 0) ? -1 : 0;
    int p1y = (stepDy == 0) ? -1 : 0;
    int nz = 0; uint8_t gt = 0, sl = 0, arr = 0;
    outOpenSides = 0;
    outHasAdjRoad = false;
    if (Gta2::CanDriveStep3D(x, y, z, p1x, p1y, nz, gt, sl, arr) && nz == z) {
        outOpenSides++;
        if (gt == 1) outHasAdjRoad = true;
    }
    if (Gta2::CanDriveStep3D(x, y, z, -p1x, -p1y, nz, gt, sl, arr) && nz == z) {
        outOpenSides++;
        if (gt == 1) outHasAdjRoad = true;
    }
}

static bool ResolveDriveGoal3D(int gx, int gy, int targetZ, int startZ,
                               int& outX, int& outY, int& outZ, bool& outAdjusted) {
    outAdjusted = false;
    uint8_t gt = 0, sl = 0, arr = 0;
    int refZ = (targetZ >= 1 && targetZ <= 7) ? targetZ : startZ;

    bool isFootOnlyTarget = (g_target.kind == Scanner::TargetKind::Phone ||
                             g_target.kind == Scanner::TargetKind::Pickup ||
                             (g_target.kind == Scanner::TargetKind::Arrow && !g_target.isMissionArrow));
    bool isMissionDriveWaypoint = (g_target.kind == Scanner::TargetKind::Arrow && g_target.isMissionArrow);

    if (Gta2::QueryCarFloorAtZ(gx, gy, refZ, gt, sl, arr)) {
        // For mission vehicle waypoints (e.g. Avalon station courtyard, crane bay, garage, drop-off),
        // drive RIGHT ONTO the exact target tile on ANY drivable ground (Road, Pavement, or Field)!
        if (isMissionDriveWaypoint || gt == 1 || (gt == 3 && (!isFootOnlyTarget || refZ <= 2))) {
            outX = gx; outY = gy; outZ = refZ;
            return true;
        }
    }

    int bestRoadX = 0, bestRoadY = 0, bestRoadZ = refZ, bestRoadScore = 99999;
    bool foundRoad = false;
    int bestOtherX = 0, bestOtherY = 0, bestOtherZ = refZ, bestOtherScore = 99999;
    bool foundOther = false;

    for (int r = 1; r <= 7; ++r) {
        for (int dy = -r; dy <= r; ++dy) {
            for (int dx = -r; dx <= r; ++dx) {
                if (std::abs(dx) != r && std::abs(dy) != r) continue;
                int cx = gx + dx, cy = gy + dy;
                if (cx < 3 || cx >= 253 || cy < 3 || cy >= 253) continue;

                int tryZs[2] = { refZ, 2 };
                if (isFootOnlyTarget && refZ > 2) { tryZs[0] = 2; tryZs[1] = refZ; }

                for (int zi = 0; zi < 2; ++zi) {
                    int candZ = tryZs[zi];
                    if (zi == 1 && candZ == tryZs[0]) continue;
                    bool ok = Gta2::QueryCarFloorAtZ(cx, cy, candZ, gt, sl, arr);
                    if (!ok && zi == 0) {
                        int gz = 0; uint8_t wgt = 0; Gta2::MapBlock* blk = nullptr;
                        if (Gta2::QueryWalkableTile(cx, cy, gz, wgt, blk, refZ)) {
                            candZ = gz + 1;
                            ok = Gta2::QueryCarFloorAtZ(cx, cy, candZ, gt, sl, arr);
                        }
                    }
                    if (!ok) continue;

                    int zPen = (isFootOnlyTarget && refZ > 2) ? (std::abs(candZ - 2) * 14) : (std::abs(candZ - refZ) * 8);
                    int score = dx * dx + dy * dy + zPen;
                    if (gt == 1) {
                        if (score < bestRoadScore) {
                            bestRoadScore = score;
                            bestRoadX = cx; bestRoadY = cy; bestRoadZ = candZ;
                            foundRoad = true;
                        }
                    } else if (gt == 3 || (gt == 2 && (r <= 2 || isMissionDriveWaypoint))) {
                        if (score < bestOtherScore) {
                            bestOtherScore = score;
                            bestOtherX = cx; bestOtherY = cy; bestOtherZ = candZ;
                            foundOther = true;
                        }
                    }
                }
            }
        }
        if (isMissionDriveWaypoint && (foundRoad || foundOther)) break;
        if (foundRoad && r >= 2) break;
    }

    // For mission vehicle waypoints, ALWAYS prefer proximity to the trigger zone over a distant road!
    if (isMissionDriveWaypoint && foundOther && (!foundRoad || bestOtherScore + 2 < bestRoadScore)) {
        outX = bestOtherX; outY = bestOtherY; outZ = bestOtherZ;
        outAdjusted = (outX != gx || outY != gy || outZ != refZ);
        return true;
    }
    if (foundRoad) {
        outX = bestRoadX; outY = bestRoadY; outZ = bestRoadZ;
        outAdjusted = (outX != gx || outY != gy || outZ != refZ);
        return true;
    }
    if (foundOther) {
        outX = bestOtherX; outY = bestOtherY; outZ = bestOtherZ;
        outAdjusted = (outX != gx || outY != gy || outZ != refZ);
        return true;
    }

    if (Gta2::QueryCarFloorAtZ(gx, gy, refZ, gt, sl, arr)) {
        outX = gx; outY = gy; outZ = refZ;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Fast Flat-Array 3D Vehicle Road-Graph A* Pathfinder (Profile-Aware!)
// ---------------------------------------------------------------------------
static bool PlanDrivePath3D(int sx, int sy, int startZ, int gx, int gy, int targetZ,
                            void* localCar, double startFwdX, double startFwdY) {
    DWORD t0 = GetTickCount();
    g_tempBlocks.Prune(t0);
    const DriveConfig& cfg = Cfg();

    if (startZ < 1) startZ = 1;
    if (startZ > 7) startZ = 7;

    int goalX = gx, goalY = gy, goalZ = targetZ;
    bool adjusted = false;
    if (!ResolveDriveGoal3D(gx, gy, targetZ, startZ, goalX, goalY, goalZ, adjusted)) {
        AccessLog::FormatA(AccessLog::Level::Warn, "AUTODRIVE",
            "No drivable tile near goal (%d,%d,%d)", gx, gy, targetZ);
        return false;
    }
    g_goalAdjusted = adjusted;
    g_resolvedGoalX = goalX;
    g_resolvedGoalY = goalY;
    g_resolvedGoalZ = goalZ;

    const int pad = 44;
    const int minX = std::max(2, std::min(sx, goalX) - pad);
    const int maxX = std::min(253, std::max(sx, goalX) + pad);
    const int minY = std::max(2, std::min(sy, goalY) - pad);
    const int maxY = std::min(253, std::max(sy, goalY) + pad);
    const int W = maxX - minX + 1;
    const int H = maxY - minY + 1;
    const int ZLEVELS = 7;
    const size_t totalStates = static_cast<size_t>(W) * static_cast<size_t>(H) * static_cast<size_t>(ZLEVELS);

    if (g_stampBuf.size() < totalStates) {
        g_gScoreBuf.resize(totalStates);
        g_cameFromBuf.resize(totalStates);
        g_dirBuf.resize(totalStates);
        g_gtBuf.resize(totalStates);
        g_slopeBuf.resize(totalStates);
        g_stampBuf.resize(totalStates, 0);
    }
    g_searchStamp++;
    if (g_searchStamp == 0) {
        std::fill(g_stampBuf.begin(), g_stampBuf.end(), 0);
        g_searchStamp = 1;
    }
    const uint32_t stamp = g_searchStamp;

    auto stateIdx = [&](int x, int y, int z) -> uint32_t {
        return static_cast<uint32_t>(((z - 1) * H + (y - minY)) * W + (x - minX));
    };

    void* ignoreCar = (g_target.kind == Scanner::TargetKind::Vehicle) ? g_target.entityPtr : nullptr;
    std::vector<uint32_t> carTiles;
    NavCommon::CollectCarOccupiedTiles(carTiles, ignoreCar, localCar, false);

    struct Node {
        float f;
        uint32_t idx;
        uint16_t x, y;
        uint8_t z;
        bool operator>(const Node& o) const { return f > o.f; }
    };

    auto heuristic = [goalX, goalY, goalZ](int x, int y, int z) -> float {
        float dx = static_cast<float>(std::abs(x - goalX));
        float dy = static_cast<float>(std::abs(y - goalY));
        float dz = static_cast<float>(std::abs(z - goalZ));
        return (dx + dy) * 1.05f + dz * 3.0f;
    };

    std::priority_queue<Node, std::vector<Node>, std::greater<Node>> open;

    uint32_t startIdx = stateIdx(sx, sy, startZ);
    g_stampBuf[startIdx] = stamp;
    g_gScoreBuf[startIdx] = 0.0f;
    g_cameFromBuf[startIdx] = startIdx;
    g_dirBuf[startIdx] = 4;
    g_gtBuf[startIdx] = 1;
    g_slopeBuf[startIdx] = 0;

    open.push({heuristic(sx, sy, startZ), startIdx, static_cast<uint16_t>(sx), static_cast<uint16_t>(sy), static_cast<uint8_t>(startZ)});

    uint32_t bestIdx = startIdx;
    int bestX = sx, bestY = sy, bestZ = startZ;
    float bestH = heuristic(sx, sy, startZ);

    static const int kOrtho[4][2] = { {0,-1}, {0,1}, {1,0}, {-1,0} };

    int expanded = 0;
    const int kMaxExpand = 24000;
    bool reached = false;
    bool hasStartHeading = (startFwdX * startFwdX + startFwdY * startFwdY) > 0.25;

    while (!open.empty() && expanded < kMaxExpand) {
        Node cur = open.top();
        open.pop();

        float curG = g_gScoreBuf[cur.idx];
        float curH = heuristic(cur.x, cur.y, cur.z);
        if (cur.f > curG + curH + 0.02f) continue;

        if (cur.x == goalX && cur.y == goalY && std::abs(static_cast<int>(cur.z) - goalZ) <= 1) {
            bestIdx = cur.idx;
            bestX = cur.x; bestY = cur.y; bestZ = cur.z;
            reached = true;
            break;
        }

        if (curH < bestH) {
            bestH = curH;
            bestIdx = cur.idx;
            bestX = cur.x; bestY = cur.y; bestZ = cur.z;
        }

        expanded++;
        uint8_t prevDir = g_dirBuf[cur.idx];
        bool isStartNode = (cur.idx == startIdx);

        for (int d = 0; d < 4; ++d) {
            int dx = kOrtho[d][0];
            int dy = kOrtho[d][1];
            int nx = static_cast<int>(cur.x) + dx;
            int ny = static_cast<int>(cur.y) + dy;
            if (nx < minX || nx > maxX || ny < minY || ny > maxY) continue;

            int nz = cur.z;
            uint8_t ngt = 0, nsl = 0, nArr = 0;
            if (!Gta2::CanDriveStep3D(cur.x, cur.y, cur.z, dx, dy, nz, ngt, nsl, nArr)) continue;
            if (nz < 1 || nz > 7) continue;

            bool isGoalTile = (nx == goalX && ny == goalY && std::abs(nz - goalZ) <= 1);
            if (!isGoalTile && g_tempBlocks.IsBlocked(nx, ny, nz, t0)) continue;

            bool nearMissionGoal = (std::abs(nx - goalX) + std::abs(ny - goalY) <= (g_runOverMode ? 14 : 4));
            float stepCost = (ngt == 1) ? cfg.roadCost
                                        : ((ngt == 3) ? (g_runOverMode ? 1.2f : cfg.fieldCost)
                                                      : (nearMissionGoal ? (g_runOverMode ? 1.35f : 1.6f) : cfg.sidewalkCost));

            if (ngt == 1) {
                uint8_t laneMask = static_cast<uint8_t>((nArr & 0x0F) | ((nArr >> 4) & 0x0F));
                if (laneMask != 0) {
                    uint8_t stepBit = Gta2::GetTrafficArrowBit(dx, dy);
                    uint8_t oppBit  = Gta2::GetTrafficArrowBit(-dx, -dy);
                    if ((laneMask & stepBit) != 0) {
                        // Flowing with traffic
                    } else if ((laneMask & oppBit) != 0) {
                        stepCost += cfg.wrongWayPenalty;
                    } else {
                        stepCost += cfg.laneChangePenalty;
                    }
                }
            }

            if (!isGoalTile) {
                int openSides = 0;
                bool hasAdjRoad = false;
                EvaluatePerpClearance(nx, ny, nz, dx, dy, openSides, hasAdjRoad);
                if (openSides == 0)      stepCost += cfg.narrowAlleyPenalty;
                else if (openSides == 1) stepCost += cfg.wallEdgePenalty;
                if (ngt == 1 && !hasAdjRoad) stepCost += cfg.singleLanePenalty;
            }

            if (prevDir < 4 && prevDir != static_cast<uint8_t>(d)) {
                stepCost += cfg.turnPenalty;
            }

            if (isStartNode && hasStartHeading) {
                double dot = dx * startFwdX + dy * startFwdY;
                if (dot < -0.5) {
                    stepCost += cfg.startupUTurnPenalty;
                }
            }

            if (nz != static_cast<int>(cur.z)) {
                stepCost += (ngt == 1) ? 0.35f : cfg.nonRoadRampPenalty;
            }

            if (!isGoalTile && HasCarOnTile(carTiles, nx, ny, nz)) {
                stepCost += cfg.trafficTilePenalty;
            }

            uint32_t nIdx = stateIdx(nx, ny, nz);
            float tentativeG = curG + stepCost;
            if (g_stampBuf[nIdx] != stamp || tentativeG < g_gScoreBuf[nIdx]) {
                g_stampBuf[nIdx] = stamp;
                g_gScoreBuf[nIdx] = tentativeG;
                g_cameFromBuf[nIdx] = cur.idx;
                g_dirBuf[nIdx] = static_cast<uint8_t>(d);
                g_gtBuf[nIdx] = ngt;
                g_slopeBuf[nIdx] = (nsl >= 1 && nsl <= 40) ? 1 : 0;
                open.push({tentativeG + heuristic(nx, ny, nz), nIdx,
                           static_cast<uint16_t>(nx), static_cast<uint16_t>(ny), static_cast<uint8_t>(nz)});
            }
        }
    }

    g_path.clear();
    uint32_t walkIdx = bestIdx;
    int guard = 0;
    while (walkIdx != startIdx && guard++ < 4096) {
        uint32_t rem = walkIdx;
        int wz = static_cast<int>(rem / static_cast<uint32_t>(W * H)) + 1;
        rem %= static_cast<uint32_t>(W * H);
        int wy = static_cast<int>(rem / static_cast<uint32_t>(W)) + minY;
        int wx = static_cast<int>(rem % static_cast<uint32_t>(W)) + minX;
        g_path.push_back({wx, wy, wz, g_gtBuf[walkIdx], g_slopeBuf[walkIdx] != 0});
        uint32_t parent = g_cameFromBuf[walkIdx];
        if (parent == walkIdx) break;
        walkIdx = parent;
    }
    std::reverse(g_path.begin(), g_path.end());

    g_pathIdx = 0;
    g_lastPlanTick = GetTickCount();
    g_lastPlanTargetX = g_target.x;
    g_lastPlanTargetY = g_target.y;
    g_lastPlanReached = reached;

    bool sealedOff = (!reached && expanded < kMaxExpand &&
                      std::abs(goalX - sx) <= pad - 2 && std::abs(goalY - sy) <= pad - 2);

    AccessLog::FormatA(AccessLog::Level::Info, "AUTODRIVE",
        "RoadA*3D [%s] in %lums: start=(%d,%d,%d) goal=(%d,%d,%d) adj=%d reached=%d sealed=%d expanded=%d tiles=%u",
        cfg.logName, GetTickCount() - t0, sx, sy, startZ, goalX, goalY, goalZ,
        adjusted ? 1 : 0, reached ? 1 : 0, sealedOff ? 1 : 0, expanded,
        static_cast<unsigned>(g_path.size()));

    if (sealedOff) {
        int bestDist2D = std::abs(bestX - goalX) + std::abs(bestY - goalY);
        if (bestDist2D > 4 || std::abs(bestZ - goalZ) > 1) {
            g_path.clear();
            return false;
        }
    }

    return !g_path.empty() || (std::abs(sx - goalX) <= 1 && std::abs(sy - goalY) <= 1 && std::abs(startZ - goalZ) <= 1);
}

static bool IsChordDrivable(double x0, double y0, double x1, double y1, int carZ) {
    double dx = x1 - x0;
    double dy = y1 - y0;
    double dist = std::sqrt(dx * dx + dy * dy);
    if (dist < 0.35) return true;
    int steps = static_cast<int>(dist * 2.6) + 1;
    int lastTx = static_cast<int>(std::floor(x0));
    int lastTy = static_cast<int>(std::floor(y0));
    int curZ = carZ;

    for (int i = 1; i <= steps; ++i) {
        double t = static_cast<double>(i) / static_cast<double>(steps);
        int tx = static_cast<int>(std::floor(x0 + dx * t));
        int ty = static_cast<int>(std::floor(y0 + dy * t));
        if (tx == lastTx && ty == lastTy) continue;

        int sdx = tx - lastTx;
        int sdy = ty - lastTy;
        int nz = curZ; uint8_t gt = 0, sl = 0, arr = 0;

        if (std::abs(sdx) + std::abs(sdy) == 1) {
            if (!Gta2::CanDriveStep3D(lastTx, lastTy, curZ, sdx, sdy, nz, gt, sl, arr)) return false;
            curZ = nz;
        } else if (std::abs(sdx) == 1 && std::abs(sdy) == 1) {
            int nzA = curZ, nzB = curZ, nzC = curZ;
            if (!Gta2::CanDriveStep3D(lastTx, lastTy, curZ, sdx, 0, nzA, gt, sl, arr)) return false;
            if (!Gta2::CanDriveStep3D(lastTx, lastTy, curZ, 0, sdy, nzB, gt, sl, arr)) return false;
            if (!Gta2::CanDriveStep3D(lastTx + sdx, lastTy, nzA, 0, sdy, nzC, gt, sl, arr)) return false;
            curZ = nzC;
        } else {
            if (!Gta2::QueryCarFloorAtZ(tx, ty, curZ, gt, sl, arr)) return false;
        }
        lastTx = tx;
        lastTy = ty;
    }
    return true;
}

static bool HasVehicleInLocalBox(void* localCar, void* ignoreCar, double cx, double cy, int carZ,
                                 double fwdX, double fwdY, double rightX, double rightY,
                                 double minAlong, double maxAlong, double minLat, double maxLat) {
    void* carMgr = Gta2::GetCarManager();
    if (!Gta2::IsPlausiblePtr(carMgr)) return false;
    void* car = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(carMgr) + 0x04);
    int guard = 0;
    while (Gta2::IsPlausiblePtr(car) && guard++ < 512) {
        if (car != localCar && car != ignoreCar) {
            int32_t ox = 0, oy = 0, oz = 0; int16_t orot = 0;
            if (Gta2::GetCarPosAndRot(car, ox, oy, oz, orot)) {
                if (std::abs((oz >> 14) - carZ) <= 1) {
                    double rx = ox * Gta2::FP_INV - cx;
                    double ry = oy * Gta2::FP_INV - cy;
                    double along = rx * fwdX + ry * fwdY;
                    double lat   = rx * rightX + ry * rightY;
                    if (along >= minAlong && along <= maxAlong && lat >= minLat && lat <= maxLat) {
                        return true;
                    }
                }
            }
        }
        car = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(car) + 0x4C);
    }
    return false;
}

static bool IsBehindClearForReverse(void* localCar, double cx, double cy, int carZ,
                                    double fwdX, double fwdY, double rightX, double rightY) {
    if (!IsChordDrivable(cx, cy, cx - fwdX * 1.9, cy - fwdY * 1.9, carZ)) return false;
    void* ignoreCar = (g_target.kind == Scanner::TargetKind::Vehicle) ? g_target.entityPtr : nullptr;
    if (HasVehicleInLocalBox(localCar, ignoreCar, cx, cy, carZ, fwdX, fwdY, rightX, rightY,
                             -2.7, -0.4, -1.35, 1.35)) {
        return false;
    }
    return true;
}

static void AnalyzeUpcomingCurve(size_t idx, double& outMaxTurnDeg, double& outDistToTurn) {
    outMaxTurnDeg = 0.0;
    outDistToTurn = 99.0;
    if (idx + 4 >= g_path.size()) return;

    // Chord-based curvature detector (k=3 tiles) so 1-tile lane changes on a 4-connected grid
    // NEVER report a fake 90-degree hairpin (1-tile shift = ~26 deg, real corner = 90 deg!).
    size_t maxLook = std::min(g_path.size() - 1, idx + 14);
    for (size_t i = idx; i + 6 <= maxLook; ++i) {
        double dx1 = static_cast<double>(g_path[i + 3].x - g_path[i].x);
        double dy1 = static_cast<double>(g_path[i + 3].y - g_path[i].y);
        double dx2 = static_cast<double>(g_path[i + 6].x - g_path[i + 3].x);
        double dy2 = static_cast<double>(g_path[i + 6].y - g_path[i + 3].y);
        if ((dx1 * dx1 + dy1 * dy1) < 1.0 || (dx2 * dx2 + dy2 * dy2) < 1.0) continue;
        double a1 = std::atan2(dx1, -dy1) * RAD2DEG;
        double a2 = std::atan2(dx2, -dy2) * RAD2DEG;
        double turn = std::fabs(WrapDeg180(a2 - a1));
        double dApex = static_cast<double>(i + 3 - idx);
        if (turn > outMaxTurnDeg || (std::fabs(turn - outMaxTurnDeg) < 8.0 && dApex < outDistToTurn)) {
            outMaxTurnDeg = turn;
            outDistToTurn = dApex;
        }
    }

    // Immediate near-range corner check (2 tiles ahead) verified against sustained exit chord
    if (idx + 4 < g_path.size()) {
        size_t exitEnd = std::min(g_path.size() - 1, idx + 6);
        double dx1 = static_cast<double>(g_path[idx + 2].x - g_path[idx].x);
        double dy1 = static_cast<double>(g_path[idx + 2].y - g_path[idx].y);
        double dx2 = static_cast<double>(g_path[exitEnd].x - g_path[idx + 2].x);
        double dy2 = static_cast<double>(g_path[exitEnd].y - g_path[idx + 2].y);
        if ((dx1 * dx1 + dy1 * dy1) >= 1.0 && (dx2 * dx2 + dy2 * dy2) >= 1.0) {
            double a1 = std::atan2(dx1, -dy1) * RAD2DEG;
            double a2 = std::atan2(dx2, -dy2) * RAD2DEG;
            double turn = std::fabs(WrapDeg180(a2 - a1));
            if (turn > outMaxTurnDeg) {
                outMaxTurnDeg = turn;
                outDistToTurn = 2.0;
            }
        }
    }
}

struct ReactiveAdjust {
    double steerBiasDeg = 0.0;
    double speedCap = 99.0;
    bool waitingForTraffic = false;
};

static ReactiveAdjust ComputeReactiveAvoidance(void* localCar, void* localPed, double cx, double cy, int carZ,
                                               double carCompass,
                                               double fwdX, double fwdY, double rightX, double rightY,
                                               double vFwd) {
    ReactiveAdjust adj;
    const DriveConfig& cfg = Cfg();
    void* ignoreCar = (g_target.kind == Scanner::TargetKind::Vehicle) ? g_target.entityPtr : nullptr;

    // 1. Dynamic vehicle scanner (forward lane + optional perpendicular cross-traffic)
    void* carMgr = Gta2::GetCarManager();
    if (Gta2::IsPlausiblePtr(carMgr)) {
        void* car = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(carMgr) + 0x04);
        int guard = 0;
        double closestAlong = 99.0;
        double closestLat = 0.0;
        bool threatFound = false;
        bool crossTrafficNear = false;

        double lookRange = ClampD(cfg.trafficLookBase + std::max(0.0, vFwd) * cfg.trafficLookGain,
                                  cfg.trafficLookBase, cfg.trafficLookMax);

        while (Gta2::IsPlausiblePtr(car) && guard++ < 512) {
            if (car != localCar && car != ignoreCar) {
                int32_t ox = 0, oy = 0, oz = 0; int16_t orot = 0;
                if (Gta2::GetCarPosAndRot(car, ox, oy, oz, orot)) {
                    if (std::abs((oz >> 14) - carZ) <= 1) {
                        double rx = ox * Gta2::FP_INV - cx;
                        double ry = oy * Gta2::FP_INV - cy;
                        double along = rx * fwdX + ry * fwdY;
                        double lat   = rx * rightX + ry * rightY;
                        if (along > 0.55 && along < lookRange && std::fabs(lat) < 1.38) {
                            if (along < closestAlong) {
                                closestAlong = along;
                                closestLat = lat;
                                threatFound = true;
                            }
                        } else if (cfg.checkCrossTraffic && along > 1.6 && along < 5.0 &&
                                   std::fabs(lat) >= 1.45 && std::fabs(lat) < 3.2) {
                            void* otherDriver = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(car) + 0x54);
                            if (Gta2::IsPlausiblePtr(otherDriver)) {
                                double otherComp = SpriteRotToCompass(orot);
                                double relAngle = std::fabs(WrapDeg180(otherComp - carCompass));
                                if (relAngle >= 55.0 && relAngle <= 125.0) {
                                    crossTrafficNear = true;
                                }
                            }
                        }
                    }
                }
            }
            car = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(car) + 0x4C);
        }

        if (crossTrafficNear) {
            adj.speedCap = std::min(adj.speedCap, cfg.crossTrafficSpeedCap);
        }

        if (threatFound) {
            // Verify BOTH map drivability AND absence of another vehicle in the overtake lane!
            bool leftOpen = IsChordDrivable(cx, cy, cx + fwdX * 1.5 - rightX * 1.55, cy + fwdY * 1.5 - rightY * 1.55, carZ) &&
                            !HasVehicleInLocalBox(localCar, ignoreCar, cx, cy, carZ, fwdX, fwdY, rightX, rightY,
                                                  -0.3, closestAlong + 1.2, -2.9, -1.15);
            bool rightOpen = IsChordDrivable(cx, cy, cx + fwdX * 1.5 + rightX * 1.55, cy + fwdY * 1.5 + rightY * 1.55, carZ) &&
                             !HasVehicleInLocalBox(localCar, ignoreCar, cx, cy, carZ, fwdX, fwdY, rightX, rightY,
                                                   -0.3, closestAlong + 1.2, 1.15, 2.9);

            double urgency = ClampD((lookRange - closestAlong) / lookRange, 0.25, 1.0);
            bool applyPassCap = (g_profile != Profile::Fast) || (closestAlong < 4.2);
            double passCap = ClampD((closestAlong - 0.5) * ((g_profile == Profile::Fast) ? 2.4 : 0.95),
                                    cfg.overtakeMinSpeed, cfg.overtakeMaxSpeed);

            if (leftOpen && rightOpen) {
                double dir = (closestLat >= 0.0) ? -1.0 : +1.0;
                adj.steerBiasDeg += dir * (17.0 + 23.0 * urgency);
                if (applyPassCap) adj.speedCap = std::min(adj.speedCap, passCap);
            } else if (leftOpen) {
                adj.steerBiasDeg -= (19.0 + 24.0 * urgency);
                if (applyPassCap) adj.speedCap = std::min(adj.speedCap, passCap);
            } else if (rightOpen) {
                adj.steerBiasDeg += (19.0 + 24.0 * urgency);
                if (applyPassCap) adj.speedCap = std::min(adj.speedCap, passCap);
            } else {
                double safeSpd = std::max(0.0, (closestAlong - cfg.followGapDist) * 1.05);
                adj.speedCap = std::min(adj.speedCap, safeSpd);
                if (closestAlong < (cfg.followGapDist + 0.8) && std::fabs(closestLat) < 1.15) {
                    adj.waitingForTraffic = true;
                }
            }
        }
    }

    // 2. Pedestrian safety cone (Normal profile only — disabled during Run-Over mode!)
    if (cfg.avoidPedestrians && !g_runOverMode) {
        void* pedMgr = Gta2::GetPedManager();
        if (Gta2::IsPlausiblePtr(pedMgr)) {
            void* ped = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(pedMgr) + 0x04);
            int guard = 0;
            double closestPedAlong = 99.0;
            double closestPedLat = 0.0;
            while (Gta2::IsPlausiblePtr(ped) && guard++ < 256) {
                if (ped != localPed && Gta2::GetPedHealth(ped) > 0 && Gta2::GetPedCar(ped) == nullptr) {
                    int32_t px = 0, py = 0, pz = 0;
                    Gta2::GetPedPos(ped, px, py, pz);
                    if (std::abs((pz >> 14) - carZ) <= 1) {
                        double rx = px * Gta2::FP_INV - cx;
                        double ry = py * Gta2::FP_INV - cy;
                        double along = rx * fwdX + ry * fwdY;
                        double lat   = rx * rightX + ry * rightY;
                        if (along > 0.6 && along < 4.5 && std::fabs(lat) < 0.95 && along < closestPedAlong) {
                            closestPedAlong = along;
                            closestPedLat = lat;
                        }
                    }
                }
                ped = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(ped) + 0x160);
            }
            if (closestPedAlong < 4.5) {
                double dir = (closestPedLat >= 0.0) ? -1.0 : +1.0;
                adj.steerBiasDeg += dir * 10.0;
                adj.speedCap = std::min(adj.speedCap, ClampD(closestPedAlong * 0.85, 1.8, 4.2));
            }
        }
    }

    // 3. 4-Ray Wall-Margin Whiskers + Straight-Ahead Center Check!
    // Crucial bridge fix: on narrow elevated overpasses with railings on BOTH sides (inL && inR),
    // ONLY slow down if straight-ahead (0 deg) is ALSO blocked — never choke speed on straight bridges!
    double wFar  = ClampD(1.30 + std::max(0.0, vFwd) * 0.10, 1.30, 1.95);
    double wNear = ClampD(0.95 + std::max(0.0, vFwd) * 0.03, 0.95, 1.15);

    auto rayBlocked = [&](double cosA, double sinA, double dist) -> bool {
        double tx = cx + (fwdX * cosA + rightX * sinA) * dist;
        double ty = cy + (fwdY * cosA + rightY * sinA) * dist;
        return !IsChordDrivable(cx, cy, tx, ty, carZ);
    };

    bool inL  = rayBlocked(0.970, -0.242, wFar);  // -14 deg
    bool inR  = rayBlocked(0.970,  0.242, wFar);  // +14 deg
    bool outL = rayBlocked(0.809, -0.588, wNear); // -36 deg
    bool outR = rayBlocked(0.809,  0.588, wNear); // +36 deg

    double inBias = (vFwd > 4.5) ? 10.5 : 14.0;
    if (inL && !inR)        adj.steerBiasDeg += inBias;
    else if (inR && !inL)   adj.steerBiasDeg -= inBias;
    if (outL && !outR)      adj.steerBiasDeg += 7.0;
    else if (outR && !outL) adj.steerBiasDeg -= 7.0;

    if (inL && inR && vFwd > 3.0) {
        bool centerBlocked = rayBlocked(1.0, 0.0, 1.95);
        if (centerBlocked) {
            adj.speedCap = std::min(adj.speedCap, 2.8);
        }
    }

    adj.steerBiasDeg = ClampD(adj.steerBiasDeg, -42.0, 42.0);
    return adj;
}

static bool StartOrRetarget(const Scanner::SceneTarget& target, bool isRetarget, bool startRunOver = false, void* runOverPed = nullptr) {
    void* ped = Gta2::GetLocalPed();
    void* car = ped ? Gta2::GetPedCar(ped) : nullptr;
    if (!ped || !car) {
        if (isRetarget) Stop(nullptr);
        return false;
    }

    if (Gta2::IsCarBurningOrWrecked(car)) {
        if (isRetarget) Stop(nullptr);
        else Say(I18n::Pick(L"\u00A1Coche ardiendo, sal!", L"Car on fire, get out!"));
        return false;
    }

    int32_t cx = 0, cy = 0, cz = 0; int16_t crot = 0;
    if (!Gta2::GetCarPosAndRot(car, cx, cy, cz, crot)) {
        Gta2::GetPedPos(ped, cx, cy, cz);
    }

    g_target = target;
    g_carShopExiting = false;
    g_carShopReverseExit = false;
    if (startRunOver) {
        g_runOverMode = true;
        g_runOverPedPtr = runOverPed;
    } else if (isRetarget && g_runOverMode) {
        g_runOverPedPtr = ResolveCrushablePed(g_target);
        if (!g_runOverPedPtr) g_runOverMode = false;
    } else if (!isRetarget) {
        g_runOverMode = false;
        g_runOverPedPtr = nullptr;
    }

    double cxd = cx * Gta2::FP_INV;
    double cyd = cy * Gta2::FP_INV;

    if (g_target.areaPlaceId >= 0) {
        if (Scanner::IsPointInsideTargetArea(g_target, cxd, cyd, 0.0)) {
            const wchar_t* hereMsg = I18n::Pick(L"Ya est\u00E1s ah\u00ED", L"Already there");
            if (isRetarget) Stop(hereMsg);
            else Say(hereMsg, true);
            return isRetarget;
        }
        Scanner::ResolveNearestPointInArea(g_target.areaPlaceId, cx >> 14, cy >> 14, true,
                                           g_target.x, g_target.y, g_target.z);
    }

    double dx = g_target.x * Gta2::FP_INV - cxd;
    double dy = g_target.y * Gta2::FP_INV - cyd;
    double dist = std::sqrt(dx * dx + dy * dy);
    int dzFloors = (g_target.z > 0) ? std::abs((g_target.z >> 14) - (cz >> 14)) : 0;

    bool isMissionWp = (g_target.kind == Scanner::TargetKind::Arrow && g_target.isMissionArrow);
    bool isCarShopTarget = (g_target.kind == Scanner::TargetKind::Building && g_target.modelId == 130);
    double minArrive = isCarShopTarget ? 0.65 : (isMissionWp ? 1.35 : std::max(g_target.arriveRadius, 1.8));
    if (!g_runOverMode && g_profile != Profile::Follow && dist <= minArrive && dzFloors <= 1) {
        const wchar_t* hereMsg = I18n::Pick(L"Ya est\u00E1s ah\u00ED", L"Already there");
        if (isRetarget) Stop(hereMsg);
        else Say(hereMsg, true);
        return isRetarget;
    }

    DWORD now = GetTickCount();
    g_tempBlocks.Clear();
    g_profileDirty = false;
    g_stuckRetries = 0;
    g_totalStucksWithoutProgress = 0;
    g_bestDistSeen = dist;
    g_hasLastStuck = false;
    g_recoverMode = RecoverMode::None;
    g_recoverUntilTick = 0;
    g_brakingToStop = false;
    g_progressAnchorX = cxd;
    g_progressAnchorY = cyd;
    g_drivingMsAccum = 0;
    g_stuckGraceUntilTick = now + 900;
    g_hasPrevTargetKin = false;
    g_targetVx = 0.0;
    g_targetVy = 0.0;
    g_targetSpeed = 0.0;
    g_targetStoppedSinceTick = now;

    if (!isRetarget) {
        g_lastThreePointTick = 0;
        g_hasPrevKin = false;
        g_vx = 0.0; g_vy = 0.0; g_omegaDegSec = 0.0;
        g_steerPulseCounter = 0;
        g_lastTick = now;
        g_sessionStartTick = now;
        g_sessionDistAccum = 0.0;
        g_sessionMaxSpeed = 0.0;
        g_sessionTotalStucks = 0;
    }

    double startCompass = SpriteRotToCompass(crot);
    double startFwdX = std::sin(startCompass * DEG2RAD);
    double startFwdY = -std::cos(startCompass * DEG2RAD);

    int targetZ = (g_target.z > 0) ? (g_target.z >> 14) : (cz >> 14);
    bool ok = PlanDrivePath3D(cx >> 14, cy >> 14, cz >> 14, g_target.x >> 14, g_target.y >> 14, targetZ,
                              car, startFwdX, startFwdY);
    if (!ok) {
        g_runOverMode = false;
        g_runOverPedPtr = nullptr;
        const wchar_t* unreach = I18n::Pick(L"Inaccesible", L"Unreachable");
        if (isRetarget) Stop(unreach);
        else Say(unreach, true);
        return false;
    }

    g_active = true;
    AccessLog::SetBreadcrumb("autodrive", g_runOverMode ? "runover" : Cfg().logName);

    if (isRetarget) {
        AccessLog::FormatA(AccessLog::Level::Info, "AUTODRIVE",
            "Retargeted live -> pos=(%.2f,%.2f,%.2f) dist=%.2f runOver=%d",
            g_target.x * Gta2::FP_INV, g_target.y * Gta2::FP_INV, g_target.z * Gta2::FP_INV,
            dist, g_runOverMode ? 1 : 0);
    } else if (g_runOverMode) {
        std::wstring msg = I18n::Pick(L"Atropellar ", L"Run over ");
        msg += g_target.name;
        Say(msg.c_str(), true);
    } else {
        std::wstring msg = I18n::Pick(L"Hacia ", L"Driving to ");
        msg += g_target.name;
        Say(msg.c_str(), true);
    }
    return true;
}

void Toggle() {
    if (g_active) {
        Stop(I18n::Pick(L"Detenido", L"Stopped"));
        return;
    }
    Scanner::SceneTarget target;
    if (!Scanner::GetSelectedTarget(target)) {
        Say(I18n::Pick(L"Sin objetivo", L"No target"));
        return;
    }
    StartOrRetarget(target, false);
}

void ToggleRunOver() {
    void* ped = Gta2::GetLocalPed();
    void* car = ped ? Gta2::GetPedCar(ped) : nullptr;
    if (!ped || !car) return;

    if (g_active && g_runOverMode) {
        g_runOverMode = false;
        g_runOverPedPtr = nullptr;
        g_profileDirty = true;
        AccessLog::SetBreadcrumb("autodrive", Cfg().logName);
        AccessLog::WriteA(AccessLog::Level::Info, "AUTODRIVE", "Run-Over mode disabled by user.");
        Say(I18n::Pick(L"Atropello desactivado", L"Run over off"), true);
        return;
    }

    if (g_active) {
        void* crushPed = ResolveCrushablePed(g_target);
        if (!crushPed) {
            Say(I18n::Pick(L"No se puede atropellar", L"Cannot run over target"), true);
            return;
        }
        g_runOverMode = true;
        g_runOverPedPtr = crushPed;
        g_brakingToStop = false;
        g_profileDirty = true;
        AccessLog::SetBreadcrumb("autodrive", "runover");
        AccessLog::FormatA(AccessLog::Level::Info, "AUTODRIVE",
            "Run-Over mode ENABLED live on ped=%p", crushPed);
        Say(I18n::Pick(L"Atropellar", L"Run over"), true);
        return;
    }

    Scanner::SceneTarget target;
    if (!Scanner::GetSelectedTarget(target)) {
        Say(I18n::Pick(L"Sin objetivo", L"No target"), true);
        return;
    }
    void* crushPed = ResolveCrushablePed(target);
    if (!crushPed) {
        Say(I18n::Pick(L"No se puede atropellar", L"Cannot run over target"), true);
        return;
    }
    StartOrRetarget(target, false, true, crushPed);
}

bool Retarget(const Scanner::SceneTarget& newTarget) {
    if (!g_active) return false;
    return StartOrRetarget(newTarget, true);
}

uint32_t ProcessControls(void* localPlayer, uint32_t userControlBits) {
    if (!g_active) return userControlBits;
    const DriveConfig& cfg = Cfg();

    // 1. Instant manual takeover on ANY arrow/steering/handbrake key
    constexpr uint32_t DRIVE_KEYS = Gta2::CTRL_UP | Gta2::CTRL_DOWN | Gta2::CTRL_LEFT | Gta2::CTRL_RIGHT | Gta2::CTRL_HANDBRAKE;
    bool arrowDown = ((GetAsyncKeyState(VK_UP) & 0x8000) != 0) ||
                     ((GetAsyncKeyState(VK_DOWN) & 0x8000) != 0) ||
                     ((GetAsyncKeyState(VK_LEFT) & 0x8000) != 0) ||
                     ((GetAsyncKeyState(VK_RIGHT) & 0x8000) != 0);
    if ((userControlBits & DRIVE_KEYS) != 0 || arrowDown) {
        AccessLog::FormatA(AccessLog::Level::Info, "AUTODRIVE",
            "Cancelled by manual driving input (bits=0x%X arrows=%d)", userControlBits, arrowDown ? 1 : 0);
        Stop(I18n::Pick(L"Detenido", L"Stopped"));
        return userControlBits;
    }

    void* ped = localPlayer ? Gta2::Fn_PlayerGetPed(localPlayer) : nullptr;
    if (!Gta2::IsPlausiblePtr(ped) || Gta2::GetPedHealth(ped) <= 0) {
        Stop(nullptr);
        return userControlBits;
    }

    void* car = Gta2::GetPedCar(ped);
    if (!car || Gta2::IsCarBurningOrWrecked(car)) {
        Stop(nullptr);
        return userControlBits;
    }

    // 2. Check Run-Over kill/state & refresh live target position
    if (g_runOverMode && Gta2::IsPlausiblePtr(g_runOverPedPtr)) {
        if (Gta2::GetPedHealth(g_runOverPedPtr) <= 0) {
            AccessLog::FormatA(AccessLog::Level::Info, "AUTODRIVE",
                "Run-Over SUCCESS! Target ped=%p eliminated.", g_runOverPedPtr);
            Stop(I18n::Pick(L"Objetivo atropellado", L"Target run over"));
            return userControlBits;
        }
        if (Gta2::GetPedCar(g_runOverPedPtr) != nullptr) {
            g_runOverMode = false;
            g_runOverPedPtr = nullptr;
            AccessLog::SetBreadcrumb("autodrive", cfg.logName);
            Say(I18n::Pick(L"Objetivo en veh\u00EDculo", L"Target in vehicle"), true);
        }
    }

    if (!Scanner::RefreshTargetPosition(g_target)) {
        int32_t sx = 0, sy = 0, sz = 0; int16_t srot = 0;
        if (!Gta2::GetCarPosAndRot(car, sx, sy, sz, srot)) {
            Gta2::GetPedPos(ped, sx, sy, sz);
        }
        double sdx = (g_target.x - sx) * Gta2::FP_INV;
        double sdy = (g_target.y - sy) * Gta2::FP_INV;
        double sdist = std::sqrt(sdx * sdx + sdy * sdy);

        if (g_runOverMode) {
            if ((Gta2::IsPlausiblePtr(g_runOverPedPtr) && Gta2::GetPedHealth(g_runOverPedPtr) <= 0) || sdist <= 7.5) {
                AccessLog::FormatA(AccessLog::Level::Info, "AUTODRIVE",
                    "Run-Over target eliminated/vanished nearby (dist=%.2f)!", sdist);
                Stop(I18n::Pick(L"Objetivo atropellado", L"Target run over"));
            } else {
                Stop(I18n::Pick(L"Objetivo desaparecido", L"Target lost"));
            }
        } else if (g_target.kind == Scanner::TargetKind::Pickup) {
            Stop(I18n::Pick(L"Recogido", L"Picked up"));
        } else if (g_target.kind == Scanner::TargetKind::Phone) {
            Stop((sdist <= 4.0) ? nullptr : I18n::Pick(L"Objetivo desaparecido", L"Target lost"));
        } else if (g_target.kind == Scanner::TargetKind::Arrow) {
            if (!g_target.isMissionArrow) {
                Stop(Gta2::IsOnMission() ? nullptr : I18n::Pick(L"Llegaste", L"Arrived"));
            } else if (sdist <= 7.5 || !Gta2::IsOnMission()) {
                // Reached delivery/crusher/mission trigger or mission ended -> stop silently so mission briefing speaks cleanly!
                Stop(nullptr);
            } else {
                Stop(I18n::Pick(L"Objetivo desaparecido", L"Target lost"));
            }
        } else {
            Stop(I18n::Pick(L"Objetivo desaparecido", L"Target lost"));
        }
        return userControlBits;
    }

    // 3. Read exact car pose & update real-time kinematics
    int32_t cx = 0, cy = 0, cz = 0;
    int16_t curRot = 0;
    if (!Gta2::GetCarPosAndRot(car, cx, cy, cz, curRot)) {
        Stop(I18n::Pick(L"Detenido", L"Stopped"));
        return userControlBits;
    }

    DWORD now = GetTickCount();
    double cxd = cx * Gta2::FP_INV;
    double cyd = cy * Gta2::FP_INV;
    int carZ = cz >> 14;

    double carCompass = SpriteRotToCompass(curRot);
    double rad = carCompass * DEG2RAD;
    double fwdX = std::sin(rad);
    double fwdY = -std::cos(rad);
    double rightX = std::cos(rad);
    double rightY = std::sin(rad);

    double dt = 0.033;
    if (g_hasPrevKin) {
        DWORD dms = (now >= g_lastTick) ? (now - g_lastTick) : 33;
        dt = ClampD(dms * 0.001, 0.015, 0.15);
        double stepDist = std::sqrt((cxd - g_prevX) * (cxd - g_prevX) + (cyd - g_prevY) * (cyd - g_prevY));
        if (stepDist < 4.0) g_sessionDistAccum += stepDist;
        double instVx = (cxd - g_prevX) / dt;
        double instVy = (cyd - g_prevY) / dt;
        double instOmega = WrapDeg180(carCompass - g_prevCompass) / dt;
        if (std::fabs(instVx) < 35.0 && std::fabs(instVy) < 35.0) {
            g_vx = g_vx * 0.55 + instVx * 0.45;
            g_vy = g_vy * 0.55 + instVy * 0.45;
        }
        if (std::fabs(instOmega) < 720.0) {
            g_omegaDegSec = g_omegaDegSec * 0.60 + instOmega * 0.40;
        }
    }
    g_prevX = cxd;
    g_prevY = cyd;
    g_prevCompass = carCompass;
    g_lastTick = now;
    g_hasPrevKin = true;

    double vFwd = g_vx * fwdX + g_vy * fwdY;
    double speed = std::sqrt(g_vx * g_vx + g_vy * g_vy);
    if (speed > g_sessionMaxSpeed && speed < 30.0) g_sessionMaxSpeed = speed;

    double txd = g_target.x * Gta2::FP_INV;
    double tyd = g_target.y * Gta2::FP_INV;
    double rxd = g_resolvedGoalX + 0.5;
    double ryd = g_resolvedGoalY + 0.5;

    // Track real-time target velocity (distinguishes moving vehicles/traitors & enables Run-Over lead)
    if (g_hasPrevTargetKin) {
        double itvx = (txd - g_prevTargetX) / dt;
        double itvy = (tyd - g_prevTargetY) / dt;
        double instTgtSpd = std::sqrt(itvx * itvx + itvy * itvy);
        if (instTgtSpd < 35.0) {
            g_targetVx = g_targetVx * 0.65 + itvx * 0.35;
            g_targetVy = g_targetVy * 0.65 + itvy * 0.35;
            g_targetSpeed = g_targetSpeed * 0.70 + instTgtSpd * 0.30;
        }
    } else {
        g_targetVx = 0.0;
        g_targetVy = 0.0;
        g_targetSpeed = 0.0;
        g_targetStoppedSinceTick = now;
    }
    g_prevTargetX = txd;
    g_prevTargetY = tyd;
    g_hasPrevTargetKin = true;
    if (g_targetSpeed > 0.45) {
        g_targetStoppedSinceTick = now;
    }

    double distToTrueGoal = std::sqrt((txd - cxd) * (txd - cxd) + (tyd - cyd) * (tyd - cyd));
    double distToDriveGoal = g_goalAdjusted
        ? std::sqrt((rxd - cxd) * (rxd - cxd) + (ryd - cyd) * (ryd - cyd))
        : distToTrueGoal;
    int dzFloors = (g_target.z > 0) ? std::abs((g_target.z >> 14) - carZ) : 0;

    if (distToDriveGoal < g_bestDistSeen - 0.8) {
        if (distToDriveGoal < g_bestDistSeen - 2.0) {
            // Only clear escalating stuck retries once the car genuinely advances toward the goal!
            g_stuckRetries = 0;
            g_hasLastStuck = false;
        }
        g_bestDistSeen = distToDriveGoal;
        g_totalStucksWithoutProgress = 0;
    }

    // 4. Arrival check + Car Shop drive-through exit + crisp handbrake stop
    bool isMissionDriveWaypoint = (g_target.kind == Scanner::TargetKind::Arrow && g_target.isMissionArrow);
    bool isCarShop = (g_target.kind == Scanner::TargetKind::Building && g_target.modelId == 130);
    double arriveRadius = isCarShop
        ? 0.90
        : (g_goalAdjusted
               ? 1.95
               : (isMissionDriveWaypoint
                      ? 1.40
                      : std::max(g_target.arriveRadius + 0.65,
                                 (g_target.kind == Scanner::TargetKind::Vehicle) ? 2.4 : 1.75)));

    if (g_brakingToStop) {
        if (speed <= 0.90 || (now - g_brakeStartTick) >= 750) {
            AccessLog::FormatA(AccessLog::Level::Info, "AUTODRIVE",
                "Arrived & stopped cleanly (distTrue=%.2f distDrive=%.2f speed=%.2f adj=%d)",
                distToTrueGoal, distToDriveGoal, speed, g_goalAdjusted ? 1 : 0);
            Stop((g_profile == Profile::Follow)
                     ? I18n::Pick(L"Objetivo detenido", L"Target stopped")
                     : I18n::Pick(L"Llegaste", L"Arrived"));
            return userControlBits;
        }
        return userControlBits | Gta2::CTRL_HANDBRAKE;
    }

    // 4a. Active Car Shop drive-through exit phase: roll clear of the 1-tile-wide tunnel walls so car doors open!
    if (g_carShopExiting) {
        double exDx = g_carShopExitX - cxd;
        double exDy = g_carShopExitY - cyd;
        double distToExit = std::sqrt(exDx * exDx + exDy * exDy);
        if (distToTrueGoal >= 2.35 || distToExit <= 0.65 || (now - g_carShopExitStartTick) >= 4200) {
            AccessLog::FormatA(AccessLog::Level::Info, "AUTODRIVE",
                "Car Shop exit clear (distShop=%.2f distExit=%.2f rev=%d) -> braking on open ground",
                distToTrueGoal, distToExit, g_carShopReverseExit ? 1 : 0);
            g_carShopExiting = false;
            g_brakingToStop = true;
            g_brakeStartTick = now;
            return userControlBits | Gta2::CTRL_HANDBRAKE;
        }
        double exCompass = NormalizeDeg360(std::atan2(exDx, -exDy) * RAD2DEG);
        uint32_t exitBits = 0;
        if (g_carShopReverseExit) {
            double rearCompass = NormalizeDeg360(carCompass + 180.0);
            double rErr = WrapDeg180(exCompass - rearCompass);
            exitBits |= Gta2::CTRL_DOWN;
            if (rErr > 8.0)       exitBits |= Gta2::CTRL_LEFT;
            else if (rErr < -8.0) exitBits |= Gta2::CTRL_RIGHT;
        } else {
            double fErr = WrapDeg180(exCompass - carCompass);
            if (vFwd < 2.8) exitBits |= Gta2::CTRL_UP;
            if (fErr > 8.0)       exitBits |= Gta2::CTRL_RIGHT;
            else if (fErr < -8.0) exitBits |= Gta2::CTRL_LEFT;
        }
        return userControlBits | exitBits;
    }

    bool allowArriveStop = true;
    if (g_runOverMode) {
        // Run-Over mode: NEVER stop in front of the pedestrian — drive straight through them!
        allowArriveStop = false;
    } else if (g_profile == Profile::Follow) {
        // In Follow profile: ONLY stop if target has stayed stationary for >= 3.5s while we are close!
        bool targetStoppedLong = (g_targetSpeed <= 0.45 && (now - g_targetStoppedSinceTick) >= 3500);
        if (targetStoppedLong && distToTrueGoal <= 7.0 && dzFloors <= 1) {
            if (speed <= 1.2) {
                AccessLog::FormatA(AccessLog::Level::Info, "AUTODRIVE",
                    "Follow target stopped (distTrue=%.2f speed=%.2f)", distToTrueGoal, speed);
                Stop(I18n::Pick(L"Objetivo detenido", L"Target stopped"));
                return userControlBits;
            }
            g_brakingToStop = true;
            g_brakeStartTick = now;
            return userControlBits | Gta2::CTRL_HANDBRAKE;
        }
        allowArriveStop = false;
    } else if (g_profile == Profile::Fast && g_targetSpeed > 1.0) {
        // In Fast pursuit: keep chasing a fleeing vehicle instead of stopping mid-chase!
        allowArriveStop = false;
    }

    bool isNeighborhood = (g_target.kind == Scanner::TargetKind::Neighborhood);
    bool enteredArea = (g_target.areaPlaceId >= 0) &&
                       Scanner::IsPointInsideTargetArea(
                           g_target, cxd, cyd,
                           isNeighborhood ? 0.75 : 0.0);
    bool radiusArrived = !isNeighborhood &&
                         (isCarShop
                              ? (distToTrueGoal <= arriveRadius && dzFloors <= 1)
                              : ((distToDriveGoal <= arriveRadius && (g_goalAdjusted ? (std::abs(g_resolvedGoalZ - carZ) <= 1) : (dzFloors <= 1))) ||
                                 (distToTrueGoal <= std::max(g_target.arriveRadius + 0.4, 1.55) && dzFloors <= 1)));
    if (allowArriveStop && (enteredArea || radiusArrived)) {
        if (isCarShop) {
            // We just drove INTO the 1-tile-wide Car Shop bay! Pick the clear exit 2.6 tiles out
            // along the tunnel axis so the car rolls completely clear of the side walls!
            int stx = g_target.x >> 14;
            int sty = g_target.y >> 14;
            int adx = 0, ady = 0;
            if (std::fabs(fwdX) >= std::fabs(fwdY)) adx = (fwdX >= 0.0) ? 1 : -1;
            else                                    ady = (fwdY >= 0.0) ? 1 : -1;

            auto canDriveTwoSteps = [&](int dxStep, int dyStep) -> bool {
                int z1 = carZ, z2 = carZ;
                uint8_t gt = 0, sl = 0, arr = 0;
                if (!Gta2::CanDriveStep3D(stx, sty, carZ, dxStep, dyStep, z1, gt, sl, arr)) return false;
                if (!Gta2::CanDriveStep3D(stx + dxStep, sty + dyStep, z1, dxStep, dyStep, z2, gt, sl, arr)) return false;
                return true;
            };

            if (canDriveTwoSteps(adx, ady)) {
                g_carShopExiting = true;
                g_carShopReverseExit = false;
                g_carShopExitX = static_cast<double>(stx) + 0.5 + static_cast<double>(adx) * 2.7;
                g_carShopExitY = static_cast<double>(sty) + 0.5 + static_cast<double>(ady) * 2.7;
                g_carShopExitStartTick = now;
                AccessLog::FormatA(AccessLog::Level::Info, "AUTODRIVE",
                    "Car Shop triggered at (%.2f,%.2f) -> rolling forward out to (%.1f,%.1f)",
                    cxd, cyd, g_carShopExitX, g_carShopExitY);
                return userControlBits | Gta2::CTRL_UP;
            }
            if (canDriveTwoSteps(-adx, -ady)) {
                g_carShopExiting = true;
                g_carShopReverseExit = true;
                g_carShopExitX = static_cast<double>(stx) + 0.5 - static_cast<double>(adx) * 2.7;
                g_carShopExitY = static_cast<double>(sty) + 0.5 - static_cast<double>(ady) * 2.7;
                g_carShopExitStartTick = now;
                AccessLog::FormatA(AccessLog::Level::Info, "AUTODRIVE",
                    "Car Shop triggered at (%.2f,%.2f) -> reversing out to (%.1f,%.1f)",
                    cxd, cyd, g_carShopExitX, g_carShopExitY);
                return userControlBits | Gta2::CTRL_DOWN;
            }
        }
        if (speed <= 1.2) {
            AccessLog::FormatA(AccessLog::Level::Info, "AUTODRIVE",
                "Arrived at target (distTrue=%.2f distDrive=%.2f speed=%.2f adj=%d enteredArea=%d)",
                distToTrueGoal, distToDriveGoal, speed, g_goalAdjusted ? 1 : 0, enteredArea ? 1 : 0);
            Stop(I18n::Pick(L"Llegaste", L"Arrived"));
            return userControlBits;
        }
        g_brakingToStop = true;
        g_brakeStartTick = now;
        return userControlBits | Gta2::CTRL_HANDBRAKE;
    }

    // 5. Immediate replan if user switched driving profile mid-drive (Shift + W)!
    int targetZ = (g_target.z > 0) ? (g_target.z >> 14) : carZ;
    if (g_profileDirty) {
        g_profileDirty = false;
        AccessLog::SetBreadcrumb("autodrive", cfg.logName);
        PlanDrivePath3D(cx >> 14, cy >> 14, carZ, g_target.x >> 14, g_target.y >> 14, targetZ,
                        car, fwdX, fwdY);
    }

    // 6. Advance projection along dense road path
    size_t searchEnd = std::min(g_path.size(), g_pathIdx + 16);
    double bestPathD2 = 1e9;
    size_t bestPathI = g_pathIdx;
    for (size_t i = g_pathIdx; i < searchEnd; ++i) {
        double px = g_path[i].x + 0.5;
        double py = g_path[i].y + 0.5;
        double d2 = (px - cxd) * (px - cxd) + (py - cyd) * (py - cyd);
        if (d2 <= bestPathD2) {
            bestPathD2 = d2;
            bestPathI = i;
        }
    }
    g_pathIdx = bestPathI;

    // 7. Active reverse / 3-point turn recovery maneuver
    if (g_recoverMode != RecoverMode::None) {
        double revMoved = std::sqrt((cxd - g_recoverStartX) * (cxd - g_recoverStartX) +
                                    (cyd - g_recoverStartY) * (cyd - g_recoverStartY));

        bool doneEarly = false;
        if (g_recoverMode == RecoverMode::ReverseTurn && revMoved >= 1.15 && g_pathIdx < g_path.size()) {
            size_t refIdx = std::min(g_path.size() - 1, g_pathIdx + 2);
            double rdx = (g_path[refIdx].x + 0.5) - cxd;
            double rdy = (g_path[refIdx].y + 0.5) - cyd;
            double refComp = NormalizeDeg360(std::atan2(rdx, -rdy) * RAD2DEG);
            if (std::fabs(WrapDeg180(refComp - carCompass)) < 62.0) {
                doneEarly = true;
            }
        }

        if (now >= g_recoverUntilTick || doneEarly) {
            g_recoverMode = RecoverMode::None;
            g_progressAnchorX = cxd;
            g_progressAnchorY = cyd;
            g_drivingMsAccum = 0;
            g_stuckGraceUntilTick = now + 1350; // Allow clean transition from reverse to forward accel
        } else {
            if (g_recoverMode == RecoverMode::ReverseTurn &&
                (now - g_recoverStartTick) >= cfg.reversePinDelayMs &&
                revMoved < cfg.reversePinMinMove) {
                g_recoverMode = RecoverMode::ForwardWiggle;
                g_recoverUntilTick = now + 620;
                AccessLog::FormatA(AccessLog::Level::Debug, "AUTODRIVE",
                    "Reverse truly pinned after %lums (moved=%.3f) -> forward wiggle",
                    now - g_recoverStartTick, revMoved);
            }

            uint32_t recBits = 0;
            if (g_recoverMode == RecoverMode::ReverseTurn) {
                recBits = Gta2::CTRL_DOWN | ((g_recoverSteerSign > 0) ? Gta2::CTRL_LEFT : Gta2::CTRL_RIGHT);
            } else {
                recBits = Gta2::CTRL_UP | ((g_recoverSteerSign > 0) ? Gta2::CTRL_RIGHT : Gta2::CTRL_LEFT);
            }
            return userControlBits | recBits;
        }
    }

    // 8. Dynamic replanning (target shifted, knocked off-route, or nearing partial chunk end)
    double targetShift = std::sqrt(
        ((g_target.x - g_lastPlanTargetX) * Gta2::FP_INV) * ((g_target.x - g_lastPlanTargetX) * Gta2::FP_INV) +
        ((g_target.y - g_lastPlanTargetY) * Gta2::FP_INV) * ((g_target.y - g_lastPlanTargetY) * Gta2::FP_INV));

    bool offRoute = (!g_path.empty() && bestPathD2 > 20.25);
    bool nearChunkEnd = (!g_lastPlanReached && g_pathIdx + 8 >= g_path.size());
    bool trackingMoving = (g_runOverMode || g_profile == Profile::Follow || g_targetSpeed > 0.8);
    double shiftThresh = g_runOverMode ? 1.2 : (trackingMoving ? 1.8 : 3.0);
    DWORD  replanCooldown = g_runOverMode ? 320 : (trackingMoving ? 400 : 800);
    if (((targetShift >= shiftThresh || offRoute) && (now - g_lastPlanTick) >= replanCooldown) ||
        (nearChunkEnd && (now - g_lastPlanTick) >= 500)) {
        if (!PlanDrivePath3D(cx >> 14, cy >> 14, carZ, g_target.x >> 14, g_target.y >> 14, targetZ,
                             car, fwdX, fwdY)) {
            Stop(I18n::Pick(L"Inaccesible", L"Unreachable"));
            return userControlBits;
        }
    }

    // 9. Curvature analysis & Continuous Fractional Pure-Pursuit Lookahead (with corner-clipping guard!)
    double maxTurnDeg = 0.0, distToTurn = 99.0;
    AnalyzeUpcomingCurve(g_pathIdx, maxTurnDeg, distToTurn);

    double lookaheadDist = ClampD(cfg.lookaheadMin + std::max(0.0, vFwd) * cfg.lookaheadGain,
                                  cfg.lookaheadMin, cfg.lookaheadMax);
    if (maxTurnDeg >= 75.0 && distToTurn <= 3.5) {
        lookaheadDist = std::min(lookaheadDist, cfg.cornerLookaheadCap);
    }

    double aimX = g_goalAdjusted ? rxd : txd;
    double aimY = g_goalAdjusted ? ryd : tyd;

    if (g_pathIdx < g_path.size()) {
        double accum = 0.0;
        double prevPx = cxd;
        double prevPy = cyd;
        bool foundInterp = false;

        for (size_t i = g_pathIdx; i < g_path.size(); ++i) {
            double wx = g_path[i].x + 0.5;
            double wy = g_path[i].y + 0.5;
            double segLen = std::sqrt((wx - prevPx) * (wx - prevPx) + (wy - prevPy) * (wy - prevPy));

            if (i > g_pathIdx + 1 && !IsChordDrivable(cxd, cyd, wx, wy, carZ)) {
                aimX = prevPx;
                aimY = prevPy;
                foundInterp = true;
                break;
            }

            if (accum + segLen >= lookaheadDist && segLen > 0.05) {
                double frac = ClampD((lookaheadDist - accum) / segLen, 0.0, 1.0);
                double candX = prevPx + (wx - prevPx) * frac;
                double candY = prevPy + (wy - prevPy) * frac;
                if (IsChordDrivable(cxd, cyd, candX, candY, carZ)) {
                    aimX = candX;
                    aimY = candY;
                } else {
                    aimX = prevPx;
                    aimY = prevPy;
                }
                foundInterp = true;
                break;
            }

            accum += segLen;
            prevPx = wx;
            prevPy = wy;
        }

        if (!foundInterp) {
            if (distToDriveGoal <= 3.8) {
                aimX = g_goalAdjusted ? rxd : txd;
                aimY = g_goalAdjusted ? ryd : tyd;
            } else {
                aimX = g_path.back().x + 0.5;
                aimY = g_path.back().y + 0.5;
            }
        }
    }

    bool directRamActive = false;
    if (g_runOverMode && distToTrueGoal <= 14.0 && dzFloors <= 1 &&
        IsChordDrivable(cxd, cyd, txd, tyd, carZ)) {
        // Close-range direct predictive ramming: aim straight through the pedestrian (leading their motion!)
        double lead = ClampD(distToTrueGoal / std::max(speed, 4.5), 0.0, 0.45);
        double predX = txd + g_targetVx * lead;
        double predY = tyd + g_targetVy * lead;
        if (IsChordDrivable(cxd, cyd, predX, predY, carZ)) {
            aimX = predX;
            aimY = predY;
        } else {
            aimX = txd;
            aimY = tyd;
        }
        directRamActive = true;
    }

    double aimDx = aimX - cxd;
    double aimDy = aimY - cyd;
    double targetCompass = NormalizeDeg360(std::atan2(aimDx, -aimDy) * RAD2DEG);
    double headingErr = WrapDeg180(targetCompass - carCompass);
    double absErr = std::fabs(headingErr);

    // Run-Over reverse strike: if we just zoomed past the ped and they are directly behind our rear bumper,
    // reverse straight over them instead of wasting time turning all the way around!
    if (directRamActive && distToTrueGoal <= 5.2 && absErr > 132.0 &&
        IsBehindClearForReverse(car, cxd, cyd, carZ, fwdX, fwdY, rightX, rightY)) {
        double rearCompass = NormalizeDeg360(carCompass + 180.0);
        double rearErr = WrapDeg180(targetCompass - rearCompass);
        uint32_t revStrike = Gta2::CTRL_DOWN;
        if (rearErr > 6.0)       revStrike |= Gta2::CTRL_LEFT;
        else if (rearErr < -6.0) revStrike |= Gta2::CTRL_RIGHT;
        return userControlBits | revStrike;
    }

    // 10. Smart 3-Point Turn with Cooldown & True Vehicle+Wall Rear Clearance Check
    if (std::fabs(vFwd) < 0.9 && absErr > 112.0 && (now - g_lastThreePointTick) >= cfg.threePointCooldownMs) {
        bool frontBlocked = !IsChordDrivable(cxd, cyd, cxd + fwdX * 1.8, cyd + fwdY * 1.8, carZ);
        if (frontBlocked && IsBehindClearForReverse(car, cxd, cyd, carZ, fwdX, fwdY, rightX, rightY)) {
            g_lastThreePointTick = now;
            g_recoverMode = RecoverMode::ReverseTurn;
            g_recoverSteerSign = (headingErr >= 0.0) ? +1 : -1;
            g_recoverStartX = cxd;
            g_recoverStartY = cyd;
            g_recoverStartTick = now;
            g_recoverUntilTick = now + 1100;
            AccessLog::FormatA(AccessLog::Level::Info, "AUTODRIVE",
                "Smart 3-point turn [%s] (err=%.1f deg, wall ahead, rear clear)", cfg.logName, headingErr);
            return userControlBits | Gta2::CTRL_DOWN |
                   ((g_recoverSteerSign > 0) ? Gta2::CTRL_LEFT : Gta2::CTRL_RIGHT);
        }
    }

    // 11. Profile-Driven Speed Schedule + Proactive Avoidance
    double targetSpeed = cfg.maxCruiseSpeed;
    if (maxTurnDeg >= 75.0) {
        if (distToTurn <= 3.8)       targetSpeed = std::min(targetSpeed, cfg.tightCornerSpeed);
        else if (distToTurn <= 6.8)  targetSpeed = std::min(targetSpeed, cfg.tightCornerMidSpeed);
        else if (distToTurn <= 10.5) targetSpeed = std::min(targetSpeed, cfg.tightCornerFarSpeed);
    } else if (maxTurnDeg >= 35.0 && distToTurn <= 6.5) {
        targetSpeed = std::min(targetSpeed, cfg.mediumBendSpeed);
    }

    if (absErr > 75.0)      targetSpeed = std::min(targetSpeed, cfg.errHeavySpeed);
    else if (absErr > 42.0) targetSpeed = std::min(targetSpeed, cfg.errMidSpeed);
    else if (absErr > 20.0) targetSpeed = std::min(targetSpeed, cfg.errLightSpeed);

    if (g_runOverMode) {
        if (directRamActive && absErr <= 42.0) {
            targetSpeed = std::max(targetSpeed, ClampD(7.0 + distToTrueGoal * 0.55, 7.5, 14.5));
        }
    } else if (g_profile == Profile::Follow) {
        // Dynamic shadowing gap controller: stay ~5.5-8.5 blocks behind moving target!
        if (distToTrueGoal < 3.4) {
            targetSpeed = 0.0;
        } else if (distToTrueGoal < 4.5) {
            targetSpeed = std::min(targetSpeed, ClampD(g_targetSpeed * 0.55, 0.4, 2.5));
        } else if (distToTrueGoal < 6.5) {
            targetSpeed = std::min(targetSpeed, ClampD(g_targetSpeed * 0.95, 1.2, 7.5));
        } else if (distToTrueGoal < 11.0) {
            targetSpeed = std::min(targetSpeed, ClampD(g_targetSpeed + (distToTrueGoal - 6.0) * 1.15, 2.8, cfg.maxCruiseSpeed));
        }
    } else if (distToDriveGoal < cfg.approachDist && !(g_profile == Profile::Fast && g_targetSpeed > 1.0)) {
        targetSpeed = std::min(targetSpeed, ClampD(distToDriveGoal * cfg.approachSpeedScale, 1.4, cfg.maxCruiseSpeed));
    }

    ReactiveAdjust adj = ComputeReactiveAvoidance(car, ped, cxd, cyd, carZ, carCompass, fwdX, fwdY, rightX, rightY, vFwd);
    targetSpeed = std::min(targetSpeed, adj.speedCap);

    // 12. Precision PD-Damped + Micro-Pulse Steering & Smooth Speed Modulation
    double desiredErr = WrapDeg180(headingErr + adj.steerBiasDeg);
    double dampedErr = desiredErr - cfg.pdDamping * g_omegaDegSec;
    double absDamped = std::fabs(dampedErr);
    double fullDeadzone = (vFwd > 3.2) ? cfg.steerFullHighDeg : cfg.steerFullLowDeg;
    g_steerPulseCounter++;

    uint32_t inject = 0;
    if (vFwd < -0.45) {
        inject |= Gta2::CTRL_UP;
        if (dampedErr > fullDeadzone)       inject |= Gta2::CTRL_LEFT;
        else if (dampedErr < -fullDeadzone) inject |= Gta2::CTRL_RIGHT;
    } else {
        if (absDamped > fullDeadzone) {
            inject |= (dampedErr > 0.0) ? Gta2::CTRL_RIGHT : Gta2::CTRL_LEFT;
        } else if (vFwd > 3.0 && absDamped > cfg.steerFineHighDeg && (g_steerPulseCounter % 3) == 0) {
            inject |= (dampedErr > 0.0) ? Gta2::CTRL_RIGHT : Gta2::CTRL_LEFT;
        }

        double brakeMargin = (g_profile == Profile::Fast) ? 2.20 : 1.35;
        if (cfg.allowHandbrakeTurn && vFwd > cfg.handbrakeMinSpeed && absErr > cfg.handbrakeMinErrDeg) {
            inject |= Gta2::CTRL_HANDBRAKE;
        } else if (targetSpeed <= 0.25) {
            if (vFwd > 0.55) inject |= Gta2::CTRL_HANDBRAKE;
        } else if (vFwd < targetSpeed - 0.30) {
            inject |= Gta2::CTRL_UP;
        } else if (vFwd > targetSpeed + brakeMargin && vFwd > 0.85) {
            inject |= Gta2::CTRL_DOWN;
        }
    }

    // 13. Adaptive Stuck Detection & Multi-Phase Recovery (zero false stucks!)
    DWORD dtMs = static_cast<DWORD>(dt * 1000.0);
    if (now < g_stuckGraceUntilTick || speed >= 0.85) {
        // Actively rolling or accelerating out of a maneuver: NEVER false-trigger stuck!
        // If we escaped at least 6 blocks from the last stuck point (e.g. long overpass detour),
        // reset stuck escalation even if Euclidean distance temporarily increased during the detour!
        if (speed >= 0.85 && g_hasLastStuck && g_stuckRetries > 0) {
            double escDx = cxd - g_lastStuckX;
            double escDy = cyd - g_lastStuckY;
            if ((escDx * escDx + escDy * escDy) >= 36.0) {
                g_stuckRetries = 0;
                g_hasLastStuck = false;
            }
        }
        g_progressAnchorX = cxd;
        g_progressAnchorY = cyd;
        g_drivingMsAccum = 0;
    } else if ((inject & Gta2::CTRL_UP) != 0 || adj.waitingForTraffic) {
        g_drivingMsAccum += std::min<DWORD>(dtMs, 100);
    }

    DWORD stuckThreshold = adj.waitingForTraffic ? cfg.stuckTrafficWaitMs : cfg.stuckNormalMs;
    if (g_drivingMsAccum >= stuckThreshold) {
        double moved = std::sqrt((cxd - g_progressAnchorX) * (cxd - g_progressAnchorX) +
                                 (cyd - g_progressAnchorY) * (cyd - g_progressAnchorY));
        g_progressAnchorX = cxd;
        g_progressAnchorY = cyd;
        g_drivingMsAccum = 0;

        if (moved < 0.35 && speed < 0.85) {
            g_stuckRetries++;
            g_totalStucksWithoutProgress++;
            g_sessionTotalStucks++;
            g_lastStuckX = cxd;
            g_lastStuckY = cyd;
            g_hasLastStuck = true;
            bool behindClear = IsBehindClearForReverse(car, cxd, cyd, carZ, fwdX, fwdY, rightX, rightY);
            AccessLog::FormatA(AccessLog::Level::Warn, "AUTODRIVE",
                "Stuck #%d [%s] (totalNoProg=%d) at (%.2f,%.2f,z=%d) hdg=%.0f speed=%.2f err=%.1f moved=%.3f waitTraffic=%d rearClear=%d (idx %u/%u)",
                g_stuckRetries, cfg.logName, g_totalStucksWithoutProgress, cxd, cyd, carZ, carCompass,
                speed, headingErr, moved, adj.waitingForTraffic ? 1 : 0, behindClear ? 1 : 0,
                static_cast<unsigned>(g_pathIdx), static_cast<unsigned>(g_path.size()));

            if (g_stuckRetries >= 6 || g_totalStucksWithoutProgress >= 10) {
                Stop(I18n::Pick(L"Inaccesible", L"Unreachable"));
                return userControlBits;
            }

            // Drop temporary road obstacle(s) when genuinely wedged; on retry >= 2 also block immediate bumper tile!
            if (speed < 0.35 && moved < 0.25) {
                auto markAhead = [&](double distAhead) {
                    int bx = static_cast<int>(std::floor(cxd + fwdX * distAhead));
                    int by = static_cast<int>(std::floor(cyd + fwdY * distAhead));
                    if (bx >= 2 && bx < 254 && by >= 2 && by < 254) {
                        g_tempBlocks.Add(bx, by, carZ, 20000, "AUTODRIVE");
                    }
                };
                markAhead(1.45);
                if (g_stuckRetries >= 2) {
                    markAhead(0.85);
                }
            }
            PlanDrivePath3D(cx >> 14, cy >> 14, carZ, g_target.x >> 14, g_target.y >> 14, targetZ,
                            car, fwdX, fwdY);

            int preferredSign = (headingErr >= 0.0) ? +1 : -1;
            g_recoverSteerSign = (g_stuckRetries % 2 == 1) ? preferredSign : -preferredSign;
            g_recoverStartX = cxd;
            g_recoverStartY = cyd;
            g_recoverStartTick = now;

            if (behindClear || g_stuckRetries >= 2) {
                DWORD revMs = (g_stuckRetries == 1) ? 1150 : ((g_stuckRetries == 2) ? 1550 : 1850);
                g_recoverMode = RecoverMode::ReverseTurn;
                g_recoverUntilTick = now + revMs;
                AccessLog::FormatA(AccessLog::Level::Debug, "AUTODRIVE",
                    "Recovery -> ReverseTurn (%lums, steer=%d, rearClear=%d)", revMs, g_recoverSteerSign, behindClear ? 1 : 0);
                return userControlBits | Gta2::CTRL_DOWN |
                       ((g_recoverSteerSign > 0) ? Gta2::CTRL_LEFT : Gta2::CTRL_RIGHT);
            } else {
                g_recoverMode = RecoverMode::ForwardWiggle;
                g_recoverUntilTick = now + 650;
                AccessLog::FormatA(AccessLog::Level::Debug, "AUTODRIVE",
                    "Recovery -> ForwardWiggle (650ms, steer=%d, rearClear=0)", g_recoverSteerSign);
                return userControlBits | Gta2::CTRL_UP |
                       ((g_recoverSteerSign > 0) ? Gta2::CTRL_RIGHT : Gta2::CTRL_LEFT);
            }
        } else if (moved >= 1.2) {
            g_stuckRetries = 0;
        }
    }

    return userControlBits | inject;
}

} // namespace AutoDrive
