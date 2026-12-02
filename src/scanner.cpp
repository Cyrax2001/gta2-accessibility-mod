#include "scanner.h"
#include "game_api.h"
#include "i18n.h"
#include "logger.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <queue>
#include <set>
#include <unordered_set>

namespace Scanner {

static Category g_category = Category::All;
static std::vector<SceneTarget> g_items;
static int g_selectedIdx = -1;
static uint32_t g_selectedStableId = 0;
static TargetKind g_selectedKind = TargetKind::Pickup;
static bool g_hasSelection = false;
static SceneTarget g_selectedTarget; // Persists across category browsing (Shift+, / Shift+.)

// Independent lock for the dedicated 'O' mission objective button so pressing 'O' + 'W'
// works seamlessly regardless of which scanner category (, / .) the user left selected,
// and tracks arrowSignature to distinguish recycled HudArrow slots across mission stages!
static bool g_hasLockedObjective = false;
static uint32_t g_lockedObjectiveStableId = 0;
static uint64_t g_lockedObjectiveSig = 0;

// Snapshot of active mission arrow signatures for zero-spam transition diagnostics
static uint64_t g_diagArrowSigs[17] = {};

// Fast cached 3D foot-reachability flood-fill (using GTA 2's native CanWalkStep3D!)
// Instantly detects items sealed off on unreachable rooftops, behind fences, or behind closed story gates.
struct ReachCache {
    int originX = -1;
    int originY = -1;
    int originZ = -1;
    DWORD timestamp = 0;
    int radius = 36;
    std::unordered_set<uint32_t> reachable; // packed (z << 16) | (y << 8) | x

    static uint32_t Pack(int x, int y, int z) {
        return (static_cast<uint32_t>(z & 0x7) << 16) |
               (static_cast<uint32_t>(y & 0xFF) << 8) |
               static_cast<uint32_t>(x & 0xFF);
    }

    void Clear() {
        originX = originY = originZ = -1;
        timestamp = 0;
        reachable.clear();
    }

    void EnsureUpdated(int sx, int sy, int sz) {
        DWORD now = GetTickCount();
        if (originX >= 0 &&
            std::abs(sx - originX) <= 2 &&
            std::abs(sy - originY) <= 2 &&
            sz == originZ &&
            (now - timestamp) < 2000) {
            return;
        }
        DWORD t0 = now;
        originX = sx; originY = sy; originZ = sz;
        timestamp = now;
        reachable.clear();
        reachable.reserve(4096);

        struct QNode { int x, y, z; };
        std::queue<QNode> q;
        uint32_t startK = Pack(sx, sy, sz);
        reachable.insert(startK);
        q.push({sx, sy, sz});

        static const int kOrtho[4][2] = { {0,-1}, {0,1}, {1,0}, {-1,0} };
        const int maxNodes = 4800;

        while (!q.empty() && static_cast<int>(reachable.size()) < maxNodes) {
            QNode cur = q.front();
            q.pop();
            for (int d = 0; d < 4; ++d) {
                int nx = cur.x + kOrtho[d][0];
                int ny = cur.y + kOrtho[d][1];
                if (std::abs(nx - sx) > radius || std::abs(ny - sy) > radius) continue;
                int nz = cur.z;
                uint8_t ngt = 0;
                bool nSlope = false;
                if (!Gta2::CanWalkStep3D(cur.x, cur.y, cur.z, kOrtho[d][0], kOrtho[d][1], nz, ngt, nSlope)) continue;
                uint32_t nk = Pack(nx, ny, nz);
                if (reachable.insert(nk).second) {
                    q.push({nx, ny, nz});
                }
            }
        }
        AccessLog::FormatA(AccessLog::Level::Debug, "REACH",
            "3D BFS from (%d,%d,%d): %u reachable tiles in %lums",
            sx, sy, sz, static_cast<unsigned>(reachable.size()), GetTickCount() - t0);
    }

    // Check if tile (tx, ty, tz) or any immediate adjacent tile (for cars/phones/booths) is foot-reachable
    bool IsReachable3D(int tx, int ty, int tz, bool allowAdjacent) const {
        if (originX < 0) return true;
        // Beyond our local BFS radius, assume reachable (long-distance routing handles it)
        if (std::abs(tx - originX) > radius - 2 || std::abs(ty - originY) > radius - 2) return true;

        auto checkTile = [&](int cx, int cy) -> bool {
            for (int dz = -1; dz <= 1; ++dz) {
                int cz = tz + dz;
                if (cz >= 1 && cz <= 7 && reachable.count(Pack(cx, cy, cz))) return true;
            }
            return false;
        };

        if (checkTile(tx, ty)) return true;
        if (allowAdjacent) {
            static const int kAdj[4][2] = { {1,0}, {-1,0}, {0,1}, {0,-1} };
            for (int i = 0; i < 4; ++i) {
                if (checkTile(tx + kAdj[i][0], ty + kAdj[i][1])) return true;
            }
        }
        return false;
    }
};

static ReachCache g_reachCache;

// ---------------------------------------------------------------------------
// Cached Multi-Rectangle Map Places (Barrios + Named Buildings / Stations)
// Parsed once per loaded map from GTA 2's native ZONE table.
// ---------------------------------------------------------------------------
struct TileRect {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;

    bool ContainsTile(int tx, int ty) const {
        return tx >= x && tx < x + w && ty >= y && ty < y + h;
    }

    bool ContainsWorld(double wx, double wy, double inset) const {
        double minX = static_cast<double>(x) + inset;
        double maxX = static_cast<double>(x + w) - inset;
        double minY = static_cast<double>(y) + inset;
        double maxY = static_cast<double>(y + h) - inset;
        if (minX > maxX) { minX = maxX = static_cast<double>(x) + static_cast<double>(w) * 0.5; }
        if (minY > maxY) { minY = maxY = static_cast<double>(y) + static_cast<double>(h) * 0.5; }
        return wx >= minX && wx <= maxX && wy >= minY && wy <= maxY;
    }

    void ClosestPoint(double px, double py, double inset, double& outX, double& outY) const {
        double minX = static_cast<double>(x) + inset;
        double maxX = static_cast<double>(x + w) - inset;
        double minY = static_cast<double>(y) + inset;
        double maxY = static_cast<double>(y + h) - inset;
        if (minX > maxX) { minX = maxX = static_cast<double>(x) + static_cast<double>(w) * 0.5; }
        if (minY > maxY) { minY = maxY = static_cast<double>(y) + static_cast<double>(h) * 0.5; }
        outX = (px < minX) ? minX : ((px > maxX) ? maxX : px);
        outY = (py < minY) ? minY : ((py > maxY) ? maxY : py);
    }

    int OverlapArea(const TileRect& o) const {
        int ix0 = std::max(x, o.x);
        int iy0 = std::max(y, o.y);
        int ix1 = std::min(x + w, o.x + o.w);
        int iy1 = std::min(y + h, o.y + o.h);
        if (ix1 <= ix0 || iy1 <= iy0) return 0;
        return (ix1 - ix0) * (iy1 - iy0);
    }

    int ChebyshevGap(const TileRect& o) const {
        int gx = 0;
        if (x + w < o.x) gx = o.x - (x + w);
        else if (o.x + o.w < x) gx = x - (o.x + o.w);
        int gy = 0;
        if (y + h < o.y) gy = o.y - (y + h);
        else if (o.y + o.h < y) gy = y - (o.y + o.h);
        return std::max(gx, gy);
    }
};

struct MapPlace {
    bool                  isBarrio = false;
    bool                  isExactPoint = false; // true for exact doorway triggers like "Guardar partida"
    uint8_t               zoneType = 0;
    std::string           key;
    std::wstring          name;
    std::vector<TileRect> rects;
    int                   totalArea = 0;
    int                   barrioIdx = -1; // For Buildings: index into g_places[0..g_barrioCount-1]
    int32_t               exactX = 0;
    int32_t               exactY = 0;
    int32_t               exactZ = 0;

    bool ContainsTile(int tx, int ty) const {
        for (const auto& r : rects) {
            if (r.ContainsTile(tx, ty)) return true;
        }
        return false;
    }

    bool ContainsWorld(double wx, double wy, double inset) const {
        for (const auto& r : rects) {
            if (r.ContainsWorld(wx, wy, inset)) return true;
        }
        return false;
    }

    double ClosestPoint(double px, double py, double inset, double& outX, double& outY) const {
        double bestD2 = 1e18;
        outX = px; outY = py;
        for (const auto& r : rects) {
            double useInset = inset;
            if (r.w < 6 || r.h < 6) {
                useInset = (r.w >= 2 && r.h >= 2) ? std::min(inset, 0.5) : 0.0;
            }
            double cx = 0.0, cy = 0.0;
            r.ClosestPoint(px, py, useInset, cx, cy);
            double dx = cx - px;
            double dy = cy - py;
            double d2 = dx * dx + dy * dy;
            if (d2 < bestD2) {
                bestD2 = d2;
                outX = cx;
                outY = cy;
            }
        }
        return std::sqrt(bestD2);
    }
};

static void* g_cachedMapPtr = nullptr;
static uint16_t g_cachedZoneCount = 0;
static std::vector<MapPlace> g_places;
static int g_barrioCount = 0;

static bool ContainsIgnoreCase(const std::string& hay, const char* needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0 || hay.size() < nlen) return false;
    for (size_t i = 0; i + nlen <= hay.size(); ++i) {
        if (_strnicmp(hay.c_str() + i, needle, nlen) == 0) return true;
    }
    return false;
}

static std::string ToLowerAscii(const std::string& s) {
    std::string out = s;
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

// Verified across all 3 GTA 2 cities (wil.gmp, ste.gmp, bil.gmp):
// District/Barrio GXT keys ALWAYS follow m01..m44!
static bool IsDistrictGxtKey(const std::string& raw) {
    return raw.size() == 3 &&
           (raw[0] == 'm' || raw[0] == 'M') &&
           std::isdigit(static_cast<unsigned char>(raw[1])) &&
           std::isdigit(static_cast<unsigned char>(raw[2]));
}

static const wchar_t* GangNameFromZoneStr(const std::string& s) {
    if (ContainsIgnoreCase(s, "zaib")) return L"Zaibatsu";
    if (ContainsIgnoreCase(s, "yaku")) return L"Yakuza";
    if (ContainsIgnoreCase(s, "loon")) return I18n::Pick(L"Piraos", L"Loonies");
    if (ContainsIgnoreCase(s, "redn")) return L"Rednecks";
    if (ContainsIgnoreCase(s, "scie")) return I18n::Pick(L"Cient\u00EDficos SRS", L"SRS Scientists");
    if (ContainsIgnoreCase(s, "kris")) return L"Hare Krishna";
    if (ContainsIgnoreCase(s, "russ")) return I18n::Pick(L"Mafia Rusa", L"Russian Mafia");
    return nullptr;
}

static int GetBarrioIndexAt(int tx, int ty);

static int ComputeBestBarrioForRects(const std::vector<TileRect>& rects) {
    if (g_barrioCount <= 0 || rects.empty()) return -1;
    int bestIdx = -1;
    int bestOverlap = 0;
    for (int bi = 0; bi < g_barrioCount; ++bi) {
        int ov = 0;
        for (const auto& br : g_places[static_cast<size_t>(bi)].rects) {
            for (const auto& r : rects) {
                ov += br.OverlapArea(r);
            }
        }
        if (ov > bestOverlap) {
            bestOverlap = ov;
            bestIdx = bi;
        }
    }
    if (bestIdx >= 0) return bestIdx;
    // Border/island landmarks outside m## (e.g. Prision Alma Mater, Isla loca, northern docks)
    return GetBarrioIndexAt(rects[0].x + rects[0].w / 2, rects[0].y + rects[0].h / 2);
}

static I18n::Lang g_cachedPlacesLang = I18n::Lang::Es;

static void EnsureMapPlacesBuilt() {
    void* map = Gta2::GetMap();
    uint16_t zCount = Gta2::GetMapZoneCount();
    I18n::Lang curLang = I18n::GetLang();
    if (!Gta2::IsPlausiblePtr(map) || zCount == 0) {
        g_places.clear();
        g_barrioCount = 0;
        g_cachedMapPtr = nullptr;
        g_cachedZoneCount = 0;
        return;
    }
    if (map == g_cachedMapPtr && zCount == g_cachedZoneCount && curLang == g_cachedPlacesLang && !g_places.empty()) {
        return;
    }

    g_cachedMapPtr = map;
    g_cachedZoneCount = zCount;
    g_cachedPlacesLang = curLang;
    g_places.clear();
    g_barrioCount = 0;

    // Collect gang territory zones (type 14) to enrich Barrios with turf info
    struct GangZoneEntry {
        const wchar_t* gangName;
        TileRect rect;
    };
    std::vector<GangZoneEntry> gangZones;

    struct RawBuilding {
        std::string  clusterKey;
        std::wstring displayName;
        uint8_t      ztype = 0;
        bool         isRestartHosp = false;
        bool         isExplicitHosp = false;
        bool         isExplicitPolice = false;
        TileRect     rect;
    };
    std::vector<RawBuilding> rawBuildings;
    std::map<std::string, size_t> barrioKeyToIdx;

    for (uint16_t i = 0; i < zCount; ++i) {
        Gta2::MapZone* z = Gta2::Fn_MapGetZoneByIndex(map, i);
        if (!Gta2::IsPlausiblePtr(z) || z->w == 0 || z->h == 0 || z->nameLen == 0 || z->nameLen > 48) continue;

        std::string raw(z->name, z->name + z->nameLen);
        std::string low = ToLowerAscii(raw);
        TileRect tr{ static_cast<int>(z->x), static_cast<int>(z->y), static_cast<int>(z->w), static_cast<int>(z->h) };

        if (z->type == 14) {
            const wchar_t* gn = GangNameFromZoneStr(low);
            if (gn) gangZones.push_back({gn, tr});
            continue;
        }

        // 1. Barrios: Type 1 (Navigation) OR Type 15 with m## district GXT key
        if (z->type == 1 || (z->type == 15 && IsDistrictGxtKey(raw))) {
            std::wstring gxt = Gta2::LookupGxtKey(raw.c_str());
            if (gxt.empty()) continue;
            auto it = barrioKeyToIdx.find(low);
            if (it == barrioKeyToIdx.end()) {
                MapPlace mp;
                mp.isBarrio = true;
                mp.zoneType = z->type;
                mp.key = low;
                mp.name = gxt;
                mp.rects.push_back(tr);
                mp.totalArea = tr.w * tr.h;
                barrioKeyToIdx[low] = g_places.size();
                g_places.push_back(std::move(mp));
            } else {
                MapPlace& mp = g_places[it->second];
                mp.rects.push_back(tr);
                mp.totalArea += tr.w * tr.h;
            }
            continue;
        }

        // 2. Named Landmarks & Interactive Map Zones (Buildings):
        if (z->type == 15) {
            if (_stricmp(raw.c_str(), "training_mission") == 0) {
                rawBuildings.push_back({"church_save", I18n::Pick(L"Iglesia", L"Church"), z->type, false, false, false, tr});
            } else {
                std::wstring gxt = Gta2::LookupGxtKey(raw.c_str());
                if (!gxt.empty()) {
                    bool isHosp = (low == "b24") || ContainsIgnoreCase(low, "hosp");
                    bool isPol = (low == "b09" || low == "b10" || low == "s04");
                    rawBuildings.push_back({low, gxt, z->type, false, isHosp, isPol, tr});
                }
            }
        } else if (z->type == 6) {
            // Walkable railway station passenger platform ONLY (never type 11/12/13 track triggers!)
            rawBuildings.push_back({"train_" + low, I18n::Pick(L"Estaci\u00F3n de tren", L"Train station"), z->type, false, false, false, tr});
        } else if (z->type == 7) {
            // Walkable city bus stop
            rawBuildings.push_back({"bus_" + low, I18n::Pick(L"Parada de autob\u00FAs", L"Bus stop"), z->type, false, false, false, tr});
        } else if (z->type == 16) {
            // Hospital respawn entrance
            rawBuildings.push_back({"hosp_restart_" + low, L"Hospital", z->type, true, false, false, tr});
        } else if (z->type == 10) {
            if (ContainsIgnoreCase(low, "policehq")) {
                rawBuildings.push_back({"policehq", I18n::Pick(L"Cuartel de polic\u00EDa", L"Police HQ"), z->type, false, false, false, tr});
            } else if (ContainsIgnoreCase(low, "policestation")) {
                rawBuildings.push_back({"policestation", I18n::Pick(L"Comisar\u00EDa", L"Police station"), z->type, false, false, false, tr});
            } else if (low == "bank") {
                rawBuildings.push_back({"bank", I18n::Pick(L"Banco", L"Bank"), z->type, false, false, false, tr});
            }
        }
    }

    g_barrioCount = static_cast<int>(g_places.size());

    // Tag Barrios that are predominantly controlled by a single gang (helps blind navigation across districts!)
    for (int bi = 0; bi < g_barrioCount; ++bi) {
        MapPlace& b = g_places[static_cast<size_t>(bi)];
        std::map<const wchar_t*, int> gangOverlap;
        for (const auto& gz : gangZones) {
            int ov = 0;
            for (const auto& br : b.rects) ov += br.OverlapArea(gz.rect);
            if (ov > 0) gangOverlap[gz.gangName] += ov;
        }
        const wchar_t* bestGang = nullptr;
        int bestOv = 0;
        for (const auto& kv : gangOverlap) {
            if (kv.second > bestOv) {
                bestOv = kv.second;
                bestGang = kv.first;
            }
        }
        if (bestGang && b.totalArea > 0 && (bestOv * 100 >= b.totalArea * 40)) {
            b.name += L", ";
            b.name += bestGang;
        }
    }

    // Collect explicit Hospital & Police centers so restart/type10 entries don't duplicate B24/B09/B10/s04
    std::vector<TileRect> explicitHospRects;
    std::vector<TileRect> explicitPoliceRects;
    for (const auto& rb : rawBuildings) {
        if (rb.isExplicitHosp) explicitHospRects.push_back(rb.rect);
        if (rb.isExplicitPolice) explicitPoliceRects.push_back(rb.rect);
    }

    // Spatial connected-component clustering of same-key building rects (gap <= 10 tiles merges multi-rect
    // campuses like Universidad/Cuartel Zaibatsu, while keeping distant Hospitals/Comisarias separate!)
    std::vector<bool> used(rawBuildings.size(), false);
    for (size_t i = 0; i < rawBuildings.size(); ++i) {
        if (used[i]) continue;
        const auto& seed = rawBuildings[i];

        if (seed.isRestartHosp) {
            bool dup = false;
            for (const auto& eh : explicitHospRects) {
                if (seed.rect.ChebyshevGap(eh) <= 16) { dup = true; break; }
            }
            if (dup) { used[i] = true; continue; }
        }
        if (seed.ztype == 10 && (seed.clusterKey == "policestation" || seed.clusterKey == "policehq")) {
            bool dup = false;
            for (const auto& ep : explicitPoliceRects) {
                if (seed.rect.ChebyshevGap(ep) <= 12) { dup = true; break; }
            }
            if (dup) { used[i] = true; continue; }
        }

        MapPlace mp;
        mp.isBarrio = false;
        mp.zoneType = seed.ztype;
        mp.key = seed.clusterKey;
        mp.name = seed.displayName;
        mp.rects.push_back(seed.rect);
        mp.totalArea = seed.rect.w * seed.rect.h;
        used[i] = true;

        bool grew = true;
        while (grew) {
            grew = false;
            for (size_t j = i + 1; j < rawBuildings.size(); ++j) {
                if (used[j] || rawBuildings[j].clusterKey != seed.clusterKey) continue;
                bool isClose = false;
                for (const auto& r : mp.rects) {
                    if (r.ChebyshevGap(rawBuildings[j].rect) <= 10) { isClose = true; break; }
                }
                if (isClose) {
                    mp.rects.push_back(rawBuildings[j].rect);
                    mp.totalArea += rawBuildings[j].rect.w * rawBuildings[j].rect.h;
                    used[j] = true;
                    grew = true;
                }
            }
        }

        mp.barrioIdx = ComputeBestBarrioForRects(mp.rects);
        g_places.push_back(std::move(mp));
    }

    // Extract exact "Guardar partida" (Jesus Saves) script triggers directly from gScriptManager (0x006644BC):
    // Verified in gta2.exe 0x00476200 & 0x0047FE80: ptrTable at +0x46C (6000 u16), dataBase at +0x334C, opcode 438 (0x1B6).
    // Works automatically in Downtown (159,137), Residential (113,123), Industrial (44.5,100.5) & custom maps!
    void* sm = *reinterpret_cast<void**>(0x006644BC);
    if (Gta2::IsPlausiblePtr(sm)) {
        const uint8_t* smBytes = reinterpret_cast<const uint8_t*>(sm);
        const uint16_t* ptrTable = reinterpret_cast<const uint16_t*>(smBytes + 0x46C);
        const uint8_t* dataBase = smBytes + 0x334C;
        std::set<uint32_t> seenSaveTiles;
        for (int idx = 0; idx < 6000; ++idx) {
            uint16_t off = ptrTable[idx];
            if (off == 0) continue;
            const uint8_t* cmd = dataBase + off;
            uint16_t op = *reinterpret_cast<const uint16_t*>(cmd + 2);
            if (op != 438) continue;
            int32_t sx = *reinterpret_cast<const int32_t*>(cmd + 0x0C);
            int32_t sy = *reinterpret_cast<const int32_t*>(cmd + 0x10);
            int32_t sz = *reinterpret_cast<const int32_t*>(cmd + 0x14);
            int stx = sx >> 14;
            int sty = sy >> 14;
            if (stx < 2 || stx >= 254 || sty < 2 || sty >= 254) continue;
            uint32_t tk = static_cast<uint32_t>((sty << 8) | stx);
            if (!seenSaveTiles.insert(tk).second) continue;

            MapPlace sp;
            sp.isBarrio = false;
            sp.isExactPoint = true;
            sp.zoneType = 250;
            sp.key = "save_game_trigger";
            sp.name = I18n::Pick(L"Guardar partida", L"Save game");
            sp.rects.push_back({stx, sty, 1, 1});
            sp.totalArea = 1;
            sp.barrioIdx = GetBarrioIndexAt(stx, sty);
            sp.exactX = sx;
            sp.exactY = sy;
            sp.exactZ = (sz > 0) ? sz : (2 * Gta2::FP_ONE);
            g_places.push_back(std::move(sp));
        }
    }

    // Disambiguate identical building names across the map (since Edificios is map-wide, include Barrio name!)
    std::map<std::wstring, std::vector<size_t>> globalNameGroups;
    std::map<std::pair<int, std::wstring>, std::vector<size_t>> sameBarrioGroups;
    for (size_t idx = static_cast<size_t>(g_barrioCount); idx < g_places.size(); ++idx) {
        globalNameGroups[g_places[idx].name].push_back(idx);
        sameBarrioGroups[{g_places[idx].barrioIdx, g_places[idx].name}].push_back(idx);
    }
    for (const auto& kv : sameBarrioGroups) {
        if (kv.second.size() > 1) {
            for (size_t k = 0; k < kv.second.size(); ++k) {
                wchar_t suf[16];
                swprintf_s(suf, L" %u", static_cast<unsigned>(k + 1));
                g_places[kv.second[k]].name += suf;
            }
        }
    }
    for (const auto& kv : globalNameGroups) {
        if (kv.second.size() > 1) {
            for (size_t idx : kv.second) {
                int bi = g_places[idx].barrioIdx;
                if (bi >= 0 && bi < g_barrioCount) {
                    const std::wstring& bn = g_places[static_cast<size_t>(bi)].name;
                    size_t comma = bn.find(L',');
                    g_places[idx].name += L", ";
                    g_places[idx].name += (comma != std::wstring::npos) ? bn.substr(0, comma) : bn;
                }
            }
        }
    }

    AccessLog::FormatA(AccessLog::Level::Info, "MAP",
        "Indexed %d barrios and %u buildings/landmarks from %u map zones.",
        g_barrioCount, static_cast<unsigned>(g_places.size() - static_cast<size_t>(g_barrioCount)),
        static_cast<unsigned>(zCount));
}

static int GetBarrioIndexAt(int tx, int ty) {
    EnsureMapPlacesBuilt();
    if (g_barrioCount <= 0) return -1;

    int bestIdx = -1;
    int bestArea = 999999;
    for (int i = 0; i < g_barrioCount; ++i) {
        const MapPlace& b = g_places[static_cast<size_t>(i)];
        if (b.ContainsTile(tx, ty) && b.totalArea < bestArea) {
            bestArea = b.totalArea;
            bestIdx = i;
        }
    }
    if (bestIdx >= 0) return bestIdx;

    // Fallback for ~2-5% border/dock/island strips: snap to nearest barrio edge
    double bestDist = 1e18;
    double dummyX = 0.0, dummyY = 0.0;
    for (int i = 0; i < g_barrioCount; ++i) {
        double d = g_places[static_cast<size_t>(i)].ClosestPoint(tx + 0.5, ty + 0.5, 0.0, dummyX, dummyY);
        if (d < bestDist) {
            bestDist = d;
            bestIdx = i;
        }
    }
    return bestIdx;
}

bool IsPointInsideTargetArea(const SceneTarget& target, double wx, double wy, double insetBlocks) {
    EnsureMapPlacesBuilt();
    if (target.areaPlaceId < 0 || static_cast<size_t>(target.areaPlaceId) >= g_places.size()) return false;
    return g_places[static_cast<size_t>(target.areaPlaceId)].ContainsWorld(wx, wy, insetBlocks);
}

bool ResolveNearestPointInArea(int32_t areaPlaceId, int playerTileX, int playerTileY, bool forVehicle,
                               int32_t& outX, int32_t& outY, int32_t& outZ) {
    EnsureMapPlacesBuilt();
    if (areaPlaceId < 0 || static_cast<size_t>(areaPlaceId) >= g_places.size()) return false;
    const MapPlace& mp = g_places[static_cast<size_t>(areaPlaceId)];
    if (mp.isExactPoint) {
        outX = mp.exactX;
        outY = mp.exactY;
        outZ = mp.exactZ;
        return true;
    }
    if (mp.rects.empty()) return false;

    double inset = mp.isBarrio ? 3.5 : 0.5;
    double nearX = 0.0, nearY = 0.0;
    mp.ClosestPoint(playerTileX + 0.5, playerTileY + 0.5, inset, nearX, nearY);
    int seedX = static_cast<int>(std::floor(nearX));
    int seedY = static_cast<int>(std::floor(nearY));

    auto evalTile = [&](int tx, int ty, bool requireInside, int& bestScore, int& bestX, int& bestY, int& bestZ) {
        if (tx < 2 || tx >= 254 || ty < 2 || ty >= 254) return;
        if (requireInside && !mp.ContainsTile(tx, ty)) return;
        int gz = 1;
        uint8_t gt = 0;
        Gta2::MapBlock* blk = nullptr;
        if (!Gta2::QueryWalkableTile(tx, ty, gz, gt, blk)) return;
        uint8_t slope = (blk->slopeType >> 2) & 0x3F;
        if (forVehicle && slope >= 41) return; // never aim a car at 45-deg stairs!

        // Train platforms (type 6) are genuinely elevated at gz=2 (pedZ=3), while gz>=3 (pedZ>=4..6)
        // is ALWAYS an unreachable station canopy roof! For all other places, prefer street level (gz<=1).
        int roofPen = 0;
        if (mp.zoneType == 6) {
            if (gz >= 3) roofPen = 700 + (gz - 2) * 350;
        } else {
            if (gz == 2)      roofPen = 120;
            else if (gz >= 3) roofPen = 700 + (gz - 2) * 350;
        }

        int distPen = (tx - seedX) * (tx - seedX) + (ty - seedY) * (ty - seedY);
        int surfacePen = 0;
        if (forVehicle || mp.isBarrio) {
            // For cars AND Barrio entrances, strongly prefer connected street tiles (gt==1)!
            surfacePen = (gt == 1) ? 0 : ((gt == 2) ? 28 : 45);
        } else {
            surfacePen = (gt == 2) ? 0 : ((gt == 1) ? 8 : 16);
        }
        int score = distPen * 4 + surfacePen + roofPen;
        if (score < bestScore) {
            bestScore = score;
            bestX = tx;
            bestY = ty;
            bestZ = gz + 1;
        }
    };

    int bestScore = 9999999;
    int bestX = seedX, bestY = seedY, bestZ = 2;
    // Pass 1: search strictly INSIDE the area's rectangles (up to 14 blocks) for a street-level tile
    for (int r = 0; r <= 14 && bestScore > 25; ++r) {
        for (int dy = -r; dy <= r; ++dy) {
            for (int dx = -r; dx <= r; ++dx) {
                if (std::abs(dx) != r && std::abs(dy) != r) continue;
                evalTile(seedX + dx, seedY + dy, true, bestScore, bestX, bestY, bestZ);
            }
        }
    }
    // Pass 2: if a solid building footprint only had high rooftops inside (bestScore >= 500),
    // snap to the closest street-level sidewalk/road right in front of the building!
    if (bestScore >= 500) {
        for (int r = 1; r <= 6; ++r) {
            for (int dy = -r; dy <= r; ++dy) {
                for (int dx = -r; dx <= r; ++dx) {
                    if (std::abs(dx) != r && std::abs(dy) != r) continue;
                    evalTile(seedX + dx, seedY + dy, false, bestScore, bestX, bestY, bestZ);
                }
            }
            if (bestScore < 180) break;
        }
    }

    outX = bestX * Gta2::FP_ONE + (Gta2::FP_ONE / 2);
    outY = bestY * Gta2::FP_ONE + (Gta2::FP_ONE / 2);
    outZ = bestZ * Gta2::FP_ONE;
    return true;
}

const wchar_t* GetCategoryName(Category cat) {
    switch (cat) {
        case Category::All:           return I18n::Pick(L"Todos", L"All");
        case Category::Objectives:    return I18n::Pick(L"Objetivos", L"Objectives");
        case Category::Phones:        return I18n::Pick(L"Tel\u00E9fonos", L"Phones");
        case Category::Pickups:       return I18n::Pick(L"Armas y objetos", L"Weapons and pickups");
        case Category::Vehicles:      return I18n::Pick(L"Veh\u00EDculos", L"Vehicles");
        case Category::Peds:          return I18n::Pick(L"Peatones", L"Pedestrians");
        case Category::Buildings:     return I18n::Pick(L"Edificios", L"Buildings");
        case Category::Neighborhoods: return I18n::Pick(L"Barrios", L"Districts");
        default:                      return I18n::Pick(L"Desconocido", L"Unknown");
    }
}

void Reset() {
    g_items.clear();
    g_selectedIdx = -1;
    g_selectedStableId = 0;
    g_hasSelection = false;
    g_selectedTarget = SceneTarget{};
    g_hasLockedObjective = false;
    g_lockedObjectiveStableId = 0;
    g_lockedObjectiveSig = 0;
    memset(g_diagArrowSigs, 0, sizeof(g_diagArrowSigs));
    g_reachCache.Clear();
    g_places.clear();
    g_barrioCount = 0;
    g_cachedMapPtr = nullptr;
    g_cachedZoneCount = 0;
}

static bool ClassifyObjectModel(int32_t m, TargetKind& outKind, std::wstring& outName, double& outRadius) {
    // 1. Mission Phones (EXACT enum verified from gta2.exe disassembly 0x00489240..0x0048941D):
    // 163=PHONE (idle), 164=RINGING_PHONE (active info/church!), 174/182/183=DEAD_PHONE,
    // 176=RED_PHONE (idle),    177=RED_PHONE_RINGING    (hard, respect >= +4 / 80)
    // 178=YELLOW_PHONE (idle), 179=YELLOW_PHONE_RINGING (medium, respect >= +2 / 40)
    // 180=GREEN_PHONE (idle),  181=GREEN_PHONE_RINGING  (easy, respect >= 0)
    // 186..191 = animated/answered variants
    if (m == 174 || m == 182 || m == 183) return false; // dead phones
    if (m == 164 || m == 177 || m == 179 || m == 181 ||
        m == 176 || m == 178 || m == 180) {
        outKind = TargetKind::Phone;
        outRadius = 0.35; // tight enough to auto-answer phone on arrival!
        if (m == 180 || m == 181)      outName = I18n::Pick(L"Misi\u00F3n verde", L"Green mission");
        else if (m == 178 || m == 179) outName = I18n::Pick(L"Misi\u00F3n amarilla", L"Yellow mission");
        else if (m == 176 || m == 177) outName = I18n::Pick(L"Misi\u00F3n roja", L"Red mission");
        else                           outName = I18n::Pick(L"Tel\u00E9fono", L"Phone");
        return true;
    }

    // 2. Collectibles / Weapons / Powerups:
    // Generator pickups use modelId 64..108 (+136 -> 200..244); direct pickups use 200..244 -> GXT c00..c44
    int32_t normalized = (m >= 64 && m <= 108) ? (m + 136) : m;
    if (normalized >= 200 && normalized <= 244) {
        int cIdx = normalized - 200;
        char key[16];
        snprintf(key, sizeof(key), "c%02d", cIdx);
        std::wstring gxtName = Gta2::LookupGxtKey(key);
        if (gxtName.empty() || gxtName == L"na") return false;
        outKind = TargetKind::Pickup;
        outName = gxtName;
        // Tight arrival radius so ped walks right onto the pickup center and collects it automatically
        outRadius = 0.25;
        return true;
    }

    // 3. Special interactive objects
    switch (m) {
        case 175: outKind = TargetKind::Pickup; outName = I18n::Pick(L"Malet\u00EDn", L"Briefcase"); outRadius = 0.25; return true;
        case 249: outKind = TargetKind::Pickup; outName = I18n::Pick(L"Frenes\u00ED mortal", L"Kill Frenzy"); outRadius = 0.28; return true;
        case 266: outKind = TargetKind::Pickup; outName = I18n::Pick(L"Ficha GTA2", L"GTA2 Token"); outRadius = 0.25; return true;
        case 257: outKind = TargetKind::Pickup; outName = I18n::Pick(L"Caja", L"Crate"); outRadius = 0.70; return true;
        default: break;
    }
    return false;
}

// Classify live interactive vehicle facilities in gObjectPool (verified gta2.exe 0x004293F5 & 0x00420760):
// - modelId 130 (0x82): Car Shop; obj+0x26 byte: 0xFA=Machine Guns, 0xFB=Oil Slick, 0xFC=Mines, 0xFE=Bomb, else Respray
// - modelId 137 (0x89): Car Crane pickup point (gCraneManager 0x5E747C)
// - modelId 143 (0x8F): Car Crusher (gCrusherManager 0x5E7D70)
static bool ClassifyFacilityObject(const uint8_t* obj, int32_t modelId, std::wstring& outName, double& outRadius) {
    if (modelId == 130) {
        uint8_t shopByte = obj[0x26];
        switch (shopByte) {
            case 0xFA: outName = I18n::Pick(L"Taller de ametralladoras", L"Machine gun shop"); break;
            case 0xFB: outName = I18n::Pick(L"Taller de aceite", L"Oil slick shop"); break;
            case 0xFC: outName = I18n::Pick(L"Taller de minas", L"Mine shop"); break;
            case 0xFE: outName = I18n::Pick(L"Taller de bombas", L"Bomb shop"); break;
            default:   outName = I18n::Pick(L"Taller de pintura", L"Respray shop"); break;
        }
        outRadius = 1.0;
        return true;
    }
    if (modelId == 137) {
        outName = I18n::Pick(L"Gr\u00FAa", L"Crane");
        outRadius = 1.6;
        return true;
    }
    if (modelId == 143) {
        outName = I18n::Pick(L"Desguace", L"Crusher");
        outRadius = 1.6;
        return true;
    }
    return false;
}

// Identify the most intuitive Gang name or District/Landmark name at map tile (tx, ty)
// Used to give crystal-clear labels in "Objetivos" and "Teléfonos" (e.g. "Teléfono Zaibatsu", "Objetivo Funabashi")!
static std::wstring IdentifyPlaceOrGangAt(int tx, int ty) {
    void* map = Gta2::GetMap();
    uint16_t zCount = Gta2::GetMapZoneCount();
    if (!Gta2::IsPlausiblePtr(map) || zCount == 0) return L"";

    auto matchGangKeyword = [](const std::string& s) -> const wchar_t* {
        if (ContainsIgnoreCase(s, "zaib") || ContainsIgnoreCase(s, "zarelli") || ContainsIgnoreCase(s, "omnitron")) return L"Zaibatsu";
        if (ContainsIgnoreCase(s, "loon") || ContainsIgnoreCase(s, "fruitbat") || ContainsIgnoreCase(s, "sunny") || ContainsIgnoreCase(s, "pira")) return I18n::Pick(L"Piraos", L"Loonies");
        if (ContainsIgnoreCase(s, "yaku") || ContainsIgnoreCase(s, "funabashi") || ContainsIgnoreCase(s, "shiroto") || ContainsIgnoreCase(s, "ukita")) return L"Yakuza";
        if (ContainsIgnoreCase(s, "redneck") || ContainsIgnoreCase(s, "mobile") || ContainsIgnoreCase(s, "gunters")) return L"Rednecks";
        if (ContainsIgnoreCase(s, "sci") || ContainsIgnoreCase(s, "srs") || ContainsIgnoreCase(s, "dominatrix")) return I18n::Pick(L"Cient\u00EDficos SRS", L"SRS Scientists");
        if (ContainsIgnoreCase(s, "krish") || ContainsIgnoreCase(s, "vedic")) return L"Hare Krishna";
        if (ContainsIgnoreCase(s, "russ") || ContainsIgnoreCase(s, "lubyanka") || ContainsIgnoreCase(s, "pravda")) return I18n::Pick(L"Mafia Rusa", L"Russian Mafia");
        if (ContainsIgnoreCase(s, "jesus") || ContainsIgnoreCase(s, "church") || ContainsIgnoreCase(s, "training")) return I18n::Pick(L"Iglesia", L"Church");
        return nullptr;
    };

    std::wstring gangMatch;
    std::wstring districtMatch;
    int bestGangArea = 999999;
    int bestDistArea = 999999;

    for (uint16_t i = 0; i < zCount; ++i) {
        Gta2::MapZone* z = Gta2::Fn_MapGetZoneByIndex(map, i);
        if (!Gta2::IsPlausiblePtr(z) || z->w == 0 || z->h == 0 || z->nameLen == 0 || z->nameLen > 48) continue;
        if (tx < z->x || tx >= z->x + z->w || ty < z->y || ty >= z->y + z->h) continue;

        std::string raw(z->name, z->name + z->nameLen);
        int area = static_cast<int>(z->w) * static_cast<int>(z->h);

        // 1. Check gang territory / iconic landmark first
        const wchar_t* gk = matchGangKeyword(raw);
        if (gk && area < bestGangArea) {
            bestGangArea = area;
            gangMatch = gk;
        }
        // 2. Also capture translated district/zone GXT name
        std::wstring gxt = Gta2::LookupGxtKey(raw.c_str());
        if (!gxt.empty() && area < bestDistArea) {
            bestDistArea = area;
            districtMatch = gxt;
        }
    }

    if (!gangMatch.empty()) return gangMatch;
    if (!districtMatch.empty()) return districtMatch;
    return L"";
}

// Look up player's live respect (-100..+100) for a gang name (returns -101 if gang not found)
static int GetRespectForGangName(const std::wstring& gangName) {
    if (gangName.empty()) return -101;
    void* localPlayer = Gta2::GetLocalPlayer();
    void* gangMgr = Gta2::GetGangManager();
    if (!Gta2::IsPlausiblePtr(localPlayer) || !Gta2::IsPlausiblePtr(gangMgr)) return -101;
    uint8_t pid = Gta2::Fn_PlayerGetId(localPlayer);
    uint8_t* base = reinterpret_cast<uint8_t*>(gangMgr);
    for (int i = 0; i < 10; ++i) {
        uint8_t* gang = base + i * 0x144;
        if (gang[0] == 0) continue;
        const wchar_t* gn = Gta2::GetGangName(gang[0x138]);
        if (gn && gangName == gn) {
            return static_cast<int>(*reinterpret_cast<int8_t*>(gang + 0x11C + pid));
        }
    }
    return -101;
}

static std::wstring DescribePed(const void* ped, int32_t occ, bool hasCar) {
    // 1. Exact gang affiliation via GangManager (ped+0x274) or active-district remap
    uint8_t gangIcon = Gta2::GetPedGangIconId(ped);
    if (gangIcon >= 1 && gangIcon <= 7) {
        const wchar_t* gname = nullptr;
        switch (gangIcon) {
            case 1: gname = I18n::Pick(L"Pirao", L"Loonie"); break;
            case 2: gname = L"Yakuza"; break;
            case 3: gname = L"Zaibatsu"; break;
            case 4: gname = L"Redneck"; break;
            case 5: gname = I18n::Pick(L"Cient\u00EDfico SRS", L"SRS Scientist"); break;
            case 6: gname = L"Hare Krishna"; break;
            case 7: gname = I18n::Pick(L"Mafia Rusa", L"Russian Mafia"); break;
        }
        if (gname) {
            if (!hasCar) return std::wstring(gname);
            return I18n::IsEnglish()
                ? (std::wstring(gname) + L" driver")
                : (std::wstring(L"Conductor ") + gname);
        }
    }

    // 2. Law enforcement (verified in gta2.exe 0x004331E0: occ 0x17..0x1B & 0x25, remap 0..3)
    int8_t remap = Gta2::GetPedRemap(ped);
    if (occ == 0x18 || occ == 0x17 || occ == 0x25 || remap == 0) {
        return hasCar ? I18n::Pick(L"Conductor polic\u00EDa", L"Police driver")
                      : I18n::Pick(L"Polic\u00EDa", L"Police");
    }
    if (occ == 0x19 || remap == 1) {
        return hasCar ? I18n::Pick(L"Conductor SWAT", L"SWAT driver") : L"SWAT";
    }
    if (occ == 0x1A || remap == 2) {
        return hasCar ? I18n::Pick(L"Conductor FBI", L"FBI driver") : L"FBI";
    }
    if (occ == 0x1B || remap == 3) {
        return hasCar ? I18n::Pick(L"Conductor militar", L"Army driver")
                      : I18n::Pick(L"Militar", L"Soldier");
    }

    if (hasCar) return I18n::Pick(L"Conductor", L"Driver");

    // 3. Special roles, guards & armed NPCs
    switch (occ) {
        case 0:    return I18n::Pick(L"Jugador", L"Player");
        case 0x0E: return I18n::Pick(L"Ladr\u00F3n", L"Mugger");
        case 0x0F: return I18n::Pick(L"Ladr\u00F3n de coches", L"Car thief");
        case 0x1C:
        case 0x1D:
        case 0x1E: return I18n::Pick(L"Guardia", L"Guard");
        case 0x1F:
        case 0x20:
        case 0x21: return I18n::Pick(L"Enemigo", L"Enemy");
        case 0x22: return I18n::Pick(L"M\u00E9dico", L"Medic");
        case 0x23: return I18n::Pick(L"Bombero", L"Firefighter");
        case 0x29: return L"Elvis";
        default: break;
    }
    if (occ != 3 && Gta2::PedHasWeapon(ped)) {
        return I18n::Pick(L"Enemigo armado", L"Armed enemy");
    }
    return I18n::Pick(L"Peat\u00F3n", L"Pedestrian");
}

static bool CategoryAccepts(Category cat, TargetKind kind) {
    switch (cat) {
        case Category::All:           return kind != TargetKind::Neighborhood;
        case Category::Objectives:    return kind == TargetKind::Arrow;
        case Category::Phones:        return kind == TargetKind::Phone;
        case Category::Pickups:       return kind == TargetKind::Pickup;
        case Category::Vehicles:      return kind == TargetKind::Vehicle;
        case Category::Peds:          return kind == TargetKind::Ped;
        case Category::Buildings:     return kind == TargetKind::Building;
        case Category::Neighborhoods: return kind == TargetKind::Neighborhood;
        default:                      return true;
    }
}

// Compute an exact target signature for a live ArrowTarget* so recycled HudArrow slots
// (same slotIdx reused for a new ped/car/object/waypoint) are ALWAYS detected as a new objective!
static uint64_t ComputeArrowSignature(const uint8_t* ts, uint32_t ttype, int32_t ax, int32_t ay, int32_t az) {
    uint32_t payload = 0;
    if (ttype == 2) {
        payload = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(ts + 0x00)));
    } else if (ttype == 3) {
        payload = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(ts + 0x04)));
    } else if (ttype == 4) {
        payload = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(ts + 0x08)));
    } else if (ttype == 6) {
        payload = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(ts + 0x0C)));
    } else {
        payload = static_cast<uint32_t>(((ax >> 14) & 0xFF) | (((ay >> 14) & 0xFF) << 8) | (((az >> 14) & 0xF) << 16));
    }
    return (static_cast<uint64_t>(ttype) << 32) | static_cast<uint64_t>(payload);
}

// Exact native HudArrow reader (verified gta2.exe v9.60 0x4C7CF0, 0x4CA770, 0x4CA860):
// - arrow + 0x28 (void* gangPtr): NULL => 100% mission script arrow (POINT_ARROW_AT), non-NULL => gang phone/info arrow
// - arrow + 0x2D: visible/active flag; arrow + 0x2E: slot allocated flag
// - arrow + 0x78: active ArrowTarget* (0x24 bytes):
//     +0x00 Ped*, +0x04 Car*, +0x08 Object*, +0x0C Player*
//     +0x10 targetType (0=inactive, 1=coord, 2=ped, 3=car, 4=object, 5=gang info, 6=player)
//     +0x14 x, +0x18 y, +0x1C z (exact live 3D fixed-point position!)
static bool BuildArrowTarget(int slotIdx, uint8_t* arrow, int32_t px, int32_t py, int32_t pz,
                             bool includeMissionPrefix, SceneTarget& outTarget) {
    if (!arrow[0x2E] || !arrow[0x2D]) return false;

    void* tsPtr = *reinterpret_cast<void**>(arrow + 0x78);
    if (!Gta2::IsPlausiblePtr(tsPtr)) return false;
    uint8_t* ts = reinterpret_cast<uint8_t*>(tsPtr);

    uint32_t ttype = *reinterpret_cast<uint32_t*>(ts + 0x10);
    if (ttype == 0) return false;

    int32_t ax = *reinterpret_cast<int32_t*>(ts + 0x14);
    int32_t ay = *reinterpret_cast<int32_t*>(ts + 0x18);
    int32_t az = *reinterpret_cast<int32_t*>(ts + 0x1C);
    if (ax == 0 && ay == 0) return false;

    void* gangPtr = *reinterpret_cast<void**>(arrow + 0x28);
    bool isMission = (gangPtr == nullptr);

    // Use real 3D Z from ArrowTarget when available; fall back to walkable ground Z otherwise
    int32_t arrowZ = az;
    if (arrowZ <= 0) {
        int gz = (pz >> 14) - 1;
        uint8_t gt = 0;
        Gta2::MapBlock* blk = nullptr;
        arrowZ = pz;
        if (Gta2::QueryWalkableTile(ax >> 14, ay >> 14, gz, gt, blk, -1)) {
            arrowZ = (gz + 1) * Gta2::FP_ONE;
        }
    }

    double dx = (ax - px) * Gta2::FP_INV;
    double dy = (ay - py) * Gta2::FP_INV;
    double dist = std::sqrt(dx * dx + dy * dy);

    std::wstring loc = IdentifyPlaceOrGangAt(ax >> 14, ay >> 14);
    std::wstring label;
    double arrowRadius = 0.85;

    if (isMission) {
        std::wstring baseLabel;
        if (ttype == 3) {
            void* targetCar = *reinterpret_cast<void**>(ts + 0x04);
            if (Gta2::IsPlausiblePtr(targetCar)) {
                std::wstring cname = Gta2::DecodeGta2Text(Gta2::Fn_CarGetName(targetCar));
                void* driver = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(targetCar) + 0x54);
                bool occupied = Gta2::IsPlausiblePtr(driver);
                if (!cname.empty()) {
                    baseLabel = cname + (occupied ? I18n::Pick(L" ocupado", L" occupied")
                                                  : I18n::Pick(L" vac\u00EDo", L" empty"));
                } else {
                    baseLabel = occupied ? I18n::Pick(L"Veh\u00EDculo ocupado", L"Occupied vehicle")
                                         : I18n::Pick(L"Veh\u00EDculo vac\u00EDo", L"Empty vehicle");
                }
            } else {
                baseLabel = loc.empty() ? I18n::Pick(L"Veh\u00EDculo", L"Vehicle") : loc;
            }
            arrowRadius = 0.95; // close enough to board mission car directly without false "Ya estás ahí"
        } else if (ttype == 2) {
            void* targetPed = *reinterpret_cast<void**>(ts + 0x00);
            if (Gta2::IsPlausiblePtr(targetPed)) {
                int32_t occ = Gta2::GetPedOccupation(targetPed);
                bool inCar = (Gta2::GetPedCar(targetPed) != nullptr);
                baseLabel = DescribePed(targetPed, occ, inCar);
            } else {
                baseLabel = I18n::Pick(L"Peat\u00F3n", L"Pedestrian");
            }
            arrowRadius = 0.50; // close enough to trigger NPC mission deliveries/meetings on first arrival!
        } else if (ttype == 4) {
            void* targetObj = *reinterpret_cast<void**>(ts + 0x08);
            if (Gta2::IsPlausiblePtr(targetObj)) {
                int32_t objModel = *reinterpret_cast<int32_t*>(reinterpret_cast<uint8_t*>(targetObj) + 0x18);
                TargetKind dummyKind = TargetKind::Pickup;
                std::wstring objName;
                double dummyRad = 0.5;
                if (ClassifyObjectModel(objModel, dummyKind, objName, dummyRad) && !objName.empty()) {
                    baseLabel = objName;
                } else {
                    baseLabel = loc.empty() ? I18n::Pick(L"Objeto", L"Object")
                                            : (std::wstring(I18n::Pick(L"Objeto en ", L"Object at ")) + loc);
                }
            } else {
                baseLabel = loc.empty() ? I18n::Pick(L"Objeto", L"Object")
                                        : (std::wstring(I18n::Pick(L"Objeto en ", L"Object at ")) + loc);
            }
            arrowRadius = 0.70;
        } else {
            // ttype == 1 (static 3D waypoint) or 6 (Player*)
            baseLabel = loc.empty() ? I18n::Pick(L"Objetivo", L"Objective") : loc;
            arrowRadius = 0.90;
        }

        const wchar_t* objWord = I18n::Pick(L"Objetivo", L"Objective");
        if (includeMissionPrefix && baseLabel != objWord) {
            label = std::wstring(objWord) + L" " + baseLabel;
        } else {
            label = baseLabel;
        }
    } else {
        // Gang phone or gang info arrow (gangPtr != NULL)
        const wchar_t* churchWord = I18n::Pick(L"Iglesia", L"Church");
        if (ttype == 4) {
            label = loc.empty() ? I18n::Pick(L"Misi\u00F3n", L"Mission")
                                : (std::wstring(I18n::Pick(L"Misi\u00F3n ", L"Mission ")) + loc);
        } else if (ttype == 5) {
            label = (loc == churchWord) ? I18n::Pick(L"Tel\u00E9fono Iglesia", L"Church phone")
                                        : (loc.empty() ? L"Info" : (L"Info " + loc));
        } else {
            label = loc.empty() ? I18n::Pick(L"Tel\u00E9fono", L"Phone")
                                : (std::wstring(I18n::Pick(L"Tel\u00E9fono ", L"Phone ")) + loc);
        }
        arrowRadius = 0.35; // tight enough to answer gang mission booth automatically!
    }

    outTarget.kind = TargetKind::Arrow;
    outTarget.entityPtr = arrow;
    outTarget.stableId = 0x10000000u + static_cast<uint32_t>(slotIdx);
    outTarget.arrowSignature = ComputeArrowSignature(ts, ttype, ax, ay, arrowZ);
    outTarget.modelId = static_cast<int32_t>(ttype);
    outTarget.isMissionArrow = isMission;
    outTarget.x = ax;
    outTarget.y = ay;
    outTarget.z = arrowZ;
    outTarget.distBlocks = dist;
    outTarget.arriveRadius = arrowRadius;
    outTarget.name = label;
    return true;
}

static void CollectActiveMissionArrows(std::vector<SceneTarget>& outArrows, bool includePrefix) {
    outArrows.clear();
    void* localPed = Gta2::GetLocalPed();
    void* hud = Gta2::GetHud();
    if (!localPed || !Gta2::IsPlausiblePtr(hud)) return;

    int32_t px = 0, py = 0, pz = 0;
    Gta2::GetPedPos(localPed, px, py, pz);

    uint8_t* arrowsBase = reinterpret_cast<uint8_t*>(hud) + 0x1F18;
    for (int i = 0; i < 17; ++i) {
        uint8_t* arrow = arrowsBase + i * 0x7C;
        if (*reinterpret_cast<void**>(arrow + 0x28) != nullptr) continue; // skip gang phones/info
        SceneTarget st;
        if (BuildArrowTarget(i, arrow, px, py, pz, includePrefix, st)) {
            outArrows.push_back(st);
        }
    }

    std::sort(outArrows.begin(), outArrows.end(), [](const SceneTarget& a, const SceneTarget& b) {
        return a.distBlocks < b.distBlocks;
    });
}

static void ScanScene(Category cat, std::vector<SceneTarget>& outList) {
    outList.clear();

    void* localPed = Gta2::GetLocalPed();
    if (!localPed) return;
    void* localCar = Gta2::GetPedCar(localPed);

    int32_t px = 0, py = 0, pz = 0;
    Gta2::GetPedPos(localPed, px, py, pz);
    double pxd = px * Gta2::FP_INV;
    double pyd = py * Gta2::FP_INV;
    int pedTileX = px >> 14;
    int pedTileY = py >> 14;
    int pedTileZ = pz >> 14;

    // Ensure cached map Barrios/Buildings are built (all categories are now map-wide!)
    EnsureMapPlacesBuilt();

    // Update cached 3D foot-reachability flood-fill when on foot
    bool checkReach = (localCar == nullptr && pedTileZ >= 1 && pedTileZ <= 7);
    if (checkReach) {
        g_reachCache.EnsureUpdated(pedTileX, pedTileY, pedTileZ);
    }

    auto calcDist = [&](int32_t tx, int32_t ty) -> double {
        double dx = tx * Gta2::FP_INV - pxd;
        double dy = ty * Gta2::FP_INV - pyd;
        return std::sqrt(dx * dx + dy * dy);
    };

    // Single pass over all 17 HUD arrows (gHud + 0x1F18):
    // Builds live arrow targets once, detects active missions (gangPtr == NULL), and collects active gang phone positions.
    std::vector<SceneTarget> allArrows;
    std::vector<std::pair<double, double>> activePhoneArrows;
    bool hasActiveMissionArrow = false;
    {
        void* hud = Gta2::GetHud();
        if (Gta2::IsPlausiblePtr(hud)) {
            uint8_t* arrowsBase = reinterpret_cast<uint8_t*>(hud) + 0x1F18;
            for (int i = 0; i < 17; ++i) {
                SceneTarget st;
                if (!BuildArrowTarget(i, arrowsBase + i * 0x7C, px, py, pz, true, st)) continue;
                if (st.isMissionArrow) {
                    hasActiveMissionArrow = true;
                } else if (st.modelId == 4 || st.modelId == 5) {
                    activePhoneArrows.push_back({st.x * Gta2::FP_INV, st.y * Gta2::FP_INV});
                }
                allArrows.push_back(std::move(st));
            }
        }
    }

    auto hasActivePhoneArrowNear = [&](double ox, double oy) -> bool {
        for (const auto& ap : activePhoneArrows) {
            double dx = ox - ap.first, dy = oy - ap.second;
            if (dx * dx + dy * dy <= 16.0) return true; // within 4 blocks
        }
        return false;
    };

    int filteredLockedPhones = 0;
    int filteredLockedCars = 0;
    int filteredUnreachable = 0;

    // 1. Map Objects: Phones, Pickups/Weapons, and Interactive Vehicle Facilities (CarShops, Cranes, Crushers)
    std::vector<std::pair<double, double>> physicalPhoneCoords;
    std::vector<SceneTarget> facilityObjects;
    bool wantPhones = CategoryAccepts(cat, TargetKind::Phone);
    bool wantPickups = CategoryAccepts(cat, TargetKind::Pickup);
    bool wantBuildings = CategoryAccepts(cat, TargetKind::Building);

    if (wantPhones || wantPickups || wantBuildings) {
        void* objPool = Gta2::GetObjectPool();
        if (Gta2::IsPlausiblePtr(objPool)) {
            // 1a. Static Pool 2 interactive facilities (Car Shops 130, Cranes 137, Crushers 143):
            // Verified gta2.exe 0x00483F10 & 0x00484E71: gObjectPool+0x08 holds 3825 (0xEF1) MapObjects of 0x2C bytes;
            // Pool 2 permanent world objects have poolState (+0x20) == 2 and are NOT linked into [gObjectPool+0x04]!
            if (wantBuildings) {
                uint8_t* poolArray = reinterpret_cast<uint8_t*>(objPool) + 0x08;
                for (int i = 0; i < 0xEF1; ++i) {
                    uint8_t* o = poolArray + static_cast<size_t>(i) * 0x2C;
                    int32_t poolState = *reinterpret_cast<int32_t*>(o + 0x20);
                    if (poolState != 1 && poolState != 2) continue;
                    void* spr = *reinterpret_cast<void**>(o + 0x04);
                    if (!Gta2::IsPlausiblePtr(spr)) continue;
                    int32_t modelId = *reinterpret_cast<int32_t*>(o + 0x18);
                    std::wstring facName;
                    double facRadius = 1.2;
                    if (!ClassifyFacilityObject(o, modelId, facName, facRadius)) continue;

                    int32_t ox = 0, oy = 0, oz = 0;
                    int16_t rot = 0;
                    Gta2::GetSpritePosAndRot(spr, ox, oy, oz, rot);
                    double d = calcDist(ox, oy);
                    bool dup = false;
                    for (auto& existing : facilityObjects) {
                        if (existing.modelId == modelId) {
                            double dx = (existing.x - ox) * Gta2::FP_INV;
                            double dy = (existing.y - oy) * Gta2::FP_INV;
                            if (dx * dx + dy * dy <= 16.0 && existing.name.rfind(facName, 0) == 0) {
                                if (d < existing.distBlocks) {
                                    existing.entityPtr = o;
                                    existing.stableId = reinterpret_cast<uint32_t>(o);
                                    existing.x = ox; existing.y = oy; existing.z = oz;
                                    existing.distBlocks = d;
                                }
                                dup = true;
                                break;
                            }
                        }
                    }
                    if (!dup) {
                        int bIdx = GetBarrioIndexAt(ox >> 14, oy >> 14);
                        std::wstring fullName = facName;
                        if (bIdx >= 0 && bIdx < g_barrioCount) {
                            const std::wstring& bn = g_places[static_cast<size_t>(bIdx)].name;
                            size_t comma = bn.find(L',');
                            fullName += L", ";
                            fullName += (comma != std::wstring::npos) ? bn.substr(0, comma) : bn;
                        }
                        SceneTarget st;
                        st.kind = TargetKind::Building;
                        st.entityPtr = o;
                        st.stableId = reinterpret_cast<uint32_t>(o);
                        st.modelId = modelId;
                        st.areaPlaceId = -1;
                        st.x = ox; st.y = oy; st.z = oz;
                        st.distBlocks = d;
                        st.arriveRadius = facRadius;
                        st.name = fullName;
                        facilityObjects.push_back(std::move(st));
                    }
                }
            }

            // 1b. Dynamic Pool 1 linked list (gObjectPool + 0x04): Phones & Pickups/Weapons
            if (wantPhones || wantPickups) {
                void* obj = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(objPool) + 0x04);
                int guard = 0;
                while (Gta2::IsPlausiblePtr(obj) && guard++ < 4096) {
                    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
                    void* nextObj = *reinterpret_cast<void**>(o + 0x00);
                    void* spr = *reinterpret_cast<void**>(o + 0x04);
                    int32_t modelId = *reinterpret_cast<int32_t*>(o + 0x18);

                    TargetKind kind;
                    std::wstring name;
                    double radius = 0.25;
                    if (Gta2::IsPlausiblePtr(spr) && ClassifyObjectModel(modelId, kind, name, radius) &&
                        CategoryAccepts(cat, kind)) {
                        int32_t ox = 0, oy = 0, oz = 0;
                        int16_t rot = 0;
                        Gta2::GetSpritePosAndRot(spr, ox, oy, oz, rot);

                        double d = calcDist(ox, oy);
                        bool skip = false;

                        // Story/Respect gate filter for gang mission booths (verified gta2.exe 0x489240..0x48941D):
                        if (kind == TargetKind::Phone && modelId != 164) {
                            bool unlocked = false;
                            if (!hasActiveMissionArrow) {
                                if (hasActivePhoneArrowNear(ox * Gta2::FP_INV, oy * Gta2::FP_INV)) {
                                    unlocked = true;
                                } else if (modelId == 181 || modelId == 179 || modelId == 177) {
                                    std::wstring gLoc = IdentifyPlaceOrGangAt(ox >> 14, oy >> 14);
                                    int resp = GetRespectForGangName(gLoc);
                                    if (resp > -101) {
                                        int reqResp = (modelId == 181) ? 0 : ((modelId == 179) ? 40 : 80);
                                        if (resp >= reqResp) unlocked = true;
                                    }
                                }
                            }
                            if (!unlocked) {
                                filteredLockedPhones++;
                                skip = true;
                            }
                        }

                        // Physical 3D reachability filter (filters out sealed rooftops/fenced-off props!)
                        if (!skip && checkReach) {
                            int otz = oz >> 14;
                            if (!g_reachCache.IsReachable3D(ox >> 14, oy >> 14, otz, kind == TargetKind::Phone)) {
                                filteredUnreachable++;
                                skip = true;
                            }
                        }

                        if (!skip) {
                            // Distinguish gang info phones (model 164 outside Church) from real mission booths!
                            if (kind == TargetKind::Phone) {
                                std::wstring loc = IdentifyPlaceOrGangAt(ox >> 14, oy >> 14);
                                const wchar_t* churchWord = I18n::Pick(L"Iglesia", L"Church");
                                if (modelId == 164 && loc != churchWord && !loc.empty()) {
                                    name = L"Info ";
                                    name += loc;
                                } else if (!loc.empty()) {
                                    name += L" ";
                                    name += loc;
                                }
                            }
                            SceneTarget st;
                            st.kind = kind;
                            st.entityPtr = obj;
                            st.stableId = reinterpret_cast<uint32_t>(obj);
                            st.modelId = modelId;
                            st.x = ox; st.y = oy; st.z = oz;
                            st.distBlocks = d;
                            st.arriveRadius = radius;
                            st.name = name;
                            outList.push_back(st);
                            if (kind == TargetKind::Phone) {
                                physicalPhoneCoords.push_back({ox * Gta2::FP_INV, oy * Gta2::FP_INV});
                            }
                        }
                    }
                    obj = nextObj;
                }
            }
        }
    }
    for (auto& fo : facilityObjects) {
        outList.push_back(std::move(fo));
    }

    // 2. Active Radar Objective Arrows (map-wide)
    if (CategoryAccepts(cat, TargetKind::Arrow) || cat == Category::Phones) {
        for (const auto& st : allArrows) {
            if (cat == Category::Phones && st.isMissionArrow) continue;

            if (!st.isMissionArrow) {
                double axd = st.x * Gta2::FP_INV, ayd = st.y * Gta2::FP_INV;
                bool dup = false;
                for (const auto& pp : physicalPhoneCoords) {
                    double dxp = axd - pp.first, dyp = ayd - pp.second;
                    if (dxp * dxp + dyp * dyp <= 16.0) { dup = true; break; }
                }
                if (dup) continue;
            }

            outList.push_back(st);
        }
    }

    // 3. Vehicles & Passenger Trains (map-wide)
    if (CategoryAccepts(cat, TargetKind::Vehicle)) {
        void* carMgr = Gta2::GetCarManager();
        if (Gta2::IsPlausiblePtr(carMgr)) {
            // Keep one closest passenger coach (model 59) per physical train so the list stays crisp!
            std::map<void*, SceneTarget> bestTrainCoach;

            void* car = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(carMgr) + 0x04);
            int guard = 0;
            while (Gta2::IsPlausiblePtr(car) && guard++ < 512) {
                uint8_t* c = reinterpret_cast<uint8_t*>(car);
                void* nextCar = *reinterpret_cast<void**>(c + 0x4C);
                if (car != localCar) {
                    int32_t modelId = *reinterpret_cast<int32_t*>(c + 0x84);
                    // Passenger train coaches (59) ARE boardable when stopped at stations!
                    // Skip non-boardable train cars (6=boxcar, 60=locomotive, 61=flatbed) & wrecked shells (72..85).
                    bool isNonBoardableTrainOrWreck =
                        (modelId == 6 || modelId == 60 || modelId == 61 || (modelId >= 72 && modelId <= 85));
                    if (modelId == 59 && !Gta2::IsCarBurningOrWrecked(car)) {
                        void* spr = *reinterpret_cast<void**>(c + 0x50);
                        if (Gta2::IsPlausiblePtr(spr)) {
                            int32_t cx = 0, cy = 0, cz = 0;
                            int16_t rot = 0;
                            Gta2::GetSpritePosAndRot(spr, cx, cy, cz, rot);
                            double d = calcDist(cx, cy);
                            bool boardable = Gta2::IsTrainBoardable(car);
                            void* leadKey = Gta2::GetTrainLeadCar(car);
                            if (!leadKey) leadKey = car;

                            SceneTarget st;
                            st.kind = TargetKind::Vehicle;
                            st.entityPtr = car;
                            st.stableId = reinterpret_cast<uint32_t>(car);
                            st.modelId = modelId;
                            st.x = cx; st.y = cy; st.z = cz;
                            st.distBlocks = d;
                            st.arriveRadius = 1.65;
                            st.name = boardable
                                ? I18n::Pick(L"Tren, detenido, abordable", L"Train, stopped, boardable")
                                : I18n::Pick(L"Tren, en movimiento", L"Train, moving");

                            auto it = bestTrainCoach.find(leadKey);
                            if (it == bestTrainCoach.end() || d < it->second.distBlocks) {
                                bestTrainCoach[leadKey] = std::move(st);
                            }
                        }
                    } else if (isNonBoardableTrainOrWreck || Gta2::IsCarLockedForPlayer(car)) {
                        filteredLockedCars++;
                    } else {
                        void* spr = *reinterpret_cast<void**>(c + 0x50);
                        if (Gta2::IsPlausiblePtr(spr)) {
                            int32_t cx = 0, cy = 0, cz = 0;
                            int16_t rot = 0;
                            Gta2::GetSpritePosAndRot(spr, cx, cy, cz, rot);
                            double d = calcDist(cx, cy);
                            bool reachable = !checkReach || g_reachCache.IsReachable3D(cx >> 14, cy >> 14, cz >> 14, true);
                            if (!reachable) {
                                filteredUnreachable++;
                            } else {
                                void* driver = *reinterpret_cast<void**>(c + 0x54);
                                std::wstring vname = Gta2::DecodeGta2Text(Gta2::Fn_CarGetName(car));
                                if (vname.empty()) vname = I18n::Pick(L"Veh\u00EDculo", L"Vehicle");
                                vname += Gta2::IsPlausiblePtr(driver)
                                    ? I18n::Pick(L", ocupado", L", occupied")
                                    : I18n::Pick(L", estacionado", L", parked");

                                SceneTarget st;
                                st.kind = TargetKind::Vehicle;
                                st.entityPtr = car;
                                st.stableId = reinterpret_cast<uint32_t>(car);
                                st.modelId = modelId;
                                st.x = cx; st.y = cy; st.z = cz;
                                st.distBlocks = d;
                                st.arriveRadius = 1.35;
                                st.name = vname;
                                outList.push_back(st);
                            }
                        }
                    }
                }
                car = nextCar;
            }
            for (auto& kv : bestTrainCoach) {
                outList.push_back(std::move(kv.second));
            }
        }
    }

    // 4. Pedestrians (map-wide)
    if (CategoryAccepts(cat, TargetKind::Ped)) {
        void* pedMgr = Gta2::GetPedManager();
        if (Gta2::IsPlausiblePtr(pedMgr)) {
            void* ped = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(pedMgr) + 0x04);
            int guard = 0;
            while (Gta2::IsPlausiblePtr(ped) && guard++ < 512) {
                uint8_t* p = reinterpret_cast<uint8_t*>(ped);
                void* nextPed = *reinterpret_cast<void**>(p + 0x160);
                if (ped != localPed) {
                    int16_t hp = Gta2::GetPedHealth(ped);
                    if (hp > 0) {
                        int32_t ex = 0, ey = 0, ez = 0;
                        Gta2::GetPedPos(ped, ex, ey, ez);
                        if (ex != 0 || ey != 0) {
                            double d = calcDist(ex, ey);
                            int32_t occ = Gta2::GetPedOccupation(ped);
                            bool inCar = (Gta2::GetPedCar(ped) != nullptr);
                            if (!(cat == Category::All && inCar)) {
                                bool reachable = !checkReach || g_reachCache.IsReachable3D(ex >> 14, ey >> 14, ez >> 14, true);
                                if (!reachable) {
                                    filteredUnreachable++;
                                } else {
                                    SceneTarget st;
                                    st.kind = TargetKind::Ped;
                                    st.entityPtr = ped;
                                    st.stableId = reinterpret_cast<uint32_t>(ped);
                                    st.modelId = occ;
                                    st.x = ex; st.y = ey; st.z = ez;
                                    st.distBlocks = d;
                                    st.arriveRadius = 1.05;
                                    st.name = DescribePed(ped, occ, inCar);
                                    outList.push_back(st);
                                }
                            }
                        }
                    }
                }
                ped = nextPed;
            }
        }
    }

    // 5. Named Buildings, Save Point, Stations, Bus Stops, Hospitals, Police & Churches (map-wide!)
    if (wantBuildings) {
        bool inVeh = (localCar != nullptr);
        for (size_t idx = static_cast<size_t>(g_barrioCount); idx < g_places.size(); ++idx) {
            const MapPlace& mp = g_places[idx];
            int32_t tx = 0, ty = 0, tz = 0;
            if (!ResolveNearestPointInArea(static_cast<int32_t>(idx), pedTileX, pedTileY, inVeh, tx, ty, tz)) continue;

            bool inside = mp.ContainsWorld(pxd, pyd, 0.0);
            double d = inside ? 0.0 : calcDist(tx, ty);

            SceneTarget st;
            st.kind = TargetKind::Building;
            st.entityPtr = nullptr;
            st.stableId = 0x20000000u + static_cast<uint32_t>(idx);
            st.modelId = mp.zoneType;
            st.areaPlaceId = mp.isExactPoint ? -1 : static_cast<int32_t>(idx);
            st.x = tx; st.y = ty; st.z = tz;
            st.distBlocks = mp.isExactPoint ? calcDist(tx, ty) : d;
            st.arriveRadius = mp.isExactPoint ? 0.55 : ((mp.zoneType == 6 || mp.zoneType == 7) ? 0.90 : 1.60);
            st.name = mp.name;
            outList.push_back(std::move(st));
        }
    }

    // 6. Barrios / Neighborhoods (map-wide)
    if (CategoryAccepts(cat, TargetKind::Neighborhood)) {
        bool inVeh = (localCar != nullptr);
        for (int bi = 0; bi < g_barrioCount; ++bi) {
            const MapPlace& mp = g_places[static_cast<size_t>(bi)];
            int32_t tx = 0, ty = 0, tz = 0;
            if (!ResolveNearestPointInArea(bi, pedTileX, pedTileY, inVeh, tx, ty, tz)) continue;

            bool inside = mp.ContainsWorld(pxd, pyd, 0.0);
            double d = inside ? 0.0 : calcDist(tx, ty);

            SceneTarget st;
            st.kind = TargetKind::Neighborhood;
            st.entityPtr = nullptr;
            st.stableId = 0x30000000u + static_cast<uint32_t>(bi);
            st.modelId = mp.zoneType;
            st.areaPlaceId = bi;
            st.x = tx; st.y = ty; st.z = tz;
            st.distBlocks = d;
            st.arriveRadius = 2.0;
            st.name = mp.name;
            outList.push_back(std::move(st));
        }
    }

    if (filteredLockedPhones > 0 || filteredLockedCars > 0 || filteredUnreachable > 0) {
        AccessLog::FormatA(AccessLog::Level::Debug, "FILTER",
            "Cat=%d filtered: lockedPhones=%d lockedCars=%d unreachable3D=%d",
            static_cast<int>(cat), filteredLockedPhones, filteredLockedCars, filteredUnreachable);
    }

    // Sort by distance ascending
    std::sort(outList.begin(), outList.end(), [](const SceneTarget& a, const SceneTarget& b) {
        return a.distBlocks < b.distBlocks;
    });

    // Keep list manageable (allow up to 80 in Buildings so Save Point + all workshops/hospitals are always reachable!)
    size_t maxItems = (cat == Category::Buildings) ? 80u : 40u;
    if (outList.size() > maxItems) outList.resize(maxItems);
}

static std::wstring FormatDistanceDirection(const SceneTarget& target, bool withUnits) {
    void* localPed = Gta2::GetLocalPed();
    double dx = 0.0, dy = 0.0, dist = target.distBlocks;
    int dzFloors = 0;
    if (localPed) {
        int32_t px = 0, py = 0, pz = 0;
        Gta2::GetPedPos(localPed, px, py, pz);
        double pxd = px * Gta2::FP_INV;
        double pyd = py * Gta2::FP_INV;
        if (target.areaPlaceId >= 0 && IsPointInsideTargetArea(target, pxd, pyd, 0.0)) {
            return I18n::Pick(L"aqu\u00ED", L"here");
        }
        dx = (target.x - px) * Gta2::FP_INV;
        dy = (target.y - py) * Gta2::FP_INV;
        dist = std::sqrt(dx * dx + dy * dy);
        if (target.z > 0 && target.kind != TargetKind::Neighborhood) {
            dzFloors = (target.z >> 14) - (pz >> 14);
        }
    }

    const wchar_t* dir = Gta2::GetCardinalDirection(dx, dy);
    const wchar_t* elev = (dzFloors >= 1)
        ? I18n::Pick(L", arriba", L", above")
        : ((dzFloors <= -1) ? I18n::Pick(L", abajo", L", below") : L"");
    wchar_t buf[160];
    if (withUnits) {
        if (dist < 1.0) {
            swprintf_s(buf, I18n::Pick(L"cerca, %s%s", L"nearby, %s%s"), dir, elev);
        } else if (dist < 10.0) {
            swprintf_s(buf, I18n::Pick(L"%.1f bloques, %s%s", L"%.1f blocks, %s%s"), dist, dir, elev);
        } else {
            int rounded = static_cast<int>(dist + 0.5);
            const wchar_t* unit = (rounded == 1)
                ? I18n::Pick(L"bloque", L"block")
                : I18n::Pick(L"bloques", L"blocks");
            swprintf_s(buf, L"%d %s, %s%s", rounded, unit, dir, elev);
        }
    } else {
        if (dist < 1.0) {
            swprintf_s(buf, I18n::Pick(L"cerca %s%s", L"nearby %s%s"), dir, elev);
        } else if (dist < 10.0) {
            swprintf_s(buf, L"%.1f %s%s", dist, dir, elev);
        } else {
            swprintf_s(buf, L"%d %s%s", static_cast<int>(dist + 0.5), dir, elev);
        }
    }
    return buf;
}

std::wstring FormatTargetAnnouncement(const SceneTarget& target) {
    return target.name + L", " + FormatDistanceDirection(target, false);
}

std::wstring CycleCategory(int delta) {
    int n = static_cast<int>(Category::Count);
    int next = (static_cast<int>(g_category) + delta) % n;
    if (next < 0) next += n;
    g_category = static_cast<Category>(next);
    // Keep g_hasSelection / g_selectedTarget / g_hasLockedObjective intact while browsing categories!
    // Only reset the per-category list cursor so , / . starts cleanly in the newly viewed category.
    g_selectedIdx = -1;

    ScanScene(g_category, g_items);
    AccessLog::FormatA(AccessLog::Level::Info, "SCAN", "Category changed -> %d (%u items found)",
                       static_cast<int>(g_category), static_cast<unsigned>(g_items.size()));

    // Concise rule: announce ONLY the category name!
    return GetCategoryName(g_category);
}

std::wstring CycleObject(int delta) {
    g_hasLockedObjective = false;
    g_lockedObjectiveStableId = 0;
    g_lockedObjectiveSig = 0;

    ScanScene(g_category, g_items);
    if (g_items.empty()) {
        g_selectedIdx = -1;
        AccessLog::FormatA(AccessLog::Level::Debug, "SCAN", "CycleObject(%d): empty category %d", delta, static_cast<int>(g_category));
        return I18n::Pick(L"Vac\u00EDo", L"Empty");
    }

    // Try to re-locate previously selected item by stableId
    int curIdx = -1;
    if (g_hasSelection) {
        for (size_t i = 0; i < g_items.size(); ++i) {
            if (g_items[i].stableId == g_selectedStableId && g_items[i].kind == g_selectedKind) {
                curIdx = static_cast<int>(i);
                break;
            }
        }
    }

    int count = static_cast<int>(g_items.size());
    if (curIdx < 0) {
        g_selectedIdx = (delta >= 0) ? 0 : (count - 1);
    } else {
        g_selectedIdx = (curIdx + delta) % count;
        if (g_selectedIdx < 0) g_selectedIdx += count;
    }

    const SceneTarget& sel = g_items[static_cast<size_t>(g_selectedIdx)];
    g_selectedStableId = sel.stableId;
    g_selectedKind = sel.kind;
    g_selectedTarget = sel;
    g_hasSelection = true;

    AccessLog::FormatA(AccessLog::Level::Debug, "SCAN",
        "Selected [%d/%d] kind=%d model=%d ptr=%p pos=(%.2f,%.2f,%.2f) dist=%.2f",
        g_selectedIdx + 1, count, static_cast<int>(sel.kind), sel.modelId, sel.entityPtr,
        sel.x * Gta2::FP_INV, sel.y * Gta2::FP_INV, sel.z * Gta2::FP_INV, sel.distBlocks);

    return FormatTargetAnnouncement(sel);
}

bool GetSelectedTarget(SceneTarget& outTarget) {
    // 1. Honor an objective explicitly locked via the 'O' button, verifying BOTH slot & live target signature!
    if (g_hasLockedObjective) {
        std::vector<SceneTarget> missionArrows;
        CollectActiveMissionArrows(missionArrows, false);
        for (const auto& ma : missionArrows) {
            if (ma.stableId == g_lockedObjectiveStableId && ma.arrowSignature == g_lockedObjectiveSig) {
                outTarget = ma;
                g_selectedTarget = ma;
                return true;
            }
        }
        // Locked mission objective completed/recycled:
        // If another active mission arrow is already live, auto-advance lock to the closest one so pressing W
        // immediately heads to the next stage instead of falling back to an old gang phone!
        if (!missionArrows.empty()) {
            const SceneTarget& nextObj = missionArrows[0];
            g_hasLockedObjective = true;
            g_lockedObjectiveStableId = nextObj.stableId;
            g_lockedObjectiveSig = nextObj.arrowSignature;
            g_selectedStableId = nextObj.stableId;
            g_selectedKind = TargetKind::Arrow;
            g_selectedTarget = nextObj;
            g_hasSelection = true;
            outTarget = nextObj;
            return true;
        }
        g_hasLockedObjective = false;
        g_lockedObjectiveStableId = 0;
        g_lockedObjectiveSig = 0;
    }

    // 2. Check current category for previously selected object
    ScanScene(g_category, g_items);
    if (g_hasSelection) {
        for (size_t i = 0; i < g_items.size(); ++i) {
            if (g_items[i].stableId == g_selectedStableId && g_items[i].kind == g_selectedKind) {
                outTarget = g_items[i];
                g_selectedTarget = outTarget;
                g_selectedIdx = static_cast<int>(i);
                return true;
            }
        }
        // User browsed to another category with Shift+, / Shift+. without picking a new object:
        // keep honoring their last selected target as long as it is still alive/valid!
        SceneTarget live = g_selectedTarget;
        if (RefreshTargetPosition(live)) {
            g_selectedTarget = live;
            outTarget = live;
            return true;
        }
    }

    if (g_items.empty()) return false;

    // 3. Auto-select closest item in current category if previous item vanished or none selected yet
    g_selectedIdx = 0;
    outTarget = g_items[0];
    g_selectedStableId = outTarget.stableId;
    g_selectedKind = outTarget.kind;
    g_selectedTarget = outTarget;
    g_hasSelection = true;
    return true;
}

bool GetExplicitSelectedTarget(SceneTarget& outTarget) {
    if (g_hasLockedObjective) {
        std::vector<SceneTarget> missionArrows;
        CollectActiveMissionArrows(missionArrows, false);
        for (const auto& ma : missionArrows) {
            if (ma.stableId == g_lockedObjectiveStableId && ma.arrowSignature == g_lockedObjectiveSig) {
                outTarget = ma;
                return true;
            }
        }
    }
    if (g_hasSelection) {
        SceneTarget live = g_selectedTarget;
        if (RefreshTargetPosition(live)) {
            outTarget = live;
            return true;
        }
    }
    return false;
}

ObjectiveQueryResult QueryOrLockObjective(bool cycleNext, const SceneTarget* activePilotTarget) {
    ObjectiveQueryResult res;
    std::vector<SceneTarget> missionArrows;
    CollectActiveMissionArrows(missionArrows, false);

    if (!missionArrows.empty()) {
        int curIdx = -1;
        if (g_hasLockedObjective) {
            // Require BOTH slot AND live arrowSignature so recycled mission slots ALWAYS register as a NEW objective!
            for (size_t i = 0; i < missionArrows.size(); ++i) {
                if (missionArrows[i].stableId == g_lockedObjectiveStableId &&
                    missionArrows[i].arrowSignature == g_lockedObjectiveSig) {
                    curIdx = static_cast<int>(i);
                    break;
                }
            }
        } else if (g_hasSelection && g_selectedKind == TargetKind::Arrow) {
            for (size_t i = 0; i < missionArrows.size(); ++i) {
                if (missionArrows[i].stableId == g_selectedStableId &&
                    missionArrows[i].arrowSignature == g_selectedTarget.arrowSignature) {
                    curIdx = static_cast<int>(i);
                    break;
                }
            }
        }

        int count = static_cast<int>(missionArrows.size());
        int chosenIdx = 0;
        bool newlyLocked = false;

        if (cycleNext) {
            if (curIdx < 0) {
                chosenIdx = 0;
                newlyLocked = true;
            } else if (count > 1) {
                chosenIdx = (curIdx + 1) % count;
                newlyLocked = true;
            } else {
                chosenIdx = 0;
                newlyLocked = !g_hasLockedObjective;
            }
        } else {
            if (curIdx >= 0 && g_hasLockedObjective) {
                // Already locked on this exact active mission objective -> report live distance & direction
                chosenIdx = curIdx;
                newlyLocked = false;
            } else {
                // Lock closest active mission objective (or re-lock after previous finished / slot recycled!)
                chosenIdx = (curIdx >= 0) ? curIdx : 0;
                newlyLocked = true;
            }
        }

        const SceneTarget& chosen = missionArrows[static_cast<size_t>(chosenIdx)];
        g_hasLockedObjective = true;
        g_lockedObjectiveStableId = chosen.stableId;
        g_lockedObjectiveSig = chosen.arrowSignature;
        g_selectedStableId = chosen.stableId;
        g_selectedKind = TargetKind::Arrow;
        g_selectedTarget = chosen;
        g_hasSelection = true;

        res.target = chosen;
        res.lockedNewTarget = newlyLocked;

        std::wstring distDir = FormatDistanceDirection(chosen, true);
        wchar_t buf[320];
        if (count > 1) {
            if (newlyLocked) {
                swprintf_s(buf, I18n::Pick(L"Objetivo %d de %d fijado: %s, %s", L"Objective %d of %d locked: %s, %s"),
                           chosenIdx + 1, count, chosen.name.c_str(), distDir.c_str());
            } else {
                swprintf_s(buf, I18n::Pick(L"%d de %d, %s, %s", L"%d of %d, %s, %s"),
                           chosenIdx + 1, count, chosen.name.c_str(), distDir.c_str());
            }
        } else {
            if (newlyLocked) {
                swprintf_s(buf, I18n::Pick(L"Objetivo fijado: %s, %s", L"Objective locked: %s, %s"), chosen.name.c_str(), distDir.c_str());
            } else {
                swprintf_s(buf, L"%s, %s", chosen.name.c_str(), distDir.c_str());
            }
        }
        res.speech = buf;

        AccessLog::FormatA(AccessLog::Level::Info, "OBJ",
            "Mission objective [%d/%d] lockedNew=%d slot=0x%X sig=0x%llX ttype=%d pos=(%.2f,%.2f,%.2f) dist=%.2f",
            chosenIdx + 1, count, newlyLocked ? 1 : 0, chosen.stableId,
            static_cast<unsigned long long>(chosen.arrowSignature), chosen.modelId,
            chosen.x * Gta2::FP_INV, chosen.y * Gta2::FP_INV, chosen.z * Gta2::FP_INV, chosen.distBlocks);
        return res;
    }

    // No active mission arrows (free roam / between missions):
    g_hasLockedObjective = false;
    g_lockedObjectiveStableId = 0;
    g_lockedObjectiveSig = 0;

    // 1. If AutoDrive or AutoWalk is actively heading to a destination, always report live progress to it!
    if (activePilotTarget != nullptr) {
        SceneTarget live = *activePilotTarget;
        RefreshTargetPosition(live);
        res.target = live;
        res.speech = live.name + L", " + FormatDistanceDirection(live, true);
        return res;
    }

    // 2. Otherwise report live distance & direction of the last selected scanner target
    //    (persists even if the user browsed other categories with Shift+, / Shift+.)!
    if (g_hasSelection) {
        SceneTarget live = g_selectedTarget;
        if (RefreshTargetPosition(live)) {
            g_selectedTarget = live;
            res.target = live;
            res.speech = live.name + L", " + FormatDistanceDirection(live, true);
            return res;
        }
        g_hasSelection = false;
    }

    res.speech = I18n::Pick(L"Sin objetivo", L"No objective");
    return res;
}

void PollMissionArrowDiagnostics() {
    void* hud = Gta2::GetHud();
    void* localPed = Gta2::GetLocalPed();
    if (!Gta2::IsPlausiblePtr(hud) || !localPed) return;

    int32_t px = 0, py = 0, pz = 0;
    Gta2::GetPedPos(localPed, px, py, pz);
    uint8_t* arrowsBase = reinterpret_cast<uint8_t*>(hud) + 0x1F18;

    for (int i = 0; i < 17; ++i) {
        uint8_t* arrow = arrowsBase + i * 0x7C;
        uint64_t liveSig = 0;
        SceneTarget st;
        if (*reinterpret_cast<void**>(arrow + 0x28) == nullptr &&
            BuildArrowTarget(i, arrow, px, py, pz, false, st)) {
            liveSig = st.arrowSignature;
        }

        if (liveSig != g_diagArrowSigs[i]) {
            uint64_t prevSig = g_diagArrowSigs[i];
            g_diagArrowSigs[i] = liveSig;
            if (liveSig != 0 && prevSig == 0) {
                AccessLog::FormatA(AccessLog::Level::Debug, "ARROW",
                    "Mission arrow APPEARED slot=%d ttype=%d sig=0x%llX pos=(%.2f,%.2f,%.2f) dist=%.1f",
                    i, st.modelId, static_cast<unsigned long long>(liveSig),
                    st.x * Gta2::FP_INV, st.y * Gta2::FP_INV, st.z * Gta2::FP_INV, st.distBlocks);
            } else if (liveSig != 0 && prevSig != 0) {
                AccessLog::FormatA(AccessLog::Level::Debug, "ARROW",
                    "Mission arrow RECYCLED slot=%d oldSig=0x%llX -> newSig=0x%llX ttype=%d pos=(%.2f,%.2f,%.2f)",
                    i, static_cast<unsigned long long>(prevSig), static_cast<unsigned long long>(liveSig),
                    st.modelId, st.x * Gta2::FP_INV, st.y * Gta2::FP_INV, st.z * Gta2::FP_INV);
            } else {
                AccessLog::FormatA(AccessLog::Level::Debug, "ARROW",
                    "Mission arrow CLEARED slot=%d oldSig=0x%llX",
                    i, static_cast<unsigned long long>(prevSig));
            }
        }
    }
}

bool RefreshTargetPosition(SceneTarget& target) {
    switch (target.kind) {
        case TargetKind::Neighborhood:
            // Static multi-rectangle Barrio area
            return true;

        case TargetKind::Building: {
            if (target.areaPlaceId >= 0 || target.entityPtr == nullptr) {
                // Static MapPlace building/landmark/station/hospital/church OR exact Save Game trigger point
                return true;
            }
            // Live Pool 1 / Pool 2 interactive facility object (CarShop/Crane/Crusher) inside gObjectPool+0x08
            void* objPool = Gta2::GetObjectPool();
            if (!Gta2::IsPlausiblePtr(objPool) || !Gta2::IsPlausiblePtr(target.entityPtr)) return false;
            uintptr_t base = reinterpret_cast<uintptr_t>(objPool) + 0x08;
            uintptr_t end  = base + static_cast<uintptr_t>(0xEF1) * 0x2C;
            uintptr_t ptr  = reinterpret_cast<uintptr_t>(target.entityPtr);
            if (ptr < base || ptr >= end || ((ptr - base) % 0x2C) != 0) return false;
            const uint8_t* o = reinterpret_cast<const uint8_t*>(ptr);
            int32_t poolState = *reinterpret_cast<const int32_t*>(o + 0x20);
            if (poolState != 1 && poolState != 2) return false;
            void* spr = *reinterpret_cast<void* const*>(o + 0x04);
            if (!Gta2::IsPlausiblePtr(spr)) return false;
            int16_t rot = 0;
            Gta2::GetSpritePosAndRot(spr, target.x, target.y, target.z, rot);
            return true;
        }

        case TargetKind::Phone:
        case TargetKind::Pickup: {
            // Confirm object is still on the active object linked list
            void* objPool = Gta2::GetObjectPool();
            if (!Gta2::IsPlausiblePtr(objPool)) return false;
            void* obj = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(objPool) + 0x04);
            int guard = 0;
            while (Gta2::IsPlausiblePtr(obj) && guard++ < 4096) {
                if (obj == target.entityPtr) {
                    void* spr = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(obj) + 0x04);
                    if (!Gta2::IsPlausiblePtr(spr)) return false;
                    int16_t rot = 0;
                    Gta2::GetSpritePosAndRot(spr, target.x, target.y, target.z, rot);
                    return true;
                }
                obj = *reinterpret_cast<void**>(obj);
            }
            return false;
        }

        case TargetKind::Arrow: {
            if (!Gta2::IsPlausiblePtr(target.entityPtr)) return false;
            uint8_t* arrow = reinterpret_cast<uint8_t*>(target.entityPtr);
            void* gangPtr = *reinterpret_cast<void**>(arrow + 0x28);

            if (!target.isMissionArrow) {
                // Static gang mission/info phone booth arrow (gangPtr != NULL):
                // 1) If the slot became a mission arrow (gangPtr == NULL), the booth was answered -> stop cleanly!
                // 2) Keep locked booth coordinates when crossing district borders so two adjacent booths
                //    alternating on the same radar slot NEVER cause replan oscillation!
                if (gangPtr == nullptr) return false;
                if (!arrow[0x2D]) return true;
                void* tsPtr = *reinterpret_cast<void**>(arrow + 0x78);
                if (!Gta2::IsPlausiblePtr(tsPtr)) return true;
                uint8_t* ts = reinterpret_cast<uint8_t*>(tsPtr);
                uint32_t liveType = *reinterpret_cast<uint32_t*>(ts + 0x10);
                if (liveType == 0) return true;
                if (liveType != 4 && liveType != 5) return false;
                return true;
            }

            // Live mission script arrow (gangPtr == NULL):
            if (!arrow[0x2E] || !arrow[0x2D] || gangPtr != nullptr) return false;
            void* tsPtr = *reinterpret_cast<void**>(arrow + 0x78);
            if (!Gta2::IsPlausiblePtr(tsPtr)) return false;
            uint8_t* ts = reinterpret_cast<uint8_t*>(tsPtr);
            uint32_t liveType = *reinterpret_cast<uint32_t*>(ts + 0x10);
            if (liveType == 0) return false;

            int32_t ax = *reinterpret_cast<int32_t*>(ts + 0x14);
            int32_t ay = *reinterpret_cast<int32_t*>(ts + 0x18);
            int32_t az = *reinterpret_cast<int32_t*>(ts + 0x1C);
            int32_t checkZ = (az > 0) ? az : target.z;

            // If mission script recycled this exact arrow slot for a new ped/car/object/waypoint, stop cleanly!
            uint64_t liveSig = ComputeArrowSignature(ts, liveType, ax, ay, checkZ);
            if (target.arrowSignature != 0 && liveSig != target.arrowSignature) return false;

            target.x = ax;
            target.y = ay;
            if (az > 0) target.z = az;
            return true;
        }

        case TargetKind::Vehicle: {
            void* carMgr = Gta2::GetCarManager();
            if (!Gta2::IsPlausiblePtr(carMgr)) return false;
            void* car = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(carMgr) + 0x04);
            int guard = 0;
            while (Gta2::IsPlausiblePtr(car) && guard++ < 512) {
                if (car == target.entityPtr) {
                    void* spr = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(car) + 0x50);
                    if (!Gta2::IsPlausiblePtr(spr)) return false;
                    int16_t rot = 0;
                    Gta2::GetSpritePosAndRot(spr, target.x, target.y, target.z, rot);
                    if (target.modelId == 59) {
                        target.name = Gta2::IsTrainBoardable(car)
                            ? I18n::Pick(L"Tren, detenido, abordable", L"Train, stopped, boardable")
                            : I18n::Pick(L"Tren, en movimiento", L"Train, moving");
                    }
                    return true;
                }
                car = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(car) + 0x4C);
            }
            return false;
        }

        case TargetKind::Ped: {
            void* pedMgr = Gta2::GetPedManager();
            if (!Gta2::IsPlausiblePtr(pedMgr)) return false;
            void* ped = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(pedMgr) + 0x04);
            int guard = 0;
            while (Gta2::IsPlausiblePtr(ped) && guard++ < 512) {
                if (ped == target.entityPtr) {
                    if (Gta2::GetPedHealth(ped) <= 0) return false;
                    Gta2::GetPedPos(ped, target.x, target.y, target.z);
                    return true;
                }
                ped = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(ped) + 0x160);
            }
            return false;
        }
    }
    return false;
}

void DumpDiagnosticSnapshot() {
    void* ped = Gta2::GetLocalPed();
    if (!ped) {
        AccessLog::WriteA(AccessLog::Level::Warn, "SNAP", "Diagnostic snapshot requested, but localPed is NULL.");
        return;
    }
    int32_t px = 0, py = 0, pz = 0;
    int16_t rot = 0;
    Gta2::GetPedPos(ped, px, py, pz);
    Gta2::GetPedRotation(ped, rot);
    int16_t hp = Gta2::GetPedHealth(ped);
    void* car = Gta2::GetPedCar(ped);

    int gz = 0; uint8_t gt = 0; Gta2::MapBlock* blk = nullptr;
    bool walk = Gta2::QueryWalkableTile(px >> 14, py >> 14, gz, gt, blk);

    AccessLog::WriteA(AccessLog::Level::Info, "SNAP", "========== SCENE DIAGNOSTIC SNAPSHOT ==========");
    AccessLog::FormatA(AccessLog::Level::Info, "SNAP",
        "Player: pos=(%.2f, %.2f, %.2f) tile=(%d,%d,%d) rot=%d hp=%d inCar=%p tileWalk=%d(gz=%d,gt=%u)",
        px * Gta2::FP_INV, py * Gta2::FP_INV, pz * Gta2::FP_INV,
        px >> 14, py >> 14, pz >> 14, static_cast<int>(rot), static_cast<int>(hp), car,
        walk ? 1 : 0, gz, static_cast<unsigned>(gt));

    // Also dump nearby raw object model IDs (within 20 blocks) so we can identify any unmapped models!
    void* objPool = Gta2::GetObjectPool();
    if (Gta2::IsPlausiblePtr(objPool)) {
        void* obj = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(objPool) + 0x04);
        int guard = 0, logged = 0;
        while (Gta2::IsPlausiblePtr(obj) && guard++ < 4096 && logged < 30) {
            uint8_t* o = reinterpret_cast<uint8_t*>(obj);
            void* spr = *reinterpret_cast<void**>(o + 0x04);
            int32_t mid = *reinterpret_cast<int32_t*>(o + 0x18);
            if (Gta2::IsPlausiblePtr(spr)) {
                int32_t ox = 0, oy = 0, oz = 0; int16_t orot = 0;
                Gta2::GetSpritePosAndRot(spr, ox, oy, oz, orot);
                double dx = (ox - px) * Gta2::FP_INV, dy = (oy - py) * Gta2::FP_INV;
                double d = std::sqrt(dx * dx + dy * dy);
                if (d <= 20.0) {
                    AccessLog::FormatA(AccessLog::Level::Debug, "SNAP_OBJ",
                        "  obj=%p model=%d pos=(%.2f,%.2f,%.2f) dist=%.2f",
                        obj, mid, ox * Gta2::FP_INV, oy * Gta2::FP_INV, oz * Gta2::FP_INV, d);
                    logged++;
                }
            }
            obj = *reinterpret_cast<void**>(o);
        }
    }

    // Dump summary per category
    std::vector<SceneTarget> tmp;
    for (int c = 1; c < static_cast<int>(Category::Count); ++c) {
        ScanScene(static_cast<Category>(c), tmp);
        AccessLog::FormatA(AccessLog::Level::Info, "SNAP", "  Category %d count=%u", c, static_cast<unsigned>(tmp.size()));
        for (size_t i = 0; i < tmp.size() && i < 5; ++i) {
            AccessLog::FormatW(AccessLog::Level::Debug, "SNAP",
                L"    [%u] %s (model=%d) at (%.2f,%.2f) dist=%.2f",
                static_cast<unsigned>(i + 1), tmp[i].name.c_str(), tmp[i].modelId,
                tmp[i].x * Gta2::FP_INV, tmp[i].y * Gta2::FP_INV, tmp[i].distBlocks);
        }
    }
    AccessLog::WriteA(AccessLog::Level::Info, "SNAP", "===============================================");
}

} // namespace Scanner
