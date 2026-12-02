#include "autowalk.h"
#include "autoaim.h"
#include "game_api.h"
#include "i18n.h"
#include "logger.h"
#include "nav_common.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <queue>
#include <unordered_map>
#include <vector>

namespace AutoWalk {

using NavCommon::NormalizeDeg360;
using NavCommon::WrapDeg180;
using NavCommon::SpriteRotToCompass;
using NavCommon::HasCarOnTile;

struct GridPoint {
    int x = 0;
    int y = 0;
    int z = 0; // ped integer Z level (ped->z >> 14, i.e., groundZ + 1)
    bool isSlope = false;
};

static SpeakFn g_speakFn = nullptr;
static bool g_active = false;
static Scanner::SceneTarget g_target;
static Profile g_profile = Profile::Normal;
static bool g_profileDirty = false;
static DWORD g_lastProactiveJumpTick = 0;

Profile GetProfile() {
    return g_profile;
}

const wchar_t* GetProfileName(Profile p) {
    switch (p) {
        case Profile::Fast: return I18n::Pick(L"R\u00E1pido", L"Fast");
        default:            return L"Normal";
    }
}

std::wstring CycleProfile() {
    int next = (static_cast<int>(g_profile) + 1) % static_cast<int>(Profile::Count);
    g_profile = static_cast<Profile>(next);
    if (g_active) {
        g_profileDirty = true;
    }
    AccessLog::FormatA(AccessLog::Level::Info, "AUTOWALK",
        "Walking profile switched -> %s (active=%d)",
        (g_profile == Profile::Fast) ? "Rapido" : "Normal", g_active ? 1 : 0);
    return GetProfileName(g_profile);
}

// 3D Pathfinding state
static std::vector<GridPoint> g_path;
static size_t g_wpIdx = 0;
static int32_t g_lastPlanTargetX = 0;
static int32_t g_lastPlanTargetY = 0;
static DWORD g_lastPlanTick = 0;
static bool g_goalAdjustedToEdge = false;
static bool g_lastPlanReached = false;

// Stuck detection, loop prevention & adaptive recovery state
static double g_progressAnchorX = 0.0;
static double g_progressAnchorY = 0.0;
static DWORD g_progressAnchorTick = 0;
static DWORD g_walkingMsAccum = 0;
static DWORD g_lastControlTick = 0;
static int g_stuckRetries = 0;
static int g_totalStucksWithoutProgress = 0;
static double g_bestDistSeen = 1e9;
static DWORD g_recoverUntilTick = 0;
static uint32_t g_recoverBits = 0;
static NavCommon::TempObstacleList g_tempBlocks;

static void Say(const wchar_t* msg, bool interrupt = true) {
    if (g_speakFn && msg && msg[0]) {
        g_speakFn("AUTOWALK", msg, interrupt);
    }
}

void SetSpeakCallback(SpeakFn fn) {
    g_speakFn = fn;
}

bool IsActive() {
    return g_active;
}

bool GetActiveTarget(Scanner::SceneTarget& outTarget) {
    if (!g_active) return false;
    outTarget = g_target;
    return true;
}

void Stop(const wchar_t* speakReason) {
    if (!g_active) return;
    g_active = false;
    g_profileDirty = false;
    g_path.clear();
    g_wpIdx = 0;
    g_stuckRetries = 0;
    g_totalStucksWithoutProgress = 0;
    g_recoverUntilTick = 0;
    AccessLog::SetBreadcrumb("autowalk", "off");
    AccessLog::WriteA(AccessLog::Level::Info, "AUTOWALK", "Auto-Walk stopped.");
    if (speakReason && speakReason[0]) {
        Say(speakReason, true);
    }
}

static bool IsCarDirectlyAhead(double pxd, double pyd, int pedZ, double pedCompassDeg, void* ignoreCar) {
    void* carMgr = Gta2::GetCarManager();
    if (!Gta2::IsPlausiblePtr(carMgr)) return false;
    double rad = pedCompassDeg * NavCommon::DEG2RAD;
    double fwdX = std::sin(rad);
    double fwdY = -std::cos(rad);
    double rightX = std::cos(rad);
    double rightY = std::sin(rad);
    void* car = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(carMgr) + 0x04);
    int guard = 0;
    while (Gta2::IsPlausiblePtr(car) && guard++ < 512) {
        if (car != ignoreCar) {
            int32_t cx = 0, cy = 0, cz = 0; int16_t rot = 0;
            if (Gta2::GetCarPosAndRot(car, cx, cy, cz, rot)) {
                if (std::abs((cz >> 14) - pedZ) <= 1) {
                    double rx = cx * Gta2::FP_INV - pxd;
                    double ry = cy * Gta2::FP_INV - pyd;
                    double along = rx * fwdX + ry * fwdY;
                    double lat   = rx * rightX + ry * rightY;
                    if (along >= 0.45 && along <= 1.75 && std::fabs(lat) <= 1.10) {
                        return true;
                    }
                }
            }
        }
        car = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(car) + 0x4C);
    }
    return false;
}

static bool IsCarBlockingNear(double pxd, double pyd, int pedZ, void* ignoreCar) {
    void* carMgr = Gta2::GetCarManager();
    if (!Gta2::IsPlausiblePtr(carMgr)) return false;
    void* car = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(carMgr) + 0x04);
    int guard = 0;
    while (Gta2::IsPlausiblePtr(car) && guard++ < 512) {
        if (car != ignoreCar) {
            int32_t cx = 0, cy = 0, cz = 0; int16_t rot = 0;
            if (Gta2::GetCarPosAndRot(car, cx, cy, cz, rot)) {
                if (std::abs((cz >> 14) - pedZ) <= 1) {
                    double dx = cx * Gta2::FP_INV - pxd;
                    double dy = cy * Gta2::FP_INV - pyd;
                    if (dx * dx + dy * dy <= 1.95 * 1.95) {
                        return true;
                    }
                }
            }
        }
        car = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(car) + 0x4C);
    }
    return false;
}

// Resolve true walkable 3D pedZ goal tile (uses target's real 3D elevation for pickups/phones/cars/peds!)
static bool ResolveGoalTile3D(int gx, int gy, int targetPedZ, int startPedZ, int& outX, int& outY, int& outZ, bool& outAdjusted) {
    outAdjusted = false;
    uint8_t gt = 0; bool isSlope = false;

    // 0. Special handling for passenger train coaches (model 59): snap to closest adjacent walkable platform tile!
    if (g_target.kind == Scanner::TargetKind::Vehicle && g_target.modelId == 59) {
        int refZ = (targetPedZ >= 1 && targetPedZ <= 7) ? targetPedZ : startPedZ;
        int bestScore = 999999;
        bool found = false;
        int bx = gx, by = gy, bz = refZ;
        for (int dz = 0; dz <= 1; ++dz) {
            int cz = refZ + dz;
            if (cz < 1 || cz > 7) continue;
            for (int dy = -2; dy <= 2; ++dy) {
                for (int dx = -2; dx <= 2; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    if (Gta2::QueryPedFloorAtZ(gx + dx, gy + dy, cz, gt, isSlope)) {
                        int dsq = dx * dx + dy * dy;
                        int score = dsq * 10 + ((gt == 2) ? 0 : 8) + ((cz == startPedZ) ? 0 : 12);
                        if (score < bestScore) {
                            bestScore = score;
                            bx = gx + dx; by = gy + dy; bz = cz;
                            found = true;
                        }
                    }
                }
            }
        }
        if (found) {
            outX = bx; outY = by; outZ = bz;
            outAdjusted = true;
            return true;
        }
    }

    // 1. Exact target tile at target's true Z level
    if (targetPedZ >= 1 && targetPedZ <= 7 && Gta2::QueryPedFloorAtZ(gx, gy, targetPedZ, gt, isSlope)) {
        outX = gx; outY = gy; outZ = targetPedZ;
        return true;
    }

    // 2. Check target tile at ground Z directly below targetPedZ (or scan highest walkable ground)
    int gz = 0; Gta2::MapBlock* blk = nullptr;
    int maxScan = (targetPedZ >= 1 && targetPedZ <= 7) ? targetPedZ : -1;
    if (Gta2::QueryWalkableTile(gx, gy, gz, gt, blk, maxScan)) {
        outX = gx; outY = gy; outZ = gz + 1;
        return true;
    }

    // 3. Target itself sits on a non-walkable wall/prop/booth: find nearest adjacent walkable tile at same elevation
    int refZ = (targetPedZ >= 1 && targetPedZ <= 7) ? targetPedZ : startPedZ;
    for (int r = 1; r <= 3; ++r) {
        int bestDistSq = 9999;
        bool found = false;
        int bx = gx, by = gy, bz = refZ;
        for (int dy = -r; dy <= r; ++dy) {
            for (int dx = -r; dx <= r; ++dx) {
                if (std::abs(dx) != r && std::abs(dy) != r) continue;
                int cz = refZ;
                if (Gta2::QueryPedFloorAtZ(gx + dx, gy + dy, cz, gt, isSlope)) {
                    int dsq = dx * dx + dy * dy;
                    if (dsq < bestDistSq) {
                        bestDistSq = dsq;
                        bx = gx + dx; by = gy + dy; bz = cz;
                        found = true;
                    }
                }
            }
        }
        if (found) {
            outX = bx; outY = by; outZ = bz;
            outAdjusted = true;
            return true;
        }
    }

    // 4. Fallback: highest walkable ground near goal
    if (Gta2::QueryWalkableTile(gx, gy, gz, gt, blk, -1)) {
        outX = gx; outY = gy; outZ = gz + 1;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// True 3D (x, y, z) A* Pathfinder using GTA 2's NATIVE Map::CheckStepBlocked!
// Handles all 7/26/45 deg ramps, staircases, overpasses, bridges, & closed doors.
// ---------------------------------------------------------------------------
static bool PlanPath3D(int sx, int sy, int startPedZ, int gx, int gy, int targetPedZ) {
    DWORD t0 = GetTickCount();
    g_tempBlocks.Prune(t0);

    if (startPedZ < 1) startPedZ = 1;
    if (startPedZ > 7) startPedZ = 7;

    int goalX = gx, goalY = gy, goalZ = targetPedZ;
    bool adjusted = false;
    if (!ResolveGoalTile3D(gx, gy, targetPedZ, startPedZ, goalX, goalY, goalZ, adjusted)) {
        AccessLog::FormatA(AccessLog::Level::Warn, "AUTOWALK",
            "No walkable 3D tile near goal (%d,%d,%d)", gx, gy, targetPedZ);
        return false;
    }
    g_goalAdjustedToEdge = adjusted;

    int pad = 34;
    int minX = std::max(2, std::min(sx, goalX) - pad);
    int maxX = std::min(253, std::max(sx, goalX) + pad);
    int minY = std::max(2, std::min(sy, goalY) - pad);
    int maxY = std::min(253, std::max(sy, goalY) + pad);

    void* localPed = Gta2::GetLocalPed();
    void* localCar = localPed ? Gta2::GetPedCar(localPed) : nullptr;
    void* ignoreCar = (g_target.kind == Scanner::TargetKind::Vehicle) ? g_target.entityPtr : nullptr;
    std::vector<uint32_t> carTiles;
    NavCommon::CollectCarOccupiedTiles(carTiles, ignoreCar, localCar, true);

    struct Node {
        float f;
        int x, y, z;
        bool operator>(const Node& o) const { return f > o.f; }
    };

    auto packKey = [](int x, int y, int z) -> uint32_t {
        return (static_cast<uint32_t>(z & 0x7) << 16) |
               (static_cast<uint32_t>(y & 0xFF) << 8) |
               static_cast<uint32_t>(x & 0xFF);
    };

    auto heuristic = [goalX, goalY, goalZ](int x, int y, int z) -> float {
        float dx = static_cast<float>(std::abs(x - goalX));
        float dy = static_cast<float>(std::abs(y - goalY));
        float dz = static_cast<float>(std::abs(z - goalZ));
        float h2d = (dx + dy) + (1.4142135f - 2.0f) * std::min(dx, dy);
        return h2d + dz * 2.5f;
    };

    std::priority_queue<Node, std::vector<Node>, std::greater<Node>> open;
    std::unordered_map<uint32_t, float> gScore;
    std::unordered_map<uint32_t, uint32_t> cameFrom;
    std::unordered_map<uint32_t, uint8_t> nodeSlope;
    gScore.reserve(8192);
    cameFrom.reserve(8192);

    uint32_t startKey = packKey(sx, sy, startPedZ);
    gScore[startKey] = 0.0f;
    open.push({heuristic(sx, sy, startPedZ), sx, sy, startPedZ});

    uint32_t bestKey = startKey;
    float bestH = heuristic(sx, sy, startPedZ);

    static const int kOrtho[4][2] = { {0,-1}, {0,1}, {1,0}, {-1,0} };
    static const int kDiag[4][2]  = { {1,1}, {1,-1}, {-1,1}, {-1,-1} };

    int expanded = 0;
    const int kMaxExpand = 14000;
    bool reached = false;

    while (!open.empty() && expanded < kMaxExpand) {
        Node cur = open.top();
        open.pop();
        uint32_t ck = packKey(cur.x, cur.y, cur.z);

        float curG = gScore[ck];
        if (cur.f > curG + heuristic(cur.x, cur.y, cur.z) + 0.01f) continue;

        // Reached exact 3D goal (allow +/-1 Z tolerance if on a slope leading right into goal)
        if (cur.x == goalX && cur.y == goalY && std::abs(cur.z - goalZ) <= 1) {
            bestKey = ck;
            reached = true;
            break;
        }

        float ch = heuristic(cur.x, cur.y, cur.z);
        if (ch < bestH) {
            bestH = ch;
            bestKey = ck;
        }

        expanded++;

        // A. 4 Orthogonal moves using GTA 2's NATIVE 3D ramp/wall/stair collision!
        bool curOnSlope = (nodeSlope.count(ck) && nodeSlope[ck] != 0);
        for (int d = 0; d < 4; ++d) {
            int dx = kOrtho[d][0];
            int dy = kOrtho[d][1];
            int nx = cur.x + dx;
            int ny = cur.y + dy;
            if (nx < minX || nx > maxX || ny < minY || ny > maxY) continue;

            int nz = cur.z;
            uint8_t ngt = 0;
            bool nSlope = false;
            if (!Gta2::CanWalkStep3D(cur.x, cur.y, cur.z, dx, dy, nz, ngt, nSlope)) continue;

            bool isGoalTile = (nx == goalX && ny == goalY && std::abs(nz - goalZ) <= 1);
            if (!isGoalTile && g_tempBlocks.IsBlocked(nx, ny, nz, t0)) continue;

            // Normal prefers sidewalks & avoids traffic; Fast takes the shortest direct line and vaults cars!
            bool fastProf = (g_profile == Profile::Fast);
            float terrainCost = fastProf
                ? ((ngt == 2) ? 1.0f : (ngt == 3 ? 1.02f : 1.08f))
                : ((ngt == 2) ? 1.0f : (ngt == 3 ? 1.15f : 2.35f));
            float stepCost = terrainCost;
            if (nz != cur.z) stepCost += 0.30f; // ramps/stairs have very low overhead so A* gladly uses them!
            if (!isGoalTile && HasCarOnTile(carTiles, nx, ny, nz)) stepCost += (fastProf ? 2.2f : 14.0f);

            uint32_t nk = packKey(nx, ny, nz);
            float tentativeG = curG + stepCost;
            auto it = gScore.find(nk);
            if (it == gScore.end() || tentativeG < it->second) {
                gScore[nk] = tentativeG;
                cameFrom[nk] = ck;
                nodeSlope[nk] = nSlope ? 1 : 0;
                open.push({tentativeG + heuristic(nx, ny, nz), nx, ny, nz});
            }
        }

        // B. 4 Safe Flat Diagonals (ONLY on flat non-slope ground where BOTH orthogonal corners are open & flat!)
        // Never cut diagonally across stairs/ramps so the ped climbs ramps straight down the center!
        if (!curOnSlope) {
            for (int d = 0; d < 4; ++d) {
                int dx = kDiag[d][0];
                int dy = kDiag[d][1];
                int nx = cur.x + dx;
                int ny = cur.y + dy;
                if (nx < minX || nx > maxX || ny < minY || ny > maxY) continue;

                int zA = cur.z, zB = cur.z, zC1 = cur.z, zC2 = cur.z;
                uint8_t gtA = 0, gtB = 0, gtC1 = 0, gtC2 = 0;
                bool slA = false, slB = false, slC1 = false, slC2 = false;

                if (!Gta2::CanWalkStep3D(cur.x, cur.y, cur.z, dx, 0, zA, gtA, slA) || zA != cur.z || slA) continue;
                if (!Gta2::CanWalkStep3D(cur.x, cur.y, cur.z, 0, dy, zB, gtB, slB) || zB != cur.z || slB) continue;
                if (!Gta2::CanWalkStep3D(cur.x + dx, cur.y, zA, 0, dy, zC1, gtC1, slC1) || zC1 != cur.z || slC1) continue;
                if (!Gta2::CanWalkStep3D(cur.x, cur.y + dy, zB, dx, 0, zC2, gtC2, slC2) || zC2 != cur.z || slC2) continue;

                bool isGoalTile = (nx == goalX && ny == goalY && std::abs(cur.z - goalZ) <= 1);
                if (!isGoalTile && (g_tempBlocks.IsBlocked(nx, ny, cur.z, t0) ||
                                    g_tempBlocks.IsBlocked(cur.x + dx, cur.y, cur.z, t0) ||
                                    g_tempBlocks.IsBlocked(cur.x, cur.y + dy, cur.z, t0))) {
                    continue;
                }

                bool fastProf = (g_profile == Profile::Fast);
                float terrainCost = fastProf
                    ? ((gtC1 == 2) ? 1.0f : (gtC1 == 3 ? 1.02f : 1.08f))
                    : ((gtC1 == 2) ? 1.0f : (gtC1 == 3 ? 1.15f : 2.35f));
                float stepCost = 1.4142135f * terrainCost;
                if (!isGoalTile && HasCarOnTile(carTiles, nx, ny, cur.z)) stepCost += (fastProf ? 2.2f : 14.0f);

                uint32_t nk = packKey(nx, ny, cur.z);
                float tentativeG = curG + stepCost;
                auto it = gScore.find(nk);
                if (it == gScore.end() || tentativeG < it->second) {
                    gScore[nk] = tentativeG;
                    cameFrom[nk] = ck;
                    nodeSlope[nk] = 0;
                    open.push({tentativeG + heuristic(nx, ny, cur.z), nx, ny, cur.z});
                }
            }
        }
    }

    // Reconstruct path from bestKey back to startKey
    std::vector<GridPoint> rev;
    uint32_t walkKey = bestKey;
    while (walkKey != startKey) {
        int wx = static_cast<int>(walkKey & 0xFF);
        int wy = static_cast<int>((walkKey >> 8) & 0xFF);
        int wz = static_cast<int>((walkKey >> 16) & 0x7);
        bool ws = (nodeSlope.count(walkKey) && nodeSlope[walkKey] != 0);
        rev.push_back({wx, wy, wz, ws});
        auto it = cameFrom.find(walkKey);
        if (it == cameFrom.end()) break;
        walkKey = it->second;
    }
    std::reverse(rev.begin(), rev.end());

    // Collinear waypoint compression (preserve EVERY ramp/slope entry and elevation change!)
    g_path.clear();
    if (rev.size() <= 2) {
        g_path = rev;
    } else {
        g_path.push_back(rev[0]);
        for (size_t i = 1; i + 1 < rev.size(); ++i) {
            int dx1 = rev[i].x - rev[i - 1].x;
            int dy1 = rev[i].y - rev[i - 1].y;
            int dx2 = rev[i + 1].x - rev[i].x;
            int dy2 = rev[i + 1].y - rev[i].y;
            if (dx1 != dx2 || dy1 != dy2 || rev[i].z != rev[i - 1].z || rev[i].isSlope != rev[i - 1].isSlope) {
                g_path.push_back(rev[i]);
            }
        }
        g_path.push_back(rev.back());
    }

    g_wpIdx = 0;
    g_lastPlanTick = GetTickCount();
    g_lastPlanTargetX = g_target.x;
    g_lastPlanTargetY = g_target.y;
    g_lastPlanReached = reached;

    // Detect completely unreachable local target (search exhausted without hitting the expansion cap!)
    bool completelySealedOff = (!reached && expanded < kMaxExpand &&
                                std::abs(goalX - sx) <= pad - 2 && std::abs(goalY - sy) <= pad - 2);

    AccessLog::FormatA(AccessLog::Level::Info, "AUTOWALK",
        "A*3D in %lums: start=(%d,%d,%d) goal=(%d,%d,%d) reached=%d sealed=%d expanded=%d raw=%u wps=%u",
        GetTickCount() - t0, sx, sy, startPedZ, goalX, goalY, goalZ,
        reached ? 1 : 0, completelySealedOff ? 1 : 0, expanded,
        static_cast<unsigned>(rev.size()), static_cast<unsigned>(g_path.size()));

    if (completelySealedOff) {
        // Allow walking if we can get within 1.5 blocks of a same-floor goal (e.g. church/building edge),
        // otherwise report unreachable so we NEVER walk into a dead-end below a sealed rooftop!
        int bx = static_cast<int>(bestKey & 0xFF);
        int by = static_cast<int>((bestKey >> 8) & 0xFF);
        int bz = static_cast<int>((bestKey >> 16) & 0x7);
        int bestDist2D = std::abs(bx - goalX) + std::abs(by - goalY);
        if (bestDist2D > 1 || std::abs(bz - goalZ) > 1) {
            g_path.clear();
            return false;
        }
    }

    return !g_path.empty() || (sx == goalX && sy == goalY && std::abs(startPedZ - goalZ) <= 1);
}

static bool StartOrRetarget(const Scanner::SceneTarget& target, bool isRetarget) {
    void* ped = Gta2::GetLocalPed();
    if (!ped) {
        if (isRetarget) Stop(nullptr);
        return false;
    }
    if (Gta2::GetPedCar(ped) != nullptr) {
        if (isRetarget) Stop(nullptr);
        else Say(I18n::Pick(L"Sal del veh\u00EDculo", L"Exit the vehicle"));
        return false;
    }

    g_target = target;
    int32_t px = 0, py = 0, pz = 0;
    Gta2::GetPedPos(ped, px, py, pz);

    if (g_target.areaPlaceId >= 0) {
        if (Scanner::IsPointInsideTargetArea(g_target, px * Gta2::FP_INV, py * Gta2::FP_INV, 0.0)) {
            const wchar_t* hereMsg = I18n::Pick(L"Ya est\u00E1s ah\u00ED", L"Already there");
            if (isRetarget) Stop(hereMsg);
            else Say(hereMsg, true);
            return isRetarget;
        }
        Scanner::ResolveNearestPointInArea(g_target.areaPlaceId, px >> 14, py >> 14, false,
                                           g_target.x, g_target.y, g_target.z);
    }

    double dx = (g_target.x - px) * Gta2::FP_INV;
    double dy = (g_target.y - py) * Gta2::FP_INV;
    double dist = std::sqrt(dx * dx + dy * dy);
    int dzFloors = (g_target.z > 0) ? std::abs((g_target.z >> 14) - (pz >> 14)) : 0;

    if (dist <= g_target.arriveRadius && dzFloors <= 1) {
        const wchar_t* hereMsg = I18n::Pick(L"Ya est\u00E1s ah\u00ED", L"Already there");
        if (isRetarget) Stop(hereMsg);
        else Say(hereMsg, true);
        return isRetarget;
    }

    g_tempBlocks.Clear();
    g_profileDirty = false;
    g_lastProactiveJumpTick = 0;
    g_stuckRetries = 0;
    g_totalStucksWithoutProgress = 0;
    g_bestDistSeen = dist;
    g_recoverUntilTick = 0;
    g_progressAnchorX = px * Gta2::FP_INV;
    g_progressAnchorY = py * Gta2::FP_INV;
    g_progressAnchorTick = GetTickCount();
    g_walkingMsAccum = 0;
    g_lastControlTick = g_progressAnchorTick;

    int targetPedZ = (g_target.z > 0) ? (g_target.z >> 14) : (pz >> 14);
    bool ok = PlanPath3D(px >> 14, py >> 14, pz >> 14, g_target.x >> 14, g_target.y >> 14, targetPedZ);
    if (!ok) {
        const wchar_t* reason = (dist <= 1.50 && dzFloors <= 1)
            ? I18n::Pick(L"Ya est\u00E1s ah\u00ED", L"Already there")
            : I18n::Pick(L"Inaccesible", L"Unreachable");
        if (isRetarget) Stop(reason);
        else Say(reason, true);
        return false;
    }

    g_active = true;
    AccessLog::SetBreadcrumb("autowalk", "active");
    if (isRetarget) {
        AccessLog::FormatA(AccessLog::Level::Info, "AUTOWALK",
            "Retargeted live -> pos=(%.2f,%.2f,%.2f) dist=%.2f",
            g_target.x * Gta2::FP_INV, g_target.y * Gta2::FP_INV, g_target.z * Gta2::FP_INV, dist);
    } else {
        std::wstring msg = I18n::Pick(L"Hacia ", L"Heading to ");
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

bool Retarget(const Scanner::SceneTarget& newTarget) {
    if (!g_active) return false;
    return StartOrRetarget(newTarget, true);
}

uint32_t ProcessControls(void* localPlayer, uint32_t userControlBits) {
    if (!g_active) return userControlBits;

    // 1. Immediate cancellation if user presses ANY walking arrow key
    constexpr uint32_t WALK_KEYS = Gta2::CTRL_UP | Gta2::CTRL_DOWN | Gta2::CTRL_LEFT | Gta2::CTRL_RIGHT;
    bool arrowDown = ((GetAsyncKeyState(VK_UP) & 0x8000) != 0) ||
                     ((GetAsyncKeyState(VK_DOWN) & 0x8000) != 0) ||
                     ((GetAsyncKeyState(VK_LEFT) & 0x8000) != 0) ||
                     ((GetAsyncKeyState(VK_RIGHT) & 0x8000) != 0);
    if ((userControlBits & WALK_KEYS) != 0 || arrowDown) {
        AccessLog::FormatA(AccessLog::Level::Info, "AUTOWALK",
            "Cancelled by manual movement input (bits=0x%X arrows=%d)", userControlBits, arrowDown ? 1 : 0);
        Stop(I18n::Pick(L"Detenido", L"Stopped"));
        return userControlBits;
    }

    void* ped = localPlayer ? Gta2::Fn_PlayerGetPed(localPlayer) : nullptr;
    if (!Gta2::IsPlausiblePtr(ped) || Gta2::GetPedHealth(ped) <= 0) {
        Stop(nullptr);
        return userControlBits;
    }

    if (Gta2::GetPedCar(ped) != nullptr) {
        Stop(nullptr);
        return userControlBits;
    }

    // 2. Refresh live target position
    if (!Scanner::RefreshTargetPosition(g_target)) {
        if (g_target.kind == Scanner::TargetKind::Pickup) {
            Stop(I18n::Pick(L"Recogido", L"Picked up"));
        } else if (g_target.kind == Scanner::TargetKind::Phone) {
            // Physical phone answered (object swapped out of pool) -> stop silently so briefing speaks cleanly!
            int32_t sx = 0, sy = 0, sz = 0;
            Gta2::GetPedPos(ped, sx, sy, sz);
            double sdx = (g_target.x - sx) * Gta2::FP_INV;
            double sdy = (g_target.y - sy) * Gta2::FP_INV;
            double sdist = std::sqrt(sdx * sdx + sdy * sdy);
            Stop((sdist <= 4.0) ? nullptr : I18n::Pick(L"Objetivo desaparecido", L"Target lost"));
        } else if (g_target.kind == Scanner::TargetKind::Arrow && !g_target.isMissionArrow) {
            // Mission booth was answered (mission started) -> stop silently so mission banner speaks cleanly!
            Stop(nullptr);
        } else if (g_target.kind == Scanner::TargetKind::Arrow && g_target.isMissionArrow) {
            int32_t sx = 0, sy = 0, sz = 0;
            Gta2::GetPedPos(ped, sx, sy, sz);
            double sdx = (g_target.x - sx) * Gta2::FP_INV;
            double sdy = (g_target.y - sy) * Gta2::FP_INV;
            double sdist = std::sqrt(sdx * sdx + sdy * sdy);
            if (sdist <= 5.5 || !Gta2::IsOnMission()) {
                // Objective reached / completed -> stop silently so mission dialogue speaks cleanly!
                Stop(nullptr);
            } else {
                Stop(I18n::Pick(L"Objetivo desaparecido", L"Target lost"));
            }
        } else {
            Stop(I18n::Pick(L"Objetivo desaparecido", L"Target lost"));
        }
        return userControlBits;
    }

    int32_t px = 0, py = 0, pz = 0;
    int16_t curRot = 0;
    Gta2::GetPedPos(ped, px, py, pz);
    if (!Gta2::GetPedRotation(ped, curRot)) {
        Stop(I18n::Pick(L"Detenido", L"Stopped"));
        return userControlBits;
    }

    double pxd = px * Gta2::FP_INV;
    double pyd = py * Gta2::FP_INV;
    double txd = g_target.x * Gta2::FP_INV;
    double tyd = g_target.y * Gta2::FP_INV;
    double distToGoal = std::sqrt((txd - pxd) * (txd - pxd) + (tyd - pyd) * (tyd - pyd));
    int dzFloors = (g_target.z > 0) ? std::abs((g_target.z >> 14) - (pz >> 14)) : 0;

    if (distToGoal < g_bestDistSeen - 0.5) {
        g_bestDistSeen = distToGoal;
        g_totalStucksWithoutProgress = 0;
    }

    // 3. 3D-aware arrival check (for Barrios, require genuinely crossing inside the boundary!)
    bool isNeighborhood = (g_target.kind == Scanner::TargetKind::Neighborhood);
    bool enteredArea = (g_target.areaPlaceId >= 0) &&
                       Scanner::IsPointInsideTargetArea(
                           g_target, pxd, pyd,
                           isNeighborhood ? 0.75 : 0.0);
    bool radiusArrived = !isNeighborhood &&
                         ((distToGoal <= g_target.arriveRadius && dzFloors <= 1) ||
                          (g_goalAdjustedToEdge && g_wpIdx >= g_path.size() && distToGoal <= 1.75 && dzFloors <= 1));
    if (enteredArea || radiusArrived) {
        AccessLog::FormatA(AccessLog::Level::Info, "AUTOWALK",
            "Arrived at target (dist=%.2f dz=%d adjusted=%d enteredArea=%d)",
            distToGoal, dzFloors, g_goalAdjustedToEdge ? 1 : 0, enteredArea ? 1 : 0);
        Stop(I18n::Pick(L"Llegaste", L"Arrived"));
        return userControlBits;
    }

    DWORD now = GetTickCount();

    // 4. Execute active unstick maneuver if currently recovering
    if (now < g_recoverUntilTick) {
        g_lastControlTick = now;
        return userControlBits | g_recoverBits;
    }

    // 5. Immediate replan if walking profile switched mid-walk (Shift + W)
    int targetPedZ = (g_target.z > 0) ? (g_target.z >> 14) : (pz >> 14);
    if (g_profileDirty) {
        g_profileDirty = false;
        AccessLog::SetBreadcrumb("autowalk", (g_profile == Profile::Fast) ? "fast" : "normal");
        PlanPath3D(px >> 14, py >> 14, pz >> 14, g_target.x >> 14, g_target.y >> 14, targetPedZ);
    }

    // 6. Dynamic replan if moving target shifted OR we finished a partial long-distance path chunk!
    double targetShift = std::sqrt(
        ((g_target.x - g_lastPlanTargetX) * Gta2::FP_INV) * ((g_target.x - g_lastPlanTargetX) * Gta2::FP_INV) +
        ((g_target.y - g_lastPlanTargetY) * Gta2::FP_INV) * ((g_target.y - g_lastPlanTargetY) * Gta2::FP_INV));

    if ((targetShift >= 2.0 && (now - g_lastPlanTick) >= 700) ||
        (!g_lastPlanReached && (g_wpIdx + 3 >= g_path.size()) && (now - g_lastPlanTick) >= 500)) {
        if (!PlanPath3D(px >> 14, py >> 14, pz >> 14, g_target.x >> 14, g_target.y >> 14, targetPedZ)) {
            Stop(I18n::Pick(L"Inaccesible", L"Unreachable"));
            return userControlBits;
        }
    }

    // 7. Advance waypoint if reached (tighter 0.45 tolerance on ramps/stairs so we stay centered!)
    while (g_wpIdx < g_path.size()) {
        double wx = g_path[g_wpIdx].x + 0.5;
        double wy = g_path[g_wpIdx].y + 0.5;
        double wd = std::sqrt((wx - pxd) * (wx - pxd) + (wy - pyd) * (wy - pyd));
        double tol = g_path[g_wpIdx].isSlope ? 0.45 : ((g_profile == Profile::Fast) ? 0.72 : 0.58);
        if (wd <= tol && std::abs(g_path[g_wpIdx].z - (pz >> 14)) <= 1) {
            g_wpIdx++;
            g_stuckRetries = 0;
        } else {
            break;
        }
    }

    // Aim point: next 3D waypoint, or exact target coordinates on final leg
    int32_t aimX = g_target.x;
    int32_t aimY = g_target.y;
    bool onSlopeWp = false;
    if (g_wpIdx < g_path.size()) {
        aimX = g_path[g_wpIdx].x * Gta2::FP_ONE + (Gta2::FP_ONE / 2);
        aimY = g_path[g_wpIdx].y * Gta2::FP_ONE + (Gta2::FP_ONE / 2);
        onSlopeWp = g_path[g_wpIdx].isSlope;
    }

    // 8. Compute exact compass steering
    constexpr double RAD2DEG = 180.0 / 3.14159265358979323846;
    double aimDx = (aimX - px) * Gta2::FP_INV;
    double aimDy = (aimY - py) * Gta2::FP_INV;
    double targetCompassDeg = NormalizeDeg360(std::atan2(aimDx, -aimDy) * RAD2DEG);
    double pedCompassDeg = SpriteRotToCompass(curRot);
    double compassErr = WrapDeg180(targetCompassDeg - pedCompassDeg);
    double absErr = std::fabs(compassErr);

    bool fastProf = (g_profile == Profile::Fast);
    uint32_t inject = 0;
    // Tighter alignment on ramps/stairs so ped never slips off stair edges; Fast keeps sprinting through gentle bends!
    double deadzone = onSlopeWp ? 9.0 : 12.0;
    double maxWalkErr = onSlopeWp ? (fastProf ? 52.0 : 45.0) : (fastProf ? 78.0 : 65.0);
    if (absErr > deadzone) {
        inject |= (compassErr > 0.0) ? Gta2::CTRL_RIGHT : Gta2::CTRL_LEFT;
    }
    if (absErr <= maxWalkErr) {
        inject |= Gta2::CTRL_UP;
    }

    // Fast profile proactive hurdle: vault over blocking cars directly ahead without waiting to stall!
    void* ignoreCar = (g_target.kind == Scanner::TargetKind::Vehicle) ? g_target.entityPtr : nullptr;
    if (fastProf && !onSlopeWp && (inject & Gta2::CTRL_UP) != 0 &&
        distToGoal > 1.8 && (now - g_lastProactiveJumpTick) >= 750 &&
        IsCarDirectlyAhead(pxd, pyd, pz >> 14, pedCompassDeg, ignoreCar)) {
        g_lastProactiveJumpTick = now;
        g_recoverBits = inject | Gta2::CTRL_HANDBRAKE;
        g_recoverUntilTick = now + 380;
        AccessLog::FormatA(AccessLog::Level::Debug, "AUTOWALK",
            "Fast profile proactive jump over vehicle ahead at (%.2f,%.2f,z=%d)", pxd, pyd, pz >> 14);
        return userControlBits | g_recoverBits;
    }

    // 9. Adaptive Stuck Detection & Anti-Loop Protection
    // Pause stuck timer while player holds CTRL_ATTACK with Auto-Aim actively tracking a target!
    DWORD dt = (now >= g_lastControlTick) ? (now - g_lastControlTick) : 0;
    g_lastControlTick = now;
    if ((userControlBits & Gta2::CTRL_ATTACK) != 0 && AutoAim::IsActivelyTracking()) {
        g_progressAnchorX = pxd;
        g_progressAnchorY = pyd;
        g_progressAnchorTick = now;
        g_walkingMsAccum = 0;
        return userControlBits | inject;
    }
    if ((inject & Gta2::CTRL_UP) != 0) {
        g_walkingMsAccum += std::min<DWORD>(dt, 100);
    }

    DWORD stuckWindowMs = fastProf ? 460 : 800;
    if (g_walkingMsAccum >= stuckWindowMs) {
        double moved = std::sqrt((pxd - g_progressAnchorX) * (pxd - g_progressAnchorX) +
                                 (pyd - g_progressAnchorY) * (pyd - g_progressAnchorY));
        g_progressAnchorX = pxd;
        g_progressAnchorY = pyd;
        g_progressAnchorTick = now;
        g_walkingMsAccum = 0;

        if (moved < 0.18) {
            g_stuckRetries++;
            g_totalStucksWithoutProgress++;
            AccessLog::FormatA(AccessLog::Level::Warn, "AUTOWALK",
                "Stuck #%d [%s] (totalNoProg=%d) at (%.2f,%.2f,z=%d), moved=%.3f (wp %u/%u)",
                g_stuckRetries, fastProf ? "Rapido" : "Normal", g_totalStucksWithoutProgress,
                pxd, pyd, pz >> 14, moved, static_cast<unsigned>(g_wpIdx), static_cast<unsigned>(g_path.size()));

            if (g_stuckRetries >= 5 || g_totalStucksWithoutProgress >= 8) {
                Stop(I18n::Pick(L"Inaccesible", L"Unreachable"));
                return userControlBits;
            }

            // Only attempt a direct forward hurdle on the VERY FIRST stuck without progress (or if a car is blocking).
            // If we already jumped and moved < 0.08, we are wedged against a solid wall corner -> back out instead!
            bool carBlocking = IsCarBlockingNear(pxd, pyd, pz >> 14, ignoreCar);
            if ((fastProf && g_totalStucksWithoutProgress == 1) ||
                (g_stuckRetries <= 2 && carBlocking)) {
                AccessLog::FormatA(AccessLog::Level::Info, "AUTOWALK",
                    "%s at (%.2f,%.2f,z=%d) -> jumping obstacle",
                    carBlocking ? "Car blocking passage" : "Fast hurdle", pxd, pyd, pz >> 14);
                g_recoverBits = Gta2::CTRL_UP | Gta2::CTRL_HANDBRAKE;
                g_recoverUntilTick = now + 420;
                return userControlBits | g_recoverBits;
            }

            // Mark the blocked tile ahead temporarily (prevents figure-8 loops)
            int aheadX = px >> 14;
            int aheadY = py >> 14;
            int aheadZ = pz >> 14;
            if (g_wpIdx < g_path.size()) {
                int stepDx = g_path[g_wpIdx].x - aheadX;
                int stepDy = g_path[g_wpIdx].y - aheadY;
                if (stepDx != 0) aheadX += (stepDx > 0 ? 1 : -1);
                if (stepDy != 0) aheadY += (stepDy > 0 ? 1 : -1);
                aheadZ = g_path[g_wpIdx].z;
                g_tempBlocks.Add(aheadX, aheadY, aheadZ, 20000, "AUTOWALK");
            }

            // Un-wedge maneuver: step backward & pivot away from the wall corner/lip!
            bool turnLeft = (g_totalStucksWithoutProgress % 2) != 0;
            if (moved < 0.08 || g_stuckRetries == 1 || g_stuckRetries == 3) {
                g_recoverBits = Gta2::CTRL_DOWN | (turnLeft ? Gta2::CTRL_LEFT : Gta2::CTRL_RIGHT);
                g_recoverUntilTick = now + 420;
            } else {
                g_recoverBits = Gta2::CTRL_UP | Gta2::CTRL_HANDBRAKE | (turnLeft ? Gta2::CTRL_LEFT : Gta2::CTRL_RIGHT);
                g_recoverUntilTick = now + 380;
            }

            if (!PlanPath3D(px >> 14, py >> 14, pz >> 14, g_target.x >> 14, g_target.y >> 14, targetPedZ)) {
                // If our temp obstacles sealed a narrow pocket, clear them and BACK OUT away from the corner
                // (never blindly jump straight back into the same corner wall!).
                if (!g_tempBlocks.Empty() && g_totalStucksWithoutProgress <= 5) {
                    g_tempBlocks.Clear();
                    if (PlanPath3D(px >> 14, py >> 14, pz >> 14, g_target.x >> 14, g_target.y >> 14, targetPedZ)) {
                        g_recoverBits = Gta2::CTRL_DOWN | (turnLeft ? Gta2::CTRL_LEFT : Gta2::CTRL_RIGHT);
                        g_recoverUntilTick = now + 460;
                        return userControlBits | g_recoverBits;
                    }
                }
                Stop(I18n::Pick(L"Inaccesible", L"Unreachable"));
                return userControlBits;
            }
            return userControlBits | g_recoverBits;
        } else {
            g_stuckRetries = 0;
        }
    }

    return userControlBits | inject;
}

} // namespace AutoWalk
