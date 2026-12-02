#pragma once

#include "game_api.h"
#include "logger.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace NavCommon {

constexpr double PI = 3.14159265358979323846;
constexpr double DEG2RAD = PI / 180.0;
constexpr double RAD2DEG = 180.0 / PI;

// Verified GTA 2 sprite angle constants (identical across all vehicles & peds):
// rot = 0..1439 quarter-degrees, rot=0 faces South (180 deg), CTRL_LEFT increases rot (CCW).
constexpr double kSpriteRotZeroCompass = 180.0;
constexpr double kSpriteRotToCompassSign = -1.0;

inline double NormalizeDeg360(double deg) {
    deg = std::fmod(deg, 360.0);
    if (deg < 0.0) deg += 360.0;
    return deg;
}

inline double WrapDeg180(double deg) {
    while (deg > 180.0)  deg -= 360.0;
    while (deg <= -180.0) deg += 360.0;
    return deg;
}

inline double SpriteRotToCompass(int16_t rot) {
    return NormalizeDeg360(kSpriteRotZeroCompass + kSpriteRotToCompassSign * (static_cast<double>(rot) * 0.25));
}

inline int16_t CompassToSpriteRot(double compassDeg) {
    double raw = (NormalizeDeg360(compassDeg) - kSpriteRotZeroCompass) * (4.0 * kSpriteRotToCompassSign);
    int r = static_cast<int>(std::llround(raw)) % 1440;
    if (r < 0) r += 1440;
    return static_cast<int16_t>(r);
}

inline double ClampD(double v, double lo, double hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

inline uint32_t PackTile3D(int tx, int ty, int tz) {
    return (static_cast<uint32_t>(tz & 0x7) << 16) |
           (static_cast<uint32_t>(ty & 0xFF) << 8) |
           static_cast<uint32_t>(tx & 0xFF);
}

// Expiring 3D temporary obstacle list shared by AutoWalk and AutoDrive
struct TempObstacleList {
    struct Entry {
        int x = 0;
        int y = 0;
        int z = 0;
        DWORD expireTick = 0;
    };

    std::vector<Entry> entries;

    void Clear() { entries.clear(); }
    bool Empty() const { return entries.empty(); }

    bool IsBlocked(int tx, int ty, int tz, DWORD now) const {
        for (const auto& tb : entries) {
            if (tb.x == tx && tb.y == ty && std::abs(tb.z - tz) <= 1 && now < tb.expireTick) return true;
        }
        return false;
    }

    void Prune(DWORD now) {
        entries.erase(
            std::remove_if(entries.begin(), entries.end(),
                           [now](const Entry& tb) { return now >= tb.expireTick; }),
            entries.end());
    }

    void Add(int tx, int ty, int tz, DWORD durationMs, const char* logTag) {
        DWORD exp = GetTickCount() + durationMs;
        for (auto& tb : entries) {
            if (tb.x == tx && tb.y == ty && std::abs(tb.z - tz) <= 1) {
                tb.expireTick = exp;
                return;
            }
        }
        entries.push_back({tx, ty, tz, exp});
        AccessLog::FormatA(AccessLog::Level::Debug, logTag,
            "Marked temp obstacle at (%d,%d,%d) for %lums", tx, ty, tz, durationMs);
    }
};

// Collect sorted 3D tile keys occupied by active vehicles (optionally including front/rear bumpers for foot routing).
inline void CollectCarOccupiedTiles(std::vector<uint32_t>& outPacked, void* ignoreCar, void* localCar, bool includeBumpers) {
    outPacked.clear();
    void* carMgr = Gta2::GetCarManager();
    if (!Gta2::IsPlausiblePtr(carMgr)) return;
    void* car = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(carMgr) + 0x04);
    int guard = 0;

    auto pushTile = [&](int tx, int ty, int tz) {
        if (tx >= 0 && tx < 256 && ty >= 0 && ty < 256 && tz >= 0 && tz < 8) {
            outPacked.push_back(PackTile3D(tx, ty, tz));
        }
    };

    while (Gta2::IsPlausiblePtr(car) && guard++ < 512) {
        if (car != ignoreCar && car != localCar) {
            int32_t cx = 0, cy = 0, cz = 0;
            int16_t rot = 0;
            if (Gta2::GetCarPosAndRot(car, cx, cy, cz, rot)) {
                int tz = cz >> 14;
                if (includeBumpers) {
                    double cxd = cx * Gta2::FP_INV;
                    double cyd = cy * Gta2::FP_INV;
                    double compRad = SpriteRotToCompass(rot) * DEG2RAD;
                    double fx = std::sin(compRad) * 0.80;
                    double fy = -std::cos(compRad) * 0.80;
                    pushTile(static_cast<int>(std::floor(cxd)), static_cast<int>(std::floor(cyd)), tz);
                    pushTile(static_cast<int>(std::floor(cxd + fx)), static_cast<int>(std::floor(cyd + fy)), tz);
                    pushTile(static_cast<int>(std::floor(cxd - fx)), static_cast<int>(std::floor(cyd - fy)), tz);
                } else {
                    pushTile(cx >> 14, cy >> 14, tz);
                }
            }
        }
        car = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(car) + 0x4C);
    }

    std::sort(outPacked.begin(), outPacked.end());
    outPacked.erase(std::unique(outPacked.begin(), outPacked.end()), outPacked.end());
}

inline bool HasCarOnTile(const std::vector<uint32_t>& sortedPacked, int tx, int ty, int tz) {
    return std::binary_search(sortedPacked.begin(), sortedPacked.end(), PackTile3D(tx, ty, tz));
}

} // namespace NavCommon
