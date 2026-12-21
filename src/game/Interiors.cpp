// Phase 9: Data-driven Interiors & Furniture system.
#include "game/Interiors.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

#include "core/Log.h"

namespace ag {

namespace {

// ---------------------------------------------------------------------------
// Minimal deterministic RNG (splitmix64 / xorshift32) for room furnishing
// ---------------------------------------------------------------------------
struct FurnRng {
    uint64_t state;
    explicit FurnRng(uint64_t s) : state(s ? s : 0x9E3779B97F4A7C15ull) {}
    uint64_t next64() {
        uint64_t z = (state += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    int range(int n) { return n <= 1 ? 0 : (int)(next64() % (uint64_t)n); }
    float unit() { return (float)((next64() >> 40) & 0xFFFFFFull) / 16777216.0f; }
};

// ---------------------------------------------------------------------------
// Minimal self-contained JSON parser for data/furniture/runtime_catalog.json
// ---------------------------------------------------------------------------
struct JVal {
    enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
    double num = 0.0;
    std::string str;
    std::vector<JVal> arr;
    std::unordered_map<std::string, JVal> obj;

    const JVal* get(const char* k) const {
        if (type != Obj) return nullptr;
        auto it = obj.find(k);
        return it == obj.end() ? nullptr : &it->second;
    }
    std::string asStr(const char* def = "") const { return type == Str ? str : def; }
    int asInt(int def = 0) const { return type == Num ? (int)std::llround(num) : def; }
    float asFlt(float def = 0.0f) const { return type == Num ? (float)num : def; }
};

class JParser {
public:
    explicit JParser(const std::string& s) : s_(s), p_(0) {}
    bool parse(JVal& out) {
        skipWs();
        return parseVal(out);
    }

private:
    const std::string& s_;
    size_t p_;

    void skipWs() {
        while (p_ < s_.size() && (s_[p_] == ' ' || s_[p_] == '\t' || s_[p_] == '\r' || s_[p_] == '\n')) ++p_;
    }
    bool parseVal(JVal& out) {
        skipWs();
        if (p_ >= s_.size()) return false;
        char c = s_[p_];
        if (c == '{') return parseObj(out);
        if (c == '[') return parseArr(out);
        if (c == '"') {
            out.type = JVal::Str;
            return parseStr(out.str);
        }
        if (c == 't' && s_.compare(p_, 4, "true") == 0) {
            out.type = JVal::Bool;
            out.num = 1.0;
            p_ += 4;
            return true;
        }
        if (c == 'f' && s_.compare(p_, 5, "false") == 0) {
            out.type = JVal::Bool;
            out.num = 0.0;
            p_ += 5;
            return true;
        }
        if (c == 'n' && s_.compare(p_, 4, "null") == 0) {
            out.type = JVal::Null;
            p_ += 4;
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            size_t start = p_;
            if (s_[p_] == '-') ++p_;
            while (p_ < s_.size() && ((s_[p_] >= '0' && s_[p_] <= '9') || s_[p_] == '.' ||
                                      s_[p_] == 'e' || s_[p_] == 'E' || s_[p_] == '+' || s_[p_] == '-'))
                ++p_;
            out.type = JVal::Num;
            out.num = std::strtod(s_.c_str() + start, nullptr);
            return true;
        }
        return false;
    }
    bool parseStr(std::string& out) {
        if (p_ >= s_.size() || s_[p_] != '"') return false;
        ++p_;
        out.clear();
        while (p_ < s_.size()) {
            char c = s_[p_++];
            if (c == '"') return true;
            if (c == '\\' && p_ < s_.size()) {
                char e = s_[p_++];
                if (e == '"' || e == '\\' || e == '/') out.push_back(e);
                else if (e == 'n') out.push_back('\n');
                else if (e == 't') out.push_back('\t');
                else if (e == 'r') out.push_back('\r');
                else out.push_back(e);
            } else {
                out.push_back(c);
            }
        }
        return false;
    }
    bool parseArr(JVal& out) {
        ++p_;
        out.type = JVal::Arr;
        out.arr.clear();
        skipWs();
        if (p_ < s_.size() && s_[p_] == ']') { ++p_; return true; }
        while (p_ < s_.size()) {
            JVal v;
            if (!parseVal(v)) return false;
            out.arr.push_back(std::move(v));
            skipWs();
            if (p_ < s_.size() && s_[p_] == ',') { ++p_; continue; }
            if (p_ < s_.size() && s_[p_] == ']') { ++p_; return true; }
            return false;
        }
        return false;
    }
    bool parseObj(JVal& out) {
        ++p_;
        out.type = JVal::Obj;
        out.obj.clear();
        skipWs();
        if (p_ < s_.size() && s_[p_] == '}') { ++p_; return true; }
        while (p_ < s_.size()) {
            skipWs();
            std::string k;
            if (!parseStr(k)) return false;
            skipWs();
            if (p_ >= s_.size() || s_[p_] != ':') return false;
            ++p_;
            JVal v;
            if (!parseVal(v)) return false;
            out.obj.emplace(std::move(k), std::move(v));
            skipWs();
            if (p_ < s_.size() && s_[p_] == ',') { ++p_; continue; }
            if (p_ < s_.size() && s_[p_] == '}') { ++p_; return true; }
            return false;
        }
        return false;
    }
};

inline bool ov1(int a0, int a1, int b0, int b1) { return a0 < b1 && b0 < a1; }

struct Box3 {
    int x0, z0, x1, z1, y0, y1, idx;
};
struct ClearRect {
    int x0, z0, x1, z1, idx;
};

inline void rotExtent(int sx, int sz, int yawDeg, int& ex, int& ez) {
    if (yawDeg == 0 || yawDeg == 180) {
        ex = sx;
        ez = sz;
    } else {
        ex = sz;
        ez = sx;
    }
}

bool isFurnishableKind(uint8_t kind) {
    switch (kind) {
        case world::BK_TOWER:
        case world::BK_OFFICE:
        case world::BK_APARTMENT:
        case world::BK_HOUSE:
        case world::BK_SHOP:
        case world::BK_WAREHOUSE:
        case world::BK_ATC_TOWER:
        case world::BK_HQ:
            return true;
        default:
            return false;
    }
}

uint8_t findPlasterPalette(const world::World& w) {
    for (int i = 1; i < 256; ++i) {
        if (w.palette[i].material == world::MAT_PLASTER) return (uint8_t)i;
    }
    return 1;
}

}  // namespace

// ===========================================================================
// Static helpers & exact 1:1 port of tools/furniturepack/rooms.py
// ===========================================================================

const char* Interiors::buildingKindStr(uint8_t kind) {
    switch (kind) {
        case world::BK_TOWER: return "tower";
        case world::BK_OFFICE: return "office";
        case world::BK_APARTMENT: return "apartment";
        case world::BK_HOUSE: return "house";
        case world::BK_SHOP: return "shop";
        case world::BK_WAREHOUSE: return "warehouse";
        case world::BK_HANGAR: return "hangar";
        case world::BK_ATC_TOWER: return "atc_tower";
        case world::BK_HQ: return "hq";
        default: return "storage";
    }
}

InteriorBudget Interiors::budgetForDetail(int interiorDetail) {
    InteriorBudget b;
    switch (interiorDetail) {
        case 0:  // Off
            b.streamRadiusM = 0.0f;
            b.floorWindow = 0;
            b.maxItemsPerBuilding = 0;
            b.maxDynamicBodies = 0;
            b.maxFurnishPerFrame = 0;
            b.maxCollidersPerFrame = 0;
            b.maxLights = 0;
            b.densityScale = 0.0f;
            break;
        case 1:  // Low (default on Low preset)
            b.streamRadiusM = 75.0f;
            b.floorWindow = 1;
            b.maxItemsPerBuilding = 72;
            b.maxDynamicBodies = 14;
            b.maxFurnishPerFrame = 3;
            b.maxCollidersPerFrame = 32;
            b.maxLights = 8;
            b.densityScale = 0.55f;
            break;
        case 2:  // Medium
            b.streamRadiusM = 90.0f;
            b.floorWindow = 2;
            b.maxItemsPerBuilding = 120;
            b.maxDynamicBodies = 28;
            b.maxFurnishPerFrame = 4;
            b.maxCollidersPerFrame = 48;
            b.maxLights = 20;
            b.densityScale = 0.80f;
            break;
        default:  // High (3)
            b.streamRadiusM = 110.0f;
            b.floorWindow = 3;
            b.maxItemsPerBuilding = 210;
            b.maxDynamicBodies = 48;
            b.maxFurnishPerFrame = 5;
            b.maxCollidersPerFrame = 64;
            b.maxLights = 36;
            b.densityScale = 1.00f;
            break;
    }
    return b;
}

std::vector<int> Interiors::detectFloors(const uint8_t* solid, int sy, int sv, int su,
                                         float solidFrac, float airFrac) {
    std::vector<int> floors;
    if (!solid || sy <= 2 || sv <= 0 || su <= 0) return floors;
    int v0 = sv, v1 = -1, u0 = su, u1 = -1;
    const size_t plane = (size_t)sv * (size_t)su;
    for (int y = 0; y < sy; ++y) {
        const uint8_t* p = solid + (size_t)y * plane;
        for (int v = 0; v < sv; ++v) {
            const uint8_t* row = p + (size_t)v * (size_t)su;
            for (int u = 0; u < su; ++u) {
                if (row[u]) {
                    if (v < v0) v0 = v;
                    if (v > v1) v1 = v;
                    if (u < u0) u0 = u;
                    if (u > u1) u1 = u;
                }
            }
        }
    }
    if (v1 < v0 || u1 < u0) return floors;
    ++v1;
    ++u1;
    const double area = (double)(v1 - v0) * (double)(u1 - u0);
    std::vector<double> frac((size_t)sy, 0.0);
    for (int y = 0; y < sy; ++y) {
        const uint8_t* p = solid + (size_t)y * plane;
        int cnt = 0;
        for (int v = v0; v < v1; ++v) {
            const uint8_t* row = p + (size_t)v * (size_t)su;
            for (int u = u0; u < u1; ++u)
                if (row[u]) ++cnt;
        }
        frac[(size_t)y] = (double)cnt / area;
    }
    for (int y = 0; y < sy - 2; ++y) {
        if (frac[(size_t)y] >= (double)solidFrac && frac[(size_t)(y + 1)] < (double)airFrac &&
            (floors.empty() || y - floors.back() > 4)) {
            floors.push_back(y + 1);
        }
    }
    return floors;
}

std::vector<DetectedRoom> Interiors::detectRoomsFromWalk(const uint8_t* walk, int sv, int su,
                                                         int floorY, int clear, int erode,
                                                         int minCells, int minDim) {
    std::vector<DetectedRoom> rooms;
    if (!walk || sv <= 0 || su <= 0) return rooms;
    const size_t N = (size_t)sv * (size_t)su;

    // 1. Box erosion (3x3 including diagonals), r iterations — identical to rooms._erode
    std::vector<uint8_t> cur(walk, walk + N);
    std::vector<uint8_t> nxt(N, 0);
    for (int it = 0; it < erode; ++it) {
        std::fill(nxt.begin(), nxt.end(), 0);
        for (int v = 1; v < sv - 1; ++v) {
            for (int u = 1; u < su - 1; ++u) {
                uint8_t ok = 1;
                for (int dv = -1; dv <= 1 && ok; ++dv)
                    for (int du = -1; du <= 1; ++du)
                        if (!cur[(size_t)(v + dv) * (size_t)su + (size_t)(u + du)]) { ok = 0; break; }
                nxt[(size_t)v * (size_t)su + (size_t)u] = ok;
            }
        }
        cur.swap(nxt);
    }

    // 2. Connected components (4-connected) — identical to rooms._label
    std::vector<int32_t> lab(N, 0);
    int nLab = 0;
    std::vector<std::pair<int, int>> st;
    st.reserve(256);
    static const int kDV[4] = {1, -1, 0, 0};
    static const int kDU[4] = {0, 0, 1, -1};
    for (int v = 0; v < sv; ++v) {
        for (int u = 0; u < su; ++u) {
            size_t idx = (size_t)v * (size_t)su + (size_t)u;
            if (!cur[idx] || lab[idx]) continue;
            ++nLab;
            lab[idx] = nLab;
            st.clear();
            st.emplace_back(v, u);
            while (!st.empty()) {
                auto [cv, cu] = st.back();
                st.pop_back();
                for (int d = 0; d < 4; ++d) {
                    int nv = cv + kDV[d], nu = cu + kDU[d];
                    if (nv >= 0 && nv < sv && nu >= 0 && nu < su) {
                        size_t ni = (size_t)nv * (size_t)su + (size_t)nu;
                        if (cur[ni] && !lab[ni]) {
                            lab[ni] = nLab;
                            st.emplace_back(nv, nu);
                        }
                    }
                }
            }
        }
    }

    // 3. Grow labels back inside walk — identical to rooms._grow(lab, walk, erode + 1)
    std::vector<int32_t> labNext(N, 0);
    for (int step = 0; step < erode + 1; ++step) {
        labNext = lab;
        for (int v = 0; v < sv; ++v) {
            for (int u = 0; u < su; ++u) {
                size_t idx = (size_t)v * (size_t)su + (size_t)u;
                if (lab[idx] != 0 || !walk[idx]) continue;
                int32_t cand = 0;
                // Exact order as rooms.py: (v-1,u), (v+1,u), (v,u-1), (v,u+1)
                if (v > 0 && lab[(size_t)(v - 1) * (size_t)su + (size_t)u] > 0)
                    cand = lab[(size_t)(v - 1) * (size_t)su + (size_t)u];
                else if (v + 1 < sv && lab[(size_t)(v + 1) * (size_t)su + (size_t)u] > 0)
                    cand = lab[(size_t)(v + 1) * (size_t)su + (size_t)u];
                else if (u > 0 && lab[(size_t)v * (size_t)su + (size_t)(u - 1)] > 0)
                    cand = lab[(size_t)v * (size_t)su + (size_t)(u - 1)];
                else if (u + 1 < su && lab[(size_t)v * (size_t)su + (size_t)(u + 1)] > 0)
                    cand = lab[(size_t)v * (size_t)su + (size_t)(u + 1)];
                if (cand > 0) labNext[idx] = cand;
            }
        }
        lab.swap(labNext);
    }

    // 4. Maximal inscribed rectangles (histogram method) per label — identical to rooms._max_rect
    std::vector<uint8_t> mask(N, 0);
    std::vector<int> h((size_t)su, 0);
    std::vector<std::pair<int, int>> hst;
    hst.reserve((size_t)su + 1);

    for (int r = 1; r <= nLab; ++r) {
        for (size_t i = 0; i < N; ++i) mask[i] = (lab[i] == r) ? 1 : 0;
        int firstArea = 0;
        for (int attempt = 0; attempt < 4; ++attempt) {
            std::fill(h.begin(), h.end(), 0);
            int best = 0;
            int bv0 = 0, bu0 = 0, bv1 = 0, bu1 = 0;
            for (int v = 0; v < sv; ++v) {
                const uint8_t* row = mask.data() + (size_t)v * (size_t)su;
                for (int u = 0; u < su; ++u) h[(size_t)u] = row[u] ? (h[(size_t)u] + 1) : 0;
                hst.clear();
                for (int u = 0; u <= su; ++u) {
                    int curH = (u < su) ? h[(size_t)u] : 0;
                    int start = u;
                    while (!hst.empty() && hst.back().second >= curH) {
                        int s = hst.back().first;
                        int hh = hst.back().second;
                        hst.pop_back();
                        int area = hh * (u - s);
                        if (area > best) {
                            best = area;
                            bv0 = v - hh + 1;
                            bu0 = s;
                            bv1 = v + 1;
                            bu1 = u;
                        }
                        start = s;
                    }
                    hst.emplace_back(start, curH);
                }
            }
            if (best == 0) break;
            int rw = bu1 - bu0;
            int rd = bv1 - bv0;
            if (best < minCells || std::min(rw, rd) < minDim) break;
            if (firstArea > 0 && best < std::max(minCells, (int)std::ceil(0.35 * (double)firstArea))) {
                // Match Python `area < max(min_cells, 0.35 * first)` strictly with double comparison
                if ((double)best < std::max((double)minCells, 0.35 * (double)firstArea)) break;
            }
            if (firstArea == 0) firstArea = best;

            DetectedRoom room;
            room.u0 = bu0;
            room.v0 = bv0;
            room.u1 = bu1;
            room.v1 = bv1;
            room.floorY = floorY;
            room.clear = clear;
            room.corridor = (std::min(rw, rd) * world::gVoxelSize) <= 1.6f + 1e-6f;
            rooms.push_back(std::move(room));

            for (int v = bv0; v < bv1; ++v)
                for (int u = bu0; u < bu1; ++u)
                    mask[(size_t)v * (size_t)su + (size_t)u] = 0;
        }
    }

    // 5. Detect doors along W, E, N, S borders — identical to rooms._doors_of
    auto scanSide = [&](DetectedRoom& rm, char side, int aStart, int aEnd) {
        int runStart = -1;
        auto flush = [&](int endPos) {
            if (runStart >= 0) {
                int len = endPos - runStart;
                if (len >= 2 && len <= 8) rm.doors.push_back(RoomDoor{side, runStart, endPos});
                runStart = -1;
            }
        };
        for (int a = aStart; a < aEnd; ++a) {
            bool ok = false;
            if (side == 'W') ok = (rm.u0 - 1 >= 0) && (walk[(size_t)a * (size_t)su + (size_t)(rm.u0 - 1)] != 0);
            else if (side == 'E') ok = (rm.u1 < su) && (walk[(size_t)a * (size_t)su + (size_t)rm.u1] != 0);
            else if (side == 'N') ok = (rm.v0 - 1 >= 0) && (walk[(size_t)(rm.v0 - 1) * (size_t)su + (size_t)a] != 0);
            else if (side == 'S') ok = (rm.v1 < sv) && (walk[(size_t)rm.v1 * (size_t)su + (size_t)a] != 0);
            if (ok) {
                if (runStart < 0) runStart = a;
            } else {
                flush(a);
            }
        }
        flush(aEnd);
    };

    for (DetectedRoom& rm : rooms) {
        scanSide(rm, 'W', rm.v0, rm.v1);
        scanSide(rm, 'E', rm.v0, rm.v1);
        scanSide(rm, 'N', rm.u0, rm.u1);
        scanSide(rm, 'S', rm.u0, rm.u1);
    }
    return rooms;
}

std::vector<DetectedRoom> Interiors::detectRooms(const uint8_t* solid, int sy, int sv, int su,
                                                 int floorY, int clear, int erode,
                                                 int minCells, int minDim) {
    if (!solid || floorY <= 0 || floorY >= sy || sv <= 0 || su <= 0) return {};
    const size_t plane = (size_t)sv * (size_t)su;
    const int top = std::min(sy, floorY + clear);
    std::vector<uint8_t> walk(plane, 0);
    const uint8_t* below = solid + (size_t)(floorY - 1) * plane;
    for (size_t i = 0; i < plane; ++i) {
        if (!below[i]) continue;
        bool blocked = false;
        for (int y = floorY; y < top; ++y) {
            if (solid[(size_t)y * plane + i]) { blocked = true; break; }
        }
        if (!blocked) walk[i] = 1;
    }
    return detectRoomsFromWalk(walk.data(), sv, su, floorY, clear, erode, minCells, minDim);
}

void Interiors::classifyRooms(const std::string& bkind, std::vector<DetectedRoom>& rooms,
                              int floorIndex, uint32_t seed) {
    std::vector<size_t> live;
    for (size_t i = 0; i < rooms.size(); ++i) {
        if (rooms[i].corridor) rooms[i].kind = "corridor";
        else live.push_back(i);
    }
    std::stable_sort(live.begin(), live.end(), [&](size_t a, size_t b) {
        return rooms[a].areaM2() > rooms[b].areaM2();
    });
    if (live.empty()) return;

    FurnRng rng((uint64_t)seed * 2654435761ull + (uint64_t)floorIndex * 97ull + 13ull);
    auto pick = [&](std::initializer_list<const char*> opts) -> const char* {
        int idx = rng.range((int)opts.size());
        return *(opts.begin() + idx);
    };

    if (bkind == "apartment" || bkind == "house") {
        static const char* kCyc[7] = {
            "living_room", "bedroom", "kitchen", "bedroom", "bedroom", "living_room", "kitchen"
        };
        int bigI = 0, smallI = 0;
        for (size_t idx : live) {
            if (rooms[idx].areaM2() >= 7.5f) {
                rooms[idx].kind = kCyc[bigI % 7];
                ++bigI;
            } else {
                rooms[idx].kind = (smallI % 2 == 0) ? "bathroom" : "storage";
                ++smallI;
            }
        }
    } else if (bkind == "office" || bkind == "tower") {
        for (size_t i = 0; i < live.size(); ++i) {
            DetectedRoom& r = rooms[live[i]];
            float a = r.areaM2();
            if (floorIndex == 0 && i == 0) r.kind = "lobby";
            else if (a >= 60.0f) r.kind = "office_open";
            else if (a >= 25.0f) r.kind = pick({"office_open", "meeting_room", "office_open"});
            else if (a >= 12.0f) r.kind = pick({"office_private", "meeting_room"});
            else if (a >= 6.0f) r.kind = pick({"office_private", "break_room"});
            else r.kind = "storage";
        }
    } else if (bkind == "shop") {
        for (size_t i = 0; i < live.size(); ++i) {
            DetectedRoom& r = rooms[live[i]];
            r.kind = (i == 0 || r.areaM2() >= 30.0f) ? "shop_floor" : "storage";
        }
    } else if (bkind == "warehouse") {
        for (size_t i = 0; i < live.size(); ++i) {
            DetectedRoom& r = rooms[live[i]];
            if (i == 0 || r.areaM2() >= 60.0f) r.kind = "warehouse_floor";
            else if (r.areaM2() >= 15.0f) r.kind = "workshop";
            else r.kind = "storage";
        }
    } else if (bkind == "hangar") {
        for (size_t i = 0; i < live.size(); ++i) {
            DetectedRoom& r = rooms[live[i]];
            if (i == 0 || r.areaM2() >= 150.0f) r.kind = "hangar_floor";
            else if (r.areaM2() >= 15.0f) r.kind = "workshop";
            else r.kind = "storage";
        }
    } else if (bkind == "hq" || bkind == "atc_tower") {
        for (size_t i = 0; i < live.size(); ++i) {
            DetectedRoom& r = rooms[live[i]];
            float a = r.areaM2();
            if (i == 0) r.kind = "control_room";
            else if (a >= 24.0f) r.kind = pick({"briefing_room", "barracks", "control_room"});
            else if (a >= 12.0f) r.kind = pick({"office_private", "locker_room", "barracks", "briefing_room"});
            else r.kind = "storage";
        }
    } else {
        for (size_t idx : live) rooms[idx].kind = "storage";
    }
}

std::vector<DetectedRoom> Interiors::subdivideVirtualRooms(const std::vector<DetectedRoom>& rooms,
                                                           int maxZoneDim) {
    std::vector<DetectedRoom> out;
    const int aisle = 4;  // 1.0 m walkway between virtual zones so doors/stairs are never blocked
    for (const DetectedRoom& rm : rooms) {
        if (rm.corridor || (rm.w() <= maxZoneDim && rm.d() <= maxZoneDim)) {
            out.push_back(rm);
            continue;
        }
        int nx = std::max(1, (rm.w() + maxZoneDim - 1) / maxZoneDim);
        int nz = std::max(1, (rm.d() + maxZoneDim - 1) / maxZoneDim);
        nx = std::min(nx, 3);
        nz = std::min(nz, 3);
        int cellW = (rm.w() - (nx - 1) * aisle) / nx;
        int cellD = (rm.d() - (nz - 1) * aisle) / nz;
        if (cellW < 10 || cellD < 10) {
            out.push_back(rm);
            continue;
        }
        for (int iz = 0; iz < nz; ++iz) {
            for (int ix = 0; ix < nx; ++ix) {
                DetectedRoom sub;
                sub.u0 = rm.u0 + ix * (cellW + aisle);
                sub.u1 = (ix == nx - 1) ? rm.u1 : (sub.u0 + cellW);
                sub.v0 = rm.v0 + iz * (cellD + aisle);
                sub.v1 = (iz == nz - 1) ? rm.v1 : (sub.v0 + cellD);
                sub.floorY = rm.floorY;
                sub.clear = rm.clear;
                sub.corridor = false;
                sub.isVirtual = true;
                sub.realWalls = 0;
                if (ix == 0 && (rm.realWalls & 1)) sub.realWalls |= 1;      // W
                if (iz == nz - 1 && (rm.realWalls & 2)) sub.realWalls |= 2; // S
                if (ix == nx - 1 && (rm.realWalls & 4)) sub.realWalls |= 4; // E
                if (iz == 0 && (rm.realWalls & 8)) sub.realWalls |= 8;      // N
                sub.kind = rm.kind;
                // Clip original doors that lie along this sub-zone's outer border
                for (const RoomDoor& dr : rm.doors) {
                    if (dr.side == 'W' && ix == 0 && ov1(dr.a0, dr.a1, sub.v0, sub.v1))
                        sub.doors.push_back({'W', std::max(dr.a0, sub.v0), std::min(dr.a1, sub.v1)});
                    else if (dr.side == 'E' && ix == nx - 1 && ov1(dr.a0, dr.a1, sub.v0, sub.v1))
                        sub.doors.push_back({'E', std::max(dr.a0, sub.v0), std::min(dr.a1, sub.v1)});
                    else if (dr.side == 'N' && iz == 0 && ov1(dr.a0, dr.a1, sub.u0, sub.u1))
                        sub.doors.push_back({'N', std::max(dr.a0, sub.u0), std::min(dr.a1, sub.u1)});
                    else if (dr.side == 'S' && iz == nz - 1 && ov1(dr.a0, dr.a1, sub.u0, sub.u1))
                        sub.doors.push_back({'S', std::max(dr.a0, sub.u0), std::min(dr.a1, sub.u1)});
                }
                out.push_back(std::move(sub));
            }
        }
    }
    return out;
}

// ===========================================================================
// Catalog + ACPR loader (ext default, automatic base fallback)
// ===========================================================================

bool Interiors::parseRuntimeCatalog(const std::string& jsonPath) {
    std::ifstream f(jsonPath, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    std::string text = ss.str();
    JVal root;
    JParser parser(text);
    if (!parser.parse(root) || root.type != JVal::Obj) return false;

    assets_.clear();
    assetById_.clear();
    variants_.clear();
    recipes_.clear();

    if (const JVal* ja = root.get("assets"); ja && ja->type == JVal::Arr) {
        assets_.reserve(ja->arr.size());
        for (const JVal& e : ja->arr) {
            FurnAssetDef a;
            if (auto* v = e.get("id")) a.id = v->asStr();
            if (auto* v = e.get("group")) a.group = v->asStr();
            if (auto* v = e.get("wall")) a.wallMode = v->asStr("free");
            if (auto* v = e.get("against_wall")) a.againstWall = v->asInt() != 0;
            if (auto* v = e.get("corner")) a.corner = v->asInt() != 0;
            if (auto* v = e.get("clearance_vox")) a.clearanceVox = v->asInt();
            if (auto* v = e.get("min_room_m2")) a.minRoomM2 = v->asFlt();
            if (auto* v = e.get("provides_surface")) a.providesSurface = v->asInt() != 0;
            if (auto* v = e.get("mount_height_vox")) a.mountHeightVox = v->asInt();
            if (auto* v = e.get("weight")) a.weight = std::max(0.05f, v->asFlt(1.0f));
            if (auto* v = e.get("default_flags")) a.defaultFlags = (uint16_t)v->asInt(1);
            if (auto* v = e.get("is_rug")) a.isRug = v->asInt() != 0;
            if (auto* v = e.get("is_emissive")) a.isEmissive = v->asInt() != 0;
            if (auto* v = e.get("is_door")) a.isDoor = v->asInt() != 0;
            if (auto* v = e.get("templates"); v && v->type == JVal::Arr) {
                for (const JVal& tv : v->arr) a.templates.push_back(tv.asInt());
            }
            int idx = (int)assets_.size();
            assetById_[a.id] = idx;
            assets_.push_back(std::move(a));
        }
    }

    if (const JVal* jv = root.get("variants"); jv && jv->type == JVal::Arr) {
        variants_.resize(jv->arr.size());
        for (size_t i = 0; i < jv->arr.size(); ++i) {
            const JVal& e = jv->arr[i];
            FurnVariantDef vd;
            int tid = i;
            if (auto* v = e.get("template_id")) tid = v->asInt((int)i);
            std::string aid;
            if (auto* v = e.get("asset_id")) aid = v->asStr();
            auto it = assetById_.find(aid);
            vd.assetIdx = (it != assetById_.end()) ? it->second : -1;
            vd.name = aid;
            if (auto* v = e.get("sx")) vd.sx = v->asInt();
            if (auto* v = e.get("sy")) vd.sy = v->asInt();
            if (auto* v = e.get("sz")) vd.sz = v->asInt();
            if (auto* v = e.get("mass_ext_kg")) vd.massKg = std::max(0.5f, v->asFlt(10.0f));
            if (auto* v = e.get("mass_scale_for_base")) vd.massScaleBase = std::max(0.05f, v->asFlt(1.0f));
            if (auto* v = e.get("surface_top_vox")) vd.surfaceY = v->asInt();
            if (vd.assetIdx >= 0) vd.emissive = assets_[(size_t)vd.assetIdx].isEmissive;
            if (tid >= 0 && tid < (int)variants_.size()) variants_[(size_t)tid] = std::move(vd);
        }
    }

    if (const JVal* jr = root.get("recipes"); jr && jr->type == JVal::Obj) {
        auto readList = [&](const JVal& obj, const char* key, std::vector<int>& dst) {
            if (const JVal* a = obj.get(key); a && a->type == JVal::Arr) {
                for (const JVal& s : a->arr) {
                    auto it = assetById_.find(s.asStr());
                    if (it != assetById_.end()) dst.push_back(it->second);
                }
            }
        };
        for (const auto& kv : jr->obj) {
            RoomRecipe rr;
            readList(kv.second, "anchors", rr.anchors);
            readList(kv.second, "walls", rr.walls);
            readList(kv.second, "free", rr.freeItems);
            readList(kv.second, "stacks", rr.stacks);
            readList(kv.second, "rugs", rr.rugs);
            readList(kv.second, "lights", rr.lights);
            readList(kv.second, "decor", rr.decor);
            recipes_[kv.first] = std::move(rr);
        }
    }
    return !assets_.empty() && !variants_.empty();
}

bool Interiors::init(const world::World& w, const MaterialTables& mt, const std::string& dataDir,
                     bool forceBaseFallback) {
    w_ = &w;
    mt_ = &mt;
    loaded_ = false;
    loadedBuildings_.clear();
    items_.clear();
    itemKeyList_.clear();
    keyToDense_.clear();
    liveDynBodies_.clear();
    bldGrid_.clear();
    bldIndexById_.clear();
    stats_ = InteriorStats{};

    std::string catPath = dataDir + "/runtime_catalog.json";
    if (!parseRuntimeCatalog(catPath)) {
        logf("interiors: failed to load catalog %s", catPath.c_str());
        return false;
    }

    bool wantExt = !forceBaseFallback && w.hasExtendedFurnitureMaterials && w.materials.size() >= world::MAT_COUNT;
    std::string pakPath = dataDir + (wantExt ? "/furniture_ext.props.bin" : "/furniture_base.props.bin");
    std::string err;
    templates_.clear();
    if (!world::loadPropTemplates(pakPath, templates_, err)) {
        // Automatic fallback to base pack if ext pack is missing
        if (wantExt) {
            wantExt = false;
            pakPath = dataDir + "/furniture_base.props.bin";
            if (!world::loadPropTemplates(pakPath, templates_, err)) {
                logf("interiors: failed to load %s (%s)", pakPath.c_str(), err.c_str());
                return false;
            }
        } else {
            logf("interiors: failed to load %s (%s)", pakPath.c_str(), err.c_str());
            return false;
        }
    }
    usingBaseFallback_ = !wantExt;

    // Inspect each template's voxels to derive flammability and verify variant dimensions
    for (size_t i = 0; i < templates_.size() && i < variants_.size(); ++i) {
        const world::PropTemplate& t = templates_[i];
        FurnVariantDef& vd = variants_[i];
        vd.name = t.name;
        if (vd.sx <= 0) vd.sx = t.sx;
        if (vd.sy <= 0) vd.sy = t.sy;
        if (vd.sz <= 0) vd.sz = t.sz;
        bool flam = false;
        bool emis = vd.emissive;
        for (uint8_t p : t.voxels) {
            if (!p) continue;
            uint8_t m = w.palette[p].material;
            if (m < w.materials.size() && w.materials[m].flammability >= 0.35f) flam = true;
            if (w.palette[p].emissive > 0 || (w.palette[p].flags & (world::PAL_ALWAYS_EMISSIVE | world::PAL_NIGHT_LIGHT)))
                emis = true;
        }
        vd.flammable = flam;
        vd.emissive = emis;
    }

    meshes_.assign(templates_.size(), MeshData{});
    meshBuilt_.assign(templates_.size(), 0);
    shapes_.assign(templates_.size(), JPH::ShapeRefC{});
    meshGen_ = 1;

    // Build 2D spatial hash of furnishable buildings (64 m cells)
    for (size_t i = 0; i < w.buildings.size(); ++i) {
        const world::Building& b = w.buildings[i];
        bldIndexById_[b.id] = i;
        if (!isFurnishableKind(b.kind)) continue;
        int c0x = (int)std::floor(b.x0 / 64.0f), c1x = (int)std::floor(b.x1 / 64.0f);
        int c0z = (int)std::floor(b.z0 / 64.0f), c1z = (int)std::floor(b.z1 / 64.0f);
        for (int cz = c0z; cz <= c1z; ++cz)
            for (int cx = c0x; cx <= c1x; ++cx)
                bldGrid_[packVoxel(cx, 0, cz)].push_back(b.id);
    }

    loaded_ = true;
    stats_.totalTemplates = (int)templates_.size();
    stats_.usingBaseFallback = usingBaseFallback_;
    logf("interiors: loaded %zu assets, %zu templates (%s), %zu room recipes",
         assets_.size(), templates_.size(), usingBaseFallback_ ? "base fallback" : "ext", recipes_.size());
    return true;
}

void Interiors::shutdown(Physics& phys) {
    auto& bi = phys.bi();
    for (auto& kv : items_) {
        if (!kv.second.bodyId.IsInvalid() && bi.IsAdded(kv.second.bodyId)) {
            bi.RemoveBody(kv.second.bodyId);
            bi.DestroyBody(kv.second.bodyId);
        }
        kv.second.bodyId = JPH::BodyID();
    }
    items_.clear();
    itemKeyList_.clear();
    keyToDense_.clear();
    liveDynBodies_.clear();
    loadedBuildings_.clear();
    stats_.loadedBuildings = 0;
    stats_.loadedFloors = 0;
    stats_.activeItems = 0;
    stats_.activeColliders = 0;
    stats_.burningItems = 0;
    loaded_ = false;
}

float Interiors::effectiveMassKg(int tid) const {
    if (tid < 0 || tid >= (int)variants_.size()) return 10.0f;
    const FurnVariantDef& vd = variants_[(size_t)tid];
    return usingBaseFallback_ ? (vd.massKg * vd.massScaleBase) : vd.massKg;
}

VoxelGrid Interiors::templateGrid(int tid) const {
    const world::PropTemplate& t = templates_[(size_t)tid];
    VoxelGrid g;
    g.vs = t.voxelSize;
    g.resize(t.sx, t.sy, t.sz);
    std::memcpy(g.v.data(), t.voxels.data(), std::min(g.v.size(), t.voxels.size()));
    return g;
}

const MeshData& Interiors::ensureMesh(int tid) {
    if (!meshBuilt_[(size_t)tid]) {
        VoxelGrid g = templateGrid(tid);
        meshGrid(g, mt_->lut, meshes_[(size_t)tid]);
        meshBuilt_[(size_t)tid] = 1;
        ++meshGen_;
        ++stats_.meshedTemplates;
    }
    return meshes_[(size_t)tid];
}

JPH::ShapeRefC Interiors::ensureShape(int tid) {
    if (!shapes_[(size_t)tid]) {
        VoxelGrid g = templateGrid(tid);
        std::vector<BoxCollider> boxes;
        decomposeBoxes(g, 4, boxes);
        MassInfo m = computeMass(g, *mt_);
        if (usingBaseFallback_ && tid < (int)variants_.size()) {
            m.mass = std::max(0.5f, m.mass * variants_[(size_t)tid].massScaleBase);
        }
        if (!boxes.empty()) shapes_[(size_t)tid] = makeBodyShape(boxes, m);
    }
    return shapes_[(size_t)tid];
}

// ===========================================================================
// Deterministic data-driven room furnisher
// ===========================================================================

std::vector<FurnPlacement> Interiors::furnishRoom(const DetectedRoom& room, uint32_t seed,
                                                  float density, int maxItems) const {
    std::vector<FurnPlacement> out;
    if (!loaded_ || density <= 0.01f || maxItems <= 0 || room.corridor) return out;
    const int rx = room.w() * 2;
    const int rz = room.d() * 2;
    const int clearF = room.clear * 2;
    if (rx < 6 || rz < 6 || clearF < 10) return out;

    const float areaM2 = room.areaM2();
    auto rit = recipes_.find(room.kind);
    if (rit == recipes_.end()) rit = recipes_.find("storage");
    if (rit == recipes_.end()) return out;
    const RoomRecipe& rec = rit->second;

    // Door keepout rectangles in 12.5 cm room-local coordinates (depth = 4 world vox = 8 furn vox)
    std::vector<ClearRect> keepouts;
    const int kDepth = (int)std::lround(1.0f / (0.5f * world::gVoxelSize));
    for (const RoomDoor& dr : room.doors) {
        int a0 = (dr.a0 - (dr.side == 'W' || dr.side == 'E' ? room.v0 : room.u0)) * 2;
        int a1 = (dr.a1 - (dr.side == 'W' || dr.side == 'E' ? room.v0 : room.u0)) * 2;
        if (dr.side == 'W') keepouts.push_back({0, a0, std::min(rx, kDepth), a1, -1});
        else if (dr.side == 'E') keepouts.push_back({std::max(0, rx - kDepth), a0, rx, a1, -1});
        else if (dr.side == 'N') keepouts.push_back({a0, 0, a1, std::min(rz, kDepth), -1});
        else keepouts.push_back({a0, std::max(0, rz - kDepth), a1, rz, -1});
    }

    std::vector<Box3> boxes;
    std::vector<ClearRect> reserved;
    FurnRng rng(seed);

    auto inside = [&](int x0, int z0, int x1, int z1, int y0, int y1) -> bool {
        return x0 >= 0 && z0 >= 0 && x1 <= rx && z1 <= rz && y0 >= 0 && y1 <= clearF;
    };
    auto freeBox = [&](int x0, int z0, int x1, int z1, int y0, int y1, bool floorItem, int ignoreIdx) -> bool {
        if (!inside(x0, z0, x1, z1, y0, y1)) return false;
        for (const Box3& b : boxes) {
            if (b.idx == ignoreIdx) continue;
            if (ov1(x0, x1, b.x0, b.x1) && ov1(z0, z1, b.z0, b.z1) && ov1(y0, y1, b.y0, b.y1)) return false;
        }
        const int doorClearY = (int)std::lround(2.25f / (0.5f * world::gVoxelSize));
        if (floorItem && y0 < doorClearY) {
            for (const ClearRect& k : keepouts) {
                if (ov1(x0, x1, k.x0, k.x1) && ov1(z0, z1, k.z0, k.z1)) return false;
            }
        }
        return true;
    };
    auto clearOk = [&](int x, int z, int ex, int ez, int yawDeg, int cVox, int ignoreIdx) -> bool {
        if (cVox <= 0) return true;
        int x0 = x, z0 = z, x1 = x + ex, z1 = z + ez;
        if (yawDeg == 0) { x0 = x + ex; x1 = x + ex + cVox; }
        else if (yawDeg == 180) { x0 = x - cVox; x1 = x; }
        else if (yawDeg == 90) { z0 = z - cVox; z1 = z; }
        else { z0 = z + ez; z1 = z + ez + cVox; }
        int cx0 = std::max(0, x0), cz0 = std::max(0, z0), cx1 = std::min(rx, x1), cz1 = std::min(rz, z1);
        int full = std::max(1, (x1 - x0) * (z1 - z0));
        if (cx1 <= cx0 || cz1 <= cz0 || (cx1 - cx0) * (cz1 - cz0) * 5 < full * 4) return false;
        for (const Box3& b : boxes) {
            if (b.idx == ignoreIdx || b.y0 >= 14) continue;
            if (ov1(cx0, cx1, b.x0, b.x1) && ov1(cz0, cz1, b.z0, b.z1)) return false;
        }
        return true;
    };
    auto commit = [&](int assetIdx, int tid, int x, int z, int y, int yawDeg, int parent, bool isLayer) -> int {
        const FurnAssetDef& a = assets_[(size_t)assetIdx];
        const FurnVariantDef& v = variants_[(size_t)tid];
        int ex = 0, ez = 0;
        rotExtent(v.sx, v.sz, yawDeg, ex, ez);
        FurnPlacement p;
        p.assetIdx = assetIdx;
        p.templateId = tid;
        p.x = x;
        p.z = z;
        p.ex = ex;
        p.ez = ez;
        p.y = y;
        p.h = v.sy;
        p.yawDeg = yawDeg;
        p.parent = parent;
        p.isLayer = isLayer;
        p.isEmissive = v.emissive || a.isEmissive;
        p.isDoor = a.isDoor;
        p.flammable = v.flammable;
        int idx = (int)out.size();
        out.push_back(p);
        if (!isLayer) {
            boxes.push_back({x, z, x + ex, z + ez, y, y + v.sy, idx});
            if (y == 0 && a.clearanceVox > 0) {
                int rx0 = x, rz0 = z, rx1 = x + ex, rz1 = z + ez;
                if (yawDeg == 0) { rx0 = x + ex; rx1 = x + ex + a.clearanceVox; }
                else if (yawDeg == 180) { rx0 = x - a.clearanceVox; rx1 = x; }
                else if (yawDeg == 90) { rz0 = z - a.clearanceVox; rz1 = z; }
                else { rz0 = z + ez; rz1 = z + ez + a.clearanceVox; }
                reserved.push_back({rx0, rz0, rx1, rz1, idx});
            }
        }
        return idx;
    };

    auto pickTemplate = [&](int assetIdx) -> int {
        const FurnAssetDef& a = assets_[(size_t)assetIdx];
        if (a.templates.empty()) return -1;
        return a.templates[(size_t)rng.range((int)a.templates.size())];
    };

    auto tryPlaceWall = [&](int assetIdx) -> bool {
        if ((int)out.size() >= maxItems) return false;
        const FurnAssetDef& a = assets_[(size_t)assetIdx];
        if (a.minRoomM2 > areaM2) return false;
        int tid = pickTemplate(assetIdx);
        if (tid < 0) return false;
        const FurnVariantDef& v = variants_[(size_t)tid];
        int mountY = std::max(0, a.mountHeightVox);
        if (mountY + v.sy > clearF) return false;

        int wallOrder[4] = {0, 1, 2, 3};  // 0=W(0), 1=S(90), 2=E(180), 3=N(270)
        for (int i = 3; i > 0; --i) std::swap(wallOrder[i], wallOrder[rng.range(i + 1)]);
        static const int kYaws[4] = {0, 90, 180, 270};
        for (int wi = 0; wi < 4; ++wi) {
            int w = wallOrder[wi];
            if ((room.realWalls & (1u << w)) == 0) continue;
            int yaw = kYaws[w];
            int ex = 0, ez = 0;
            rotExtent(v.sx, v.sz, yaw, ex, ez);
            if (ex > rx || ez > rz) continue;
            int span = (w == 0 || w == 2) ? (rz - ez) : (rx - ex);
            if (span < 0) continue;
            for (int tries = 0; tries < 8; ++tries) {
                int off = (span == 0) ? 0 : rng.range(span + 1);
                int x = (w == 0) ? 0 : (w == 2 ? (rx - ex) : off);
                int z = (w == 3) ? 0 : (w == 1 ? (rz - ez) : off);
                if (!freeBox(x, z, x + ex, z + ez, mountY, mountY + v.sy, mountY == 0, -1)) continue;
                bool inRes = false;
                if (mountY == 0 && v.sy > 2) {
                    for (const ClearRect& r : reserved)
                        if (ov1(x, x + ex, r.x0, r.x1) && ov1(z, z + ez, r.z0, r.z1)) { inRes = true; break; }
                }
                if (inRes) continue;
                if (mountY == 0 && !clearOk(x, z, ex, ez, yaw, a.clearanceVox, -1)) continue;
                commit(assetIdx, tid, x, z, mountY, yaw, -1, false);
                return true;
            }
        }
        return false;
    };

    auto tryPlaceFree = [&](int assetIdx, bool isLayer) -> bool {
        if ((int)out.size() >= maxItems) return false;
        const FurnAssetDef& a = assets_[(size_t)assetIdx];
        if (a.minRoomM2 > areaM2) return false;
        int tid = pickTemplate(assetIdx);
        if (tid < 0) return false;
        const FurnVariantDef& v = variants_[(size_t)tid];
        if (v.sy > clearF) return false;

        static const int kYaws[4] = {0, 90, 180, 270};
        for (int tries = 0; tries < 14; ++tries) {
            int yaw = kYaws[rng.range(4)];
            int ex = 0, ez = 0;
            rotExtent(v.sx, v.sz, yaw, ex, ez);
            if (ex > rx - 2 || ez > rz - 2) {
                if (ex > rx || ez > rz) continue;
            }
            int xMax = std::max(0, rx - ex);
            int zMax = std::max(0, rz - ez);
            int x = (xMax == 0) ? 0 : rng.range(xMax + 1);
            int z = (zMax == 0) ? 0 : rng.range(zMax + 1);
            if (isLayer) {
                if (!inside(x, z, x + ex, z + ez, 0, v.sy)) continue;
                // Keep rugs clear of door keepouts too
                bool hitKeep = false;
                for (const ClearRect& k : keepouts)
                    if (ov1(x, x + ex, k.x0, k.x1) && ov1(z, z + ez, k.z0, k.z1)) { hitKeep = true; break; }
                if (hitKeep) continue;
                commit(assetIdx, tid, x, z, 0, yaw, -1, true);
                return true;
            }
            if (!freeBox(x, z, x + ex, z + ez, 0, v.sy, true, -1)) continue;
            bool inRes = false;
            if (v.sy > 2) {
                for (const ClearRect& r : reserved)
                    if (ov1(x, x + ex, r.x0, r.x1) && ov1(z, z + ez, r.z0, r.z1)) { inRes = true; break; }
            }
            if (inRes) continue;
            if (!clearOk(x, z, ex, ez, yaw, a.clearanceVox, -1)) continue;
            commit(assetIdx, tid, x, z, 0, yaw, -1, false);
            return true;
        }
        return false;
    };

    // Scale target counts by area and density
    const int targetAnchors = std::max(1, (int)std::round(std::clamp(areaM2 / 14.0f, 1.0f, 5.0f) * density));
    const int targetWalls = (int)std::round(std::clamp(areaM2 / 10.0f, 1.0f, 7.0f) * density);
    const int targetFree = (int)std::round(std::clamp(areaM2 / 12.0f, 0.0f, 7.0f) * density);
    const int targetStacks = (int)std::round(std::clamp(areaM2 / 14.0f, 0.0f, 6.0f) * density);

    // 1. Rugs & floor mats — ONLY placed when density >= 0.70 (removed FIRST when density is reduced!)
    if (density >= 0.70f && !rec.rugs.empty() && areaM2 >= 9.0f) {
        int aIdx = rec.rugs[(size_t)rng.range((int)rec.rugs.size())];
        tryPlaceFree(aIdx, true);
    }

    // 2. Anchors (major furniture pieces)
    if (!rec.anchors.empty()) {
        for (int i = 0; i < targetAnchors && (int)out.size() < maxItems; ++i) {
            int aIdx = rec.anchors[(size_t)rng.range((int)rec.anchors.size())];
            if (assets_[(size_t)aIdx].againstWall) tryPlaceWall(aIdx);
            else if (!tryPlaceFree(aIdx, false)) tryPlaceWall(aIdx);
        }
    }

    // 3. Wall furniture
    if (!rec.walls.empty()) {
        for (int i = 0; i < targetWalls && (int)out.size() < maxItems; ++i) {
            int aIdx = rec.walls[(size_t)rng.range((int)rec.walls.size())];
            tryPlaceWall(aIdx);
        }
    }

    // 4. Free-standing furniture
    if (!rec.freeItems.empty()) {
        for (int i = 0; i < targetFree && (int)out.size() < maxItems; ++i) {
            int aIdx = rec.freeItems[(size_t)rng.range((int)rec.freeItems.size())];
            tryPlaceFree(aIdx, false);
        }
    }

    // 5. Surface-stacked items (monitors, lamps, books, dishes on tables/desks/counters)
    if (!rec.stacks.empty() && targetStacks > 0) {
        std::vector<int> surfaces;
        for (int i = 0; i < (int)out.size(); ++i) {
            const FurnPlacement& fp = out[(size_t)i];
            if (fp.isLayer) continue;
            const FurnAssetDef& pa = assets_[(size_t)fp.assetIdx];
            const FurnVariantDef& pv = variants_[(size_t)fp.templateId];
            if (pa.providesSurface && pv.surfaceY > 0 && fp.y + pv.surfaceY < clearF - 2) {
                surfaces.push_back(i);
            }
        }
        for (int i = 0; i < targetStacks && !surfaces.empty() && (int)out.size() < maxItems; ++i) {
            int sIdx = surfaces[(size_t)rng.range((int)surfaces.size())];
            const FurnPlacement& parent = out[(size_t)sIdx];
            const FurnVariantDef& pv = variants_[(size_t)parent.templateId];
            int aIdx = rec.stacks[(size_t)rng.range((int)rec.stacks.size())];
            int tid = pickTemplate(aIdx);
            if (tid < 0) continue;
            const FurnVariantDef& cv = variants_[(size_t)tid];
            int yaw = parent.yawDeg;
            int ex = 0, ez = 0;
            rotExtent(cv.sx, cv.sz, yaw, ex, ez);
            if (ex > parent.ex || ez > parent.ez) continue;
            int sy = parent.y + std::max(pv.surfaceY, parent.h);
            if (sy + cv.sy > clearF) continue;
            int dx = parent.ex - ex;
            int dz = parent.ez - ez;
            for (int tries = 0; tries < 6; ++tries) {
                int x = parent.x + (dx > 0 ? rng.range(dx + 1) : 0);
                int z = parent.z + (dz > 0 ? rng.range(dz + 1) : 0);
                if (!freeBox(x, z, x + ex, z + ez, sy, sy + cv.sy, false, sIdx)) continue;
                commit(aIdx, tid, x, z, sy, yaw, sIdx, false);
                break;
            }
        }
    }

    // 6. Ceiling light fixture (centered, only if clear ceiling height permits)
    if (!rec.lights.empty() && clearF >= 16 && (int)out.size() < maxItems) {
        int aIdx = rec.lights[(size_t)rng.range((int)rec.lights.size())];
        int tid = pickTemplate(aIdx);
        if (tid >= 0) {
            const FurnVariantDef& v = variants_[(size_t)tid];
            int ex = v.sx, ez = v.sz;
            int y = clearF - v.sy;
            if (y >= 14 && ex <= rx && ez <= rz) {
                int x = (rx - ex) / 2;
                int z = (rz - ez) / 2;
                if (freeBox(x, z, x + ex, z + ez, y, clearF, false, -1)) {
                    commit(aIdx, tid, x, z, y, 0, -1, false);
                }
            }
        }
    }

    return out;
}

// ===========================================================================
// Building scanning, lazy furnishing, optional interior walls & streaming
// ===========================================================================

Vec3 Interiors::itemOrigin(const FurnItem& it, Quat& rot) const {
    const world::PropTemplate& t = templates_[it.templateId];
    rot = Quat::axisAngle(Vec3(0, 1, 0), it.yaw);
    Vec3 local(-t.pivotX * t.voxelSize, 0.0f, -t.pivotZ * t.voxelSize);
    return it.pos + rot.rotate(local);
}

Mat4 Interiors::itemModel(const FurnItem& it) const {
    Quat r;
    Vec3 o = itemOrigin(it, r);
    const world::PropTemplate& t = templates_[it.templateId];
    return Mat4::translation(o) * Mat4::rotation(r) * Mat4::scale(Vec3(t.voxelSize));
}

bool Interiors::scanBuildingFloors(const world::Building& b, VoxelWorld& vw,
                                   std::vector<int>& outFloors) const {
    outFloors.clear();
    int su = b.aabbMax[0] - b.aabbMin[0];
    int sy = b.aabbMax[1] - b.aabbMin[1];
    int sv = b.aabbMax[2] - b.aabbMin[2];
    if (su <= 4 || sy <= 6 || sv <= 4) return false;
    // Require all four horizontal corners of building to be in loaded regions
    if (!vw.regionLoadedAtVoxel(b.aabbMin[0], b.aabbMin[2]) ||
        !vw.regionLoadedAtVoxel(b.aabbMax[0] - 1, b.aabbMin[2]) ||
        !vw.regionLoadedAtVoxel(b.aabbMin[0], b.aabbMax[2] - 1) ||
        !vw.regionLoadedAtVoxel(b.aabbMax[0] - 1, b.aabbMax[2] - 1)) {
        return false;
    }

    // Fast strided floor-fraction scan over tight solid footprint (handles courtyards/refinery buildings)
    std::vector<int> rowCnt((size_t)sy, 0);
    int minU = su, maxU = -1, minV = sv, maxV = -1;
    for (int y = 0; y < sy; ++y) {
        int wy = b.aabbMin[1] + y;
        int cnt = 0;
        for (int v = 0; v < sv; v += 2) {
            int wz = b.aabbMin[2] + v;
            for (int u = 0; u < su; u += 2) {
                if (vw.get(b.aabbMin[0] + u, wy, wz) != 0) {
                    ++cnt;
                    if (u < minU) minU = u;
                    if (u > maxU) maxU = u;
                    if (v < minV) minV = v;
                    if (v > maxV) maxV = v;
                }
            }
        }
        rowCnt[(size_t)y] = cnt;
    }
    if (maxU < minU || maxV < minV) return false;
    int sampleCount = ((maxU - minU) / 2 + 1) * ((maxV - minV) / 2 + 1);
    if (sampleCount <= 0) return false;
    const float invSamples = 1.0f / (float)sampleCount;
    // Find the highest solid slab (the roof) so we NEVER furnish rooftops!
    int topRoofY = -1;
    for (int y = sy - 1; y >= 0; --y) {
        if ((float)rowCnt[(size_t)y] * invSamples >= 0.12f) { topRoofY = y; break; }
    }
    for (int y = 0; y < sy - 2; ++y) {
        if (topRoofY >= 0 && y + 4 > topRoofY) break;  // exclude rooftop slab (must have roof/ceiling above)
        float f0 = (float)rowCnt[(size_t)y] * invSamples;
        float f1 = (float)rowCnt[(size_t)(y + 1)] * invSamples;
        if (f0 >= 0.35f && f1 < 0.45f && (outFloors.empty() || y - outFloors.back() > 4)) {
            outFloors.push_back(y + 1);
        }
    }
    if (outFloors.empty() && sy >= 6) {
        // Industrial / refinery buildings with thin ground slabs or open bays
        for (int y = 0; y < sy - 4; ++y) {
            float f0 = (float)rowCnt[(size_t)y] * invSamples;
            float f1 = (float)rowCnt[(size_t)(y + 1)] * invSamples;
            if (f0 >= 0.18f && f1 < 0.55f) {
                outFloors.push_back(y + 1);
                break;
            }
        }
    }
    return true;
}

void Interiors::buildVirtualPartitionWalls(const world::Building& b,
                                           const std::vector<DetectedRoom>& zones,
                                           int floorY, int clear, VoxelWorld& vw) {
    uint8_t plasterPal = findPlasterPalette(*w_);
    int wallH = std::max(4, std::min(clear - 1, 10));
    int wy0 = b.aabbMin[1] + floorY;
    for (const DetectedRoom& z : zones) {
        if (!z.isVirtual) continue;
        // Build thin 1-voxel non-load-bearing plaster partition along East & South borders with a 4-voxel doorway
        int wuE = b.aabbMin[0] + z.u1;
        if (wuE < b.aabbMax[0] - 2) {
            int midV = (z.v0 + z.v1) / 2;
            for (int v = z.v0; v < z.v1; ++v) {
                if (v >= midV - 2 && v < midV + 2) continue;  // 1.0 m doorway
                int wz = b.aabbMin[2] + v;
                if (vw.get(wuE, wy0 - 1, wz) == 0) continue;  // must sit on slab
                for (int dy = 0; dy < wallH; ++dy) {
                    if (vw.get(wuE, wy0 + dy, wz) == 0) {
                        if (vw.set(wuE, wy0 + dy, wz, plasterPal)) ++stats_.interiorWallVoxels;
                    }
                }
            }
        }
        int wzS = b.aabbMin[2] + z.v1;
        if (wzS < b.aabbMax[2] - 2) {
            int midU = (z.u0 + z.u1) / 2;
            for (int u = z.u0; u < z.u1; ++u) {
                if (u >= midU - 2 && u < midU + 2) continue;  // 1.0 m doorway
                int wu = b.aabbMin[0] + u;
                if (vw.get(wu, wy0 - 1, wzS) == 0) continue;
                for (int dy = 0; dy < wallH; ++dy) {
                    if (vw.get(wu, wy0 + dy, wzS) == 0) {
                        if (vw.set(wu, wy0 + dy, wzS, plasterPal)) ++stats_.interiorWallVoxels;
                    }
                }
            }
        }
    }
}

int Interiors::furnishFloor(const world::Building& b, LoadedBuilding& lb, int floorIdx,
                            VoxelWorld& vw, Destruction* dest, Physics* phys,
                            const InteriorBudget& bud, bool buildWalls) {
    if (floorIdx < 0 || floorIdx >= (int)lb.floorYs.size()) return 0;
    if (lb.floors.count(floorIdx)) return 0;

    int su = b.aabbMax[0] - b.aabbMin[0];
    int sv = b.aabbMax[2] - b.aabbMin[2];
    int sy = b.aabbMax[1] - b.aabbMin[1];
    int floorY = lb.floorYs[(size_t)floorIdx];
    int clear = (floorIdx + 1 < (int)lb.floorYs.size())
                    ? std::max(6, lb.floorYs[(size_t)(floorIdx + 1)] - floorY - 2)
                    : std::max(6, std::min(12, sy - floorY - 3));
    int topY = std::min(sy, floorY + clear);
    int headTop = std::min(topY, floorY + 8);  // 2.0 m standing headroom (ignores 2-3 vox thick ceiling slabs)

    // Build 2D walkable grid directly from VoxelWorld (only 1 floor slice!)
    std::vector<uint8_t> walk((size_t)sv * (size_t)su, 0);
    int wyBelow = b.aabbMin[1] + floorY - 1;
    for (int v = 0; v < sv; ++v) {
        int wz = b.aabbMin[2] + v;
        for (int u = 0; u < su; ++u) {
            int wu = b.aabbMin[0] + u;
            if (vw.get(wu, wyBelow, wz) == 0) continue;
            bool blocked = false;
            for (int y = floorY; y < headTop; ++y) {
                if (vw.get(wu, b.aabbMin[1] + y, wz) != 0) { blocked = true; break; }
            }
            if (!blocked) walk[(size_t)v * (size_t)su + (size_t)u] = 1;
        }
    }

    auto rooms = detectRoomsFromWalk(walk.data(), sv, su, floorY, clear);
    if (rooms.empty()) rooms = detectRoomsFromWalk(walk.data(), sv, su, floorY, clear, 1, 16, 3);
    uint32_t floorSeed = b.id * 2654435761u ^ ((uint32_t)floorIdx * 2246822519u) ^ w_->manifest.seed;
    classifyRooms(buildingKindStr(b.kind), rooms, floorIdx, floorSeed);
    auto zones = subdivideVirtualRooms(rooms, 32);

    LoadedFloor lf;
    lf.floorIdx = floorIdx;
    lf.floorY = floorY;
    lf.centerW = Vec3((b.x0 + b.x1) * 0.5f, (float)(b.aabbMin[1] + floorY) * world::gVoxelSize,
                      (b.z0 + b.z1) * 0.5f);
    lf.radiusM = 0.5f * std::hypot(b.x1 - b.x0, b.z1 - b.z0);

    if (buildWalls && !zones.empty()) {
        buildVirtualPartitionWalls(b, zones, floorY, clear, vw);
        lf.wallsBuilt = true;
        for (DetectedRoom& z : zones) z.realWalls = 0xF;
    }

    // Fair per-floor cap so one large floor never starves other floors in the active window
    int existingInBld = 0;
    for (const auto& kv : lb.floors) existingInBld += kv.second.generatedCount;
    int windowFloors = std::max(1, std::min((int)lb.floorYs.size(), 2 * bud.floorWindow + 1));
    int perFloorCap = std::max(28, bud.maxItemsPerBuilding / windowFloors);
    int remainingCap = std::min(perFloorCap, std::max(0, bud.maxItemsPerBuilding - existingInBld));
    if (remainingCap <= 0) return 0;

    int spawned = 0;
    uint16_t localIdx = 0;
    const float kHalf = 0.5f * world::gVoxelSize;

    for (size_t zi = 0; zi < zones.size() && remainingCap > 0; ++zi) {
        const DetectedRoom& rm = zones[zi];
        uint32_t rSeed = floorSeed ^ ((uint32_t)zi * 3266489917u + 0x9E3779B9u);
        int roomsLeft = std::max(1, (int)(zones.size() - zi)); int perRoomCap = std::min(remainingCap, std::max(2, (remainingCap + roomsLeft - 1) / roomsLeft));
        auto placements = furnishRoom(rm, rSeed, bud.densityScale, perRoomCap);

        float roomBaseX = (float)(b.aabbMin[0] + rm.u0) * world::gVoxelSize;
        float roomBaseY = (float)(b.aabbMin[1] + rm.floorY) * world::gVoxelSize;
        float roomBaseZ = (float)(b.aabbMin[2] + rm.v0) * world::gVoxelSize;

        for (const FurnPlacement& fp : placements) {
            uint64_t key = ((uint64_t)b.id << 24) | ((uint64_t)(floorIdx & 0xFF) << 16) | (uint64_t)localIdx;
            ++localIdx;

            ++lf.generatedCount;
            auto dit = deltas_.find(key);
            if (dit != deltas_.end() && dit->second.state == 1) {
                --remainingCap;
                continue;  // previously destroyed
            }

            FurnItem item;
            item.key = key;
            item.buildingId = b.id;
            item.floorIdx = (uint16_t)floorIdx;
            item.templateId = (uint16_t)fp.templateId;
            item.assetIdx = fp.assetIdx;
            item.pos = Vec3(roomBaseX + ((float)fp.x + 0.5f * (float)fp.ex) * kHalf,
                            roomBaseY + (float)fp.y * kHalf,
                            roomBaseZ + ((float)fp.z + 0.5f * (float)fp.ez) * kHalf);
            item.yaw = (float)fp.yawDeg * (3.14159265f / 180.0f);
            item.massKg = effectiveMassKg(fp.templateId);
            item.maxHp = std::clamp(item.massKg * 3.5f, 45.0f, 320.0f);
            item.hp = item.maxHp;
            item.halfExt = Vec3((float)fp.ex * 0.5f * kHalf, (float)fp.h * 0.5f * kHalf, (float)fp.ez * 0.5f * kHalf);
            item.isLayer = fp.isLayer;
            item.isEmissive = fp.isEmissive;
            item.isDoor = fp.isDoor;
            item.flammable = fp.flammable;

            if (dit != deltas_.end() && dit->second.state == 2) {
                item.pos = Vec3(dit->second.x, dit->second.y, dit->second.z);
                item.yaw = dit->second.yaw;
                item.moved = true;
            }

            // Ensure template mesh lazily
            ensureMesh(item.templateId);

            // Add static Jolt collider (rugs/layers skip collider so player walks smoothly)
            if (phys && !item.isLayer) {
                JPH::ShapeRefC sh = ensureShape(item.templateId);
                if (sh) {
                    Quat rot;
                    Vec3 orig = itemOrigin(item, rot);
                    uint32_t dense = (uint32_t)itemKeyList_.size();
                    itemKeyList_.push_back(key);
                    keyToDense_[key] = dense;
                    JPH::BodyCreationSettings bcs(sh.GetPtr(), toJR(orig), toJ(rot),
                                                  JPH::EMotionType::Static, Layers::STATIC);
                    bcs.mUserData = makeUserData(BodyTag::Furniture, dense);
                    bcs.mFriction = 0.6f;
                    JPH::BodyID bid = phys->bi().CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
                    if (!bid.IsInvalid()) {
                        item.bodyId = bid;
                        ++stats_.activeColliders;
                    }
                }
            }

            lf.totalMassKg += item.massKg;
            lf.itemKeys.push_back(key);
            items_.emplace(key, std::move(item));
            ++spawned;
            --remainingCap;
        }
    }

    if (dest && lf.totalMassKg > 0.0f) {
        dest->structural().addLiveLoad(lf.centerW, lf.radiusM, lf.totalMassKg);
    }

    lb.floors.emplace(floorIdx, std::move(lf));
    ++stats_.loadedFloors;
    stats_.activeItems = (int)items_.size();
    return spawned;
}

void Interiors::unloadFloor(LoadedBuilding& lb, int floorIdx, Physics& phys) {
    auto it = lb.floors.find(floorIdx);
    if (it == lb.floors.end()) return;
    auto& bi = phys.bi();
    for (uint64_t key : it->second.itemKeys) {
        auto iit = items_.find(key);
        if (iit == items_.end()) continue;
        if (!iit->second.bodyId.IsInvalid()) {
            bi.RemoveBody(iit->second.bodyId);
            bi.DestroyBody(iit->second.bodyId);
            --stats_.activeColliders;
        }
        items_.erase(iit);
    }
    lb.floors.erase(it);
    stats_.loadedFloors = std::max(0, stats_.loadedFloors - 1);
    stats_.activeItems = (int)items_.size();
}

void Interiors::unloadBuilding(uint32_t buildingId, Physics& phys) {
    auto it = loadedBuildings_.find(buildingId);
    if (it == loadedBuildings_.end()) return;
    std::vector<int> fids;
    for (const auto& kv : it->second.floors) fids.push_back(kv.first);
    for (int fi : fids) unloadFloor(it->second, fi, phys);
    loadedBuildings_.erase(it);
    stats_.loadedBuildings = (int)loadedBuildings_.size();
}

int Interiors::furnishBuildingSync(uint32_t buildingId, VoxelWorld& vw, Destruction* dest,
                                   Physics* phys, int interiorDetail, bool buildWalls) {
    if (!loaded_ || interiorDetail <= 0) return 0;
    auto it = bldIndexById_.find(buildingId);
    if (it == bldIndexById_.end()) return 0;
    const world::Building& b = w_->buildings[it->second];
    if (!isFurnishableKind(b.kind)) return 0;

    LoadedBuilding& lb = loadedBuildings_[buildingId];
    lb.buildingId = buildingId;
    if (!lb.floorsScanned) {
        if (!scanBuildingFloors(b, vw, lb.floorYs)) return 0;
        lb.floorsScanned = true;
    }
    InteriorBudget bud = budgetForDetail(interiorDetail);
    int total = 0;
    for (int fi = 0; fi < (int)lb.floorYs.size(); ++fi) {
        total += furnishFloor(b, lb, fi, vw, dest, phys, bud, buildWalls);
    }
    stats_.loadedBuildings = (int)loadedBuildings_.size();
    return total;
}

void Interiors::update(const Vec3& focus, float dt, VoxelWorld& vw, Destruction& dest,
                       Physics& phys, const Settings& settings) {
    if (!loaded_) return;
    auto t0 = std::chrono::steady_clock::now();

    const int detail = settings.gameplay.interiorDetail;
    const bool buildWalls = settings.gameplay.interiorWalls != 0;

    // If Interior Detail was turned Off or changed, rebuild cleanly
    if (detail != lastDetailSetting_ || buildWalls != (lastWallsSetting_ != 0)) {
        if (lastDetailSetting_ >= 0) {
            std::vector<uint32_t> allIds;
            for (const auto& kv : loadedBuildings_) allIds.push_back(kv.first);
            for (uint32_t id : allIds) unloadBuilding(id, phys);
        }
        lastDetailSetting_ = detail;
        lastWallsSetting_ = buildWalls ? 1 : 0;
    }

    if (detail <= 0) {
        stats_.lastUpdateMs = 0.0f;
        return;
    }

    const InteriorBudget bud = budgetForDetail(detail);
    const float dropR = bud.streamRadiusM + 24.0f;

    // 1. Unload buildings beyond drop radius
    std::vector<uint32_t> toUnload;
    for (const auto& kv : loadedBuildings_) {
        auto bit = bldIndexById_.find(kv.first);
        if (bit == bldIndexById_.end()) { toUnload.push_back(kv.first); continue; }
        const world::Building& b = w_->buildings[bit->second];
        float cx = (b.x0 + b.x1) * 0.5f, cz = (b.z0 + b.z1) * 0.5f;
        float dist = std::max(0.0f, std::hypot(cx - focus.x, cz - focus.z) - 0.5f * std::hypot(b.x1 - b.x0, b.z1 - b.z0));
        if (dist > dropR) toUnload.push_back(kv.first);
    }
    for (uint32_t id : toUnload) unloadBuilding(id, phys);

    // 2. Find nearby buildings within streamRadiusM and furnish up to maxFurnishPerFrame floors
    int c0x = (int)std::floor((focus.x - bud.streamRadiusM) / 64.0f);
    int c1x = (int)std::floor((focus.x + bud.streamRadiusM) / 64.0f);
    int c0z = (int)std::floor((focus.z - bud.streamRadiusM) / 64.0f);
    int c1z = (int)std::floor((focus.z + bud.streamRadiusM) / 64.0f);

    std::vector<std::pair<float, uint32_t>> cand;
    std::unordered_set<uint32_t> seen;
    for (int cz = c0z; cz <= c1z; ++cz) {
        for (int cx = c0x; cx <= c1x; ++cx) {
            auto git = bldGrid_.find(packVoxel(cx, 0, cz));
            if (git == bldGrid_.end()) continue;
            for (uint32_t bid : git->second) {
                if (!seen.insert(bid).second) continue;
                const world::Building& b = w_->buildings[bldIndexById_[bid]];
                float cxB = (b.x0 + b.x1) * 0.5f, czB = (b.z0 + b.z1) * 0.5f;
                float halfDiag = 0.5f * std::hypot(b.x1 - b.x0, b.z1 - b.z0);
                float dist = std::max(0.0f, std::hypot(cxB - focus.x, czB - focus.z) - halfDiag);
                if (dist <= bud.streamRadiusM) cand.emplace_back(dist, bid);
            }
        }
    }
    std::sort(cand.begin(), cand.end());

    struct CandPlan {
        uint32_t bid;
        float dist;
        int bestFloor;
        int fMin;
        int fMax;
    };
    std::vector<CandPlan> plans;
    plans.reserve(cand.size());
    for (const auto& [dist, bid] : cand) {
        const world::Building& b = w_->buildings[bldIndexById_[bid]];
        LoadedBuilding& lb = loadedBuildings_[bid];
        lb.buildingId = bid;
        if (!lb.floorsScanned) {
            if (!scanBuildingFloors(b, vw, lb.floorYs)) continue;
            lb.floorsScanned = true;
        }
        if (lb.floorYs.empty()) continue;

        int playerVoxY = (int)std::floor(focus.y / world::gVoxelSize) - b.aabbMin[1];
        int bestFloor = 0;
        int bestDiff = 1000000;
        for (int fi = 0; fi < (int)lb.floorYs.size(); ++fi) {
            int diff = std::abs(lb.floorYs[(size_t)fi] - playerVoxY);
            if (diff < bestDiff) { bestDiff = diff; bestFloor = fi; }
        }
        int fMin = std::max(0, bestFloor - bud.floorWindow);
        int fMax = std::min((int)lb.floorYs.size() - 1, bestFloor + bud.floorWindow);
        // Unload floors outside the active vertical window so upper floors get their own item budget
        if (lb.floorYs.size() > (size_t)(2 * bud.floorWindow + 1)) {
            std::vector<int> dropFloors;
            for (const auto& fkv : lb.floors) {
                if (fkv.first < fMin || fkv.first > fMax) dropFloors.push_back(fkv.first);
            }
            for (int df : dropFloors) unloadFloor(lb, df, phys);
        }
        plans.push_back({bid, dist, bestFloor, fMin, fMax});
    }

    // Pass 1: furnish the player's current floor (bestFloor) across all nearby buildings FIRST
    int floorsFurnishedThisFrame = 0;
    for (const auto& cp : plans) {
        if (floorsFurnishedThisFrame >= bud.maxFurnishPerFrame) break;
        const world::Building& b = w_->buildings[bldIndexById_[cp.bid]];
        LoadedBuilding& lb = loadedBuildings_[cp.bid];
        if (lb.floors.count(cp.bestFloor)) continue;
        InteriorBudget localBud = bud;
        if (cp.dist > bud.streamRadiusM * 0.65f) localBud.densityScale *= 0.65f;
        furnishFloor(b, lb, cp.bestFloor, vw, &dest, &phys, localBud, buildWalls);
        ++floorsFurnishedThisFrame;
    }

    // Pass 2: furnish adjacent floors (+/-1, +/-2, ...) radiating outward from bestFloor
    for (int off = 1; off <= bud.floorWindow && floorsFurnishedThisFrame < bud.maxFurnishPerFrame; ++off) {
        for (const auto& cp : plans) {
            if (floorsFurnishedThisFrame >= bud.maxFurnishPerFrame) break;
            const world::Building& b = w_->buildings[bldIndexById_[cp.bid]];
            LoadedBuilding& lb = loadedBuildings_[cp.bid];
            InteriorBudget localBud = bud;
            if (cp.dist > bud.streamRadiusM * 0.65f) localBud.densityScale *= 0.65f;
            int tries[2] = {cp.bestFloor + off, cp.bestFloor - off};
            for (int fi : tries) {
                if (floorsFurnishedThisFrame >= bud.maxFurnishPerFrame) break;
                if (fi < cp.fMin || fi > cp.fMax || lb.floors.count(fi)) continue;
                furnishFloor(b, lb, fi, vw, &dest, &phys, localBud, buildWalls);
                ++floorsFurnishedThisFrame;
            }
        }
    }

    // 3. Fire spread on flammable furniture (every 0.25 s)
    if (settings.gameplay.fireSpread) {
        fireAccum_ += dt;
        if (fireAccum_ >= 0.25f) {
            updateFire(fireAccum_, dest, phys);
            fireAccum_ = 0.0f;
        }
    }

    // 4. Support-loss check (every 0.35 s): if floor slab beneath furniture is destroyed, convert to falling body
    supportAccum_ += dt;
    if (supportAccum_ >= 0.35f) {
        checkSupportLoss(vw, dest, phys, bud.maxDynamicBodies);
        supportAccum_ = 0.0f;
    }

    stats_.loadedBuildings = (int)loadedBuildings_.size();
    stats_.activeItems = (int)items_.size();

    auto t1 = std::chrono::steady_clock::now();
    float ms = std::chrono::duration<float, std::milli>(t1 - t0).count();
    stats_.lastUpdateMs = ms;
    if (ms > stats_.maxUpdateMs) stats_.maxUpdateMs = ms;
}

// ===========================================================================
// Rendering & interior lighting
// ===========================================================================

void Interiors::visible(const Vec3& cam, float radius, std::vector<PropDraw>& out) const {
    if (!loaded_ || items_.empty()) return;
    const float r2 = radius * radius;
    for (const auto& kv : items_) {
        const FurnItem& it = kv.second;
        if (it.destroyed) continue;
        float dx = it.pos.x - cam.x, dy = it.pos.y - cam.y, dz = it.pos.z - cam.z;
        if (dx * dx + dy * dy + dz * dz > r2) continue;
        if (!meshBuilt_[it.templateId]) continue;
        out.push_back(PropDraw{it.templateId, itemModel(it)});
    }
}

void Interiors::collectLights(const Vec3& cam, float radius, int maxLights, float night,
                              std::vector<LightSource>& out) const {
    if (!loaded_ || maxLights <= 0 || items_.empty()) return;
    const float r2 = radius * radius;
    std::vector<std::pair<float, const FurnItem*>> nearL;
    for (const auto& kv : items_) {
        const FurnItem& it = kv.second;
        if (it.destroyed || !it.isEmissive) continue;
        float dx = it.pos.x - cam.x, dy = it.pos.y - cam.y, dz = it.pos.z - cam.z;
        float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 <= r2) nearL.emplace_back(d2, &it);
    }
    if (nearL.empty()) return;
    if ((int)nearL.size() > maxLights) {
        std::partial_sort(nearL.begin(), nearL.begin() + maxLights, nearL.end());
        nearL.resize((size_t)maxLights);
    }
    float intensity = 1.4f + 1.8f * night;
    for (const auto& [d2, it] : nearL) {
        LightSource ls;
        ls.p = it->pos + Vec3(0.0f, it->halfExt.y, 0.0f);
        ls.radius = 7.5f;
        ls.color = Vec3(1.0f, 0.86f, 0.68f) * intensity;
        ls.spotCos = 2.0f;  // omni point light
        out.push_back(ls);
    }
}

// ===========================================================================
// Destruction, fire, interaction & bot cover
// ===========================================================================

int Interiors::itemIndexFromUserData(uint64_t ud) const {
    if (tagOf(ud) != BodyTag::Furniture) return -1;
    uint64_t id = idOf(ud);
    return (id < itemKeyList_.size()) ? (int)id : -1;
}

uint64_t Interiors::itemKeyFromUserData(uint64_t ud) const {
    int idx = itemIndexFromUserData(ud);
    return (idx >= 0) ? itemKeyList_[(size_t)idx] : 0;
}

int Interiors::liveDynBodyCount(const Destruction& dest) {
    const auto& bodies = dest.bodies();
    liveDynBodies_.erase(
        std::remove_if(liveDynBodies_.begin(), liveDynBodies_.end(),
                       [&](uint32_t id) { return bodies.find(id) == bodies.end(); }),
        liveDynBodies_.end());
    return (int)liveDynBodies_.size();
}

void Interiors::shatterItemToDebris(const FurnItem& fi, const Vec3& impulseOrigin,
                                    float speed, Destruction& dest) const {
    const world::PropTemplate& t = templates_[fi.templateId];
    Quat rot;
    Vec3 orig = itemOrigin(fi, rot);
    int totalSolid = std::max(1, (int)t.solid);
    int targetDebris = std::clamp(totalSolid / 8, 6, 22);
    int step = std::max(1, totalSolid / targetDebris);
    Rng rng((uint32_t)(fi.key ^ (fi.key >> 32) ^ 0x5A17u));
    int seen = 0, spawned = 0;
    uint8_t samplePal = 1;
    for (int y = 0; y < t.sy && spawned < targetDebris; ++y) {
        for (int z = 0; z < t.sz && spawned < targetDebris; ++z) {
            for (int x = 0; x < t.sx && spawned < targetDebris; ++x) {
                uint8_t pal = t.at(x, y, z);
                if (!pal) continue;
                samplePal = pal;
                if ((seen++ % step) != 0) continue;
                Vec3 local(((float)x + 0.5f) * t.voxelSize,
                           ((float)y + 0.5f) * t.voxelSize,
                           ((float)z + 0.5f) * t.voxelSize);
                Vec3 wp = orig + rot.rotate(local);
                Vec3 away = wp - impulseOrigin;
                float d = length(away);
                Vec3 dir = (d > 0.05f) ? (away / d) : rng.unitSphere();
                Debris db;
                db.p = wp;
                db.v = dir * (speed * rng.range(0.55f, 1.35f)) + Vec3(0.0f, rng.range(1.2f, 4.5f), 0.0f) + rng.unitSphere() * 1.5f;
                db.q = rot;
                db.w = rng.unitSphere() * rng.range(3.0f, 12.0f);
                db.size = t.voxelSize * rng.range(1.1f, 1.7f);
                db.maxLife = rng.range(6.0f, 11.0f);
                db.palette = pal;
                db.material = w_->palette[pal].material;
                dest.debris().spawn(db);
                ++spawned;
            }
        }
    }
    dest.fx().push_back(FxEvent{FxType::Break, fi.pos + Vec3(0, fi.halfExt.y, 0), Vec3(0, 1, 0),
                                std::max(0.5f, fi.halfExt.x), w_->palette[samplePal].material, samplePal,
                                std::max(4, spawned)});
}

uint32_t Interiors::convertItem(uint64_t key, Destruction& dest, Physics& phys,
                                const Vec3& vel, const Vec3& angVel, int maxDynBodies) {
    auto it = items_.find(key);
    if (it == items_.end() || it->second.destroyed) return 0;
    FurnItem& fi = it->second;

    if (!fi.bodyId.IsInvalid()) {
        phys.bi().RemoveBody(fi.bodyId);
        phys.bi().DestroyBody(fi.bodyId);
        fi.bodyId = JPH::BodyID();
        stats_.activeColliders = std::max(0, stats_.activeColliders - 1);
    }
    fi.destroyed = true;
    fi.burning = false;
    deltas_[key] = FurnDelta{1, fi.pos.x, fi.pos.y, fi.pos.z, fi.yaw};

    // Track ONLY live dynamic furniture bodies (pruning despawned/baked ones)
    int liveFurn = liveDynBodyCount(dest);
    int curBodies = (int)dest.bodies().size();
    bool underCap = (liveFurn < maxDynBodies) && (curBodies < maxDynBodies + 32);
    if (underCap && !fi.isLayer) {
        Quat r;
        Vec3 orig = itemOrigin(fi, r);
        VoxelGrid g = templateGrid(fi.templateId);
        uint32_t bid = dest.spawnBody(g, orig, r, vel, angVel, 1);
        if (bid != 0) {
            liveDynBodies_.push_back(bid);
            ++stats_.dynamicConverted;
            return bid;
        }
    }

    // Never silently vanish: shatter actual template voxels into visible flying debris cubes!
    shatterItemToDebris(fi, fi.pos - normalize(vel + Vec3(0, 0.1f, 0)) * 0.5f,
                        std::clamp(length(vel), 3.0f, 16.0f), dest);
    return 0;
}

void Interiors::blast(const Vec3& center, float radius, float power, Destruction& dest,
                      Physics& phys, const Settings& settings) {
    if (!loaded_ || items_.empty()) return;
    InteriorBudget bud = budgetForDetail(settings.gameplay.interiorDetail);
    float reach = radius * 2.2f;
    float reach2 = reach * reach;
    std::vector<uint64_t> hit;
    for (const auto& kv : items_) {
        if (kv.second.destroyed) continue;
        Vec3 d = (kv.second.pos + Vec3(0, kv.second.halfExt.y, 0)) - center;
        if (dot(d, d) <= reach2) hit.push_back(kv.first);
    }
    if (hit.empty()) return;
    Rng rng((uint32_t)(center.x * 17.0f + center.z * 31.0f));
    for (uint64_t key : hit) {
        auto it = items_.find(key);
        if (it == items_.end() || it->second.destroyed) continue;
        FurnItem fiCopy = it->second;
        Vec3 itemCenter = fiCopy.pos + Vec3(0, fiCopy.halfExt.y, 0);
        Vec3 r = itemCenter - center;
        float dist = std::max(0.3f, length(r));
        float f = std::max(0.0f, 1.0f - dist / reach);
        Vec3 dir = normalize(normalize(r) + Vec3(0, 0.55f, 0));
        Vec3 vel = dir * (16.0f * power * f + 2.5f);
        Vec3 ang = rng.unitSphere() * (6.0f * f);

        // Ground-zero items shatter immediately into flying voxel splinters!
        if (dist < radius * 0.45f && power >= 1.0f) {
            FurnItem& fi = it->second;
            if (!fi.bodyId.IsInvalid()) {
                phys.bi().RemoveBody(fi.bodyId);
                phys.bi().DestroyBody(fi.bodyId);
                fi.bodyId = JPH::BodyID();
                stats_.activeColliders = std::max(0, stats_.activeColliders - 1);
            }
            fi.destroyed = true;
            fi.burning = false;
            deltas_[key] = FurnDelta{1, fi.pos.x, fi.pos.y, fi.pos.z, fi.yaw};
            shatterItemToDebris(fiCopy, center, 10.0f * power + 4.0f, dest);
        } else {
            // Mid-range items convert to dynamic VoxelBody AND get carved/broken by the blast!
            uint32_t bid = convertItem(key, dest, phys, vel, ang, bud.maxDynamicBodies);
            if (bid != 0 && dist < radius * 1.45f) {
                float dmgR = std::max(0.65f, radius * 0.85f);
                dest.damageBody(bid, center, dmgR, power * 1.45f);
            }
        }
        if (fiCopy.flammable && dist < radius * 1.15f && settings.gameplay.fireSpread) {
            dest.ignite(fiCopy.pos, 1.2f);
        }
    }
}

bool Interiors::bulletHit(const Vec3& point, const Vec3& dir, float energy, Destruction& dest,
                          Physics& phys, const Settings& settings, uint64_t exactKey) {
    if (!loaded_ || items_.empty()) return false;
    InteriorBudget bud = budgetForDetail(settings.gameplay.interiorDetail);
    uint64_t bestKey = 0;
    if (exactKey != 0) {
        auto it = items_.find(exactKey);
        if (it != items_.end() && !it->second.destroyed) bestKey = exactKey;
    }
    if (!bestKey) {
        float bestD2 = 1.1f * 1.1f;
        for (const auto& kv : items_) {
            const FurnItem& fi = kv.second;
            if (fi.destroyed) continue;
            Vec3 c = fi.pos + Vec3(0, fi.halfExt.y, 0);
            Vec3 d = c - point;
            float d2 = dot(d, d);
            if (d2 < bestD2) {
                bestD2 = d2;
                bestKey = kv.first;
            }
        }
    }
    if (!bestKey) return false;
    FurnItem& fiRef = items_[bestKey];
    float dmg = energy * 0.012f;  // Rifle (~4000 J -> 48 dmg): light chairs break in 1-2 shots, heavy desks/cabinets in 3-6
    fiRef.hp -= dmg;
    if (fiRef.hp > 0.0f && energy < 10000.0f) {
        // Realistic progressive impact: spawn 2-3 small material chips + bullet-hit FX without exploding the whole item!
        const world::PropTemplate& tmpl = templates_[fiRef.templateId];
        uint8_t samplePal = 1;
        for (uint8_t p : tmpl.voxels) { if (p) { samplePal = p; break; } }
        Rng rng((uint32_t)(bestKey ^ (uint64_t)(fiRef.hp * 13.0f)));
        for (int c = 0; c < 3; ++c) {
            Vec3 v = (-normalize(dir) * rng.range(1.5f, 4.0f)) + rng.unitSphere() * 1.5f + Vec3(0, 1.0f, 0);
            Debris d;
            d.p = point;
            d.v = v;
            d.q = Quat::axisAngle(rng.unitSphere(), rng.range(0.0f, 6.28f));
            d.w = rng.unitSphere() * rng.range(2.0f, 9.0f);
            d.size = tmpl.voxelSize * 0.85f;
            d.palette = samplePal;
            d.material = w_->palette[samplePal].material;
            d.maxLife = rng.range(4.0f, 7.0f);
            dest.debris().spawn(d);
        }
        dest.fx().push_back(FxEvent{FxType::BulletHit, point, -normalize(dir), 0.2f,
                                    w_->palette[samplePal].material, samplePal, 3});
        return true;
    }

    float speed = std::clamp(std::sqrt(std::max(1.0f, energy) / 260.0f), 1.4f, 6.5f);
    uint32_t bid = convertItem(bestKey, dest, phys, normalize(dir) * speed + Vec3(0, 0.7f, 0),
                               Vec3(0.8f, 1.2f, -0.6f), bud.maxDynamicBodies);
    if (bid != 0) {
        // Localized realistic voxel dent at impact point (not obliterating the whole piece!)
        float dmgR = (energy >= 8000.0f) ? 0.34f : 0.18f;
        float dmgP = (energy >= 8000.0f) ? 0.75f : 0.38f;
        dest.damageBody(bid, point + normalize(dir) * 0.08f, dmgR, dmgP);
    }
    return true;
}

void Interiors::ignite(const Vec3& center, float radius) {
    if (!loaded_ || items_.empty()) return;
    float r2 = radius * radius;
    for (auto& kv : items_) {
        FurnItem& fi = kv.second;
        if (fi.destroyed || !fi.flammable || fi.burning) continue;
        Vec3 d = (fi.pos + Vec3(0, fi.halfExt.y, 0)) - center;
        if (dot(d, d) <= r2) {
            fi.burning = true;
            fi.burnTime = 6.5f;
        }
    }
}

void Interiors::updateFire(float dt, Destruction& dest, Physics& phys) {
    int burnCount = 0;
    std::vector<Vec3> spreadCenters;
    std::vector<uint64_t> burnedOut;

    for (auto& kv : items_) {
        FurnItem& fi = kv.second;
        if (fi.destroyed || !fi.burning) continue;
        ++burnCount;
        fi.burnTime -= dt;
        dest.fx().push_back(FxEvent{FxType::Flame, fi.pos + Vec3(0, fi.halfExt.y, 0), Vec3(0, 1, 0),
                                    std::max(0.4f, fi.halfExt.x), 0, 0, 1});
        spreadCenters.push_back(fi.pos + Vec3(0, fi.halfExt.y, 0));
        if (fi.burnTime <= 0.0f) burnedOut.push_back(kv.first);
    }

    // Spread fire to adjacent flammable furniture within 1.8 m & adjacent world voxels
    for (const Vec3& sc : spreadCenters) {
        ignite(sc, 1.8f);
        dest.ignite(sc, 0.9f);
    }

    for (uint64_t key : burnedOut) {
        auto it = items_.find(key);
        if (it == items_.end()) continue;
        FurnItem& fi = it->second;
        if (!fi.bodyId.IsInvalid()) {
            phys.bi().RemoveBody(fi.bodyId);
            phys.bi().DestroyBody(fi.bodyId);
            fi.bodyId = JPH::BodyID();
            stats_.activeColliders = std::max(0, stats_.activeColliders - 1);
        }
        fi.burning = false;
        fi.destroyed = true;
        deltas_[key] = FurnDelta{1, fi.pos.x, fi.pos.y, fi.pos.z, fi.yaw};
        dest.fx().push_back(FxEvent{FxType::Burnout, fi.pos, Vec3(0, 1, 0), 0.6f, 0, 0, 1});
    }
    stats_.burningItems = std::max(0, burnCount - (int)burnedOut.size());
}

void Interiors::checkSupportLoss(VoxelWorld& vw, Destruction& dest, Physics& phys, int maxDynBodies) {
    std::vector<uint64_t> unsupported;
    for (const auto& kv : items_) {
        const FurnItem& fi = kv.second;
        if (fi.destroyed || fi.isLayer) continue;
        // Ceiling-mounted lights check voxel above; floor items check voxel below
        int vx = (int)std::floor(fi.pos.x / world::gVoxelSize);
        int vz = (int)std::floor(fi.pos.z / world::gVoxelSize);
        int vyBelow = (int)std::floor((fi.pos.y - 0.10f) / world::gVoxelSize);
        if (!vw.regionLoadedAtVoxel(vx, vz)) continue;
        // Skip items sitting on top of another furniture surface (y > floor + 0.3 m) if floor below is intact
        bool supported = (vw.get(vx, vyBelow, vz) != 0) ||
                         (vw.get(vx, vyBelow - 1, vz) != 0) ||
                         (vw.get(vx, vyBelow - 2, vz) != 0) ||
                         (vw.get(vx, vyBelow - 3, vz) != 0);
        if (!supported) unsupported.push_back(kv.first);
    }
    for (uint64_t key : unsupported) {
        convertItem(key, dest, phys, Vec3(0, -0.5f, 0), Vec3(0.4f, 0.2f, -0.3f), maxDynBodies);
    }
}

bool Interiors::interact(const Vec3& eye, const Vec3& fwd, Destruction& dest, Physics& phys,
                         std::string& outPrompt) {
    if (!loaded_ || items_.empty()) return false;
    uint64_t bestKey = 0;
    float bestScore = 3.2f;
    for (const auto& kv : items_) {
        const FurnItem& fi = kv.second;
        if (fi.destroyed || fi.isLayer) continue;
        Vec3 to = (fi.pos + Vec3(0, fi.halfExt.y, 0)) - eye;
        float dist = length(to);
        if (dist > 3.2f || dist < 0.2f) continue;
        float align = dot(to / dist, fwd);
        if (align < 0.78f) continue;
        float score = dist * (1.2f - 0.4f * align);
        if (score < bestScore) {
            bestScore = score;
            bestKey = kv.first;
        }
    }
    if (!bestKey) return false;
    FurnItem& fi = items_[bestKey];
    if (fi.isDoor) {
        fi.doorOpen = !fi.doorOpen;
        fi.yaw += fi.doorOpen ? (3.14159265f * 0.5f) : (-3.14159265f * 0.5f);
        fi.moved = true;
        if (!fi.bodyId.IsInvalid()) {
            Quat rot;
            Vec3 orig = itemOrigin(fi, rot);
            phys.bi().SetPositionAndRotation(fi.bodyId, toJR(orig), toJ(rot), JPH::EActivation::DontActivate);
        }
        deltas_[bestKey] = FurnDelta{2, fi.pos.x, fi.pos.y, fi.pos.z, fi.yaw};
        outPrompt = fi.doorOpen ? "Opened interior door" : "Closed interior door";
        return true;
    }
    // Push light furniture as a dynamic body
    if (fi.massKg <= 90.0f) {
        convertItem(bestKey, dest, phys, normalize(Vec3(fwd.x, 0.15f, fwd.z)) * 4.5f,
                    Vec3(0.5f, 1.2f, 0.3f), 24);
        outPrompt = "Pushed furniture";
        return true;
    }
    return false;
}

bool Interiors::findCoverNear(const Vec3& pos, const Vec3& threatPos, float radius, Vec3& outCover) const {
    if (!loaded_ || items_.empty()) return false;
    Vec3 threatDir = threatPos - pos;
    float tLen = length(threatDir);
    if (tLen < 1.0f) return false;
    threatDir = threatDir / tLen;

    float bestD2 = radius * radius;
    bool found = false;
    for (const auto& kv : items_) {
        const FurnItem& fi = kv.second;
        if (fi.destroyed || fi.isLayer || fi.halfExt.y < 0.30f || fi.massKg < 12.0f) continue;
        if (std::abs(fi.pos.y - pos.y) > 1.8f) continue;
        Vec3 d = fi.pos - pos;
        float d2 = d.x * d.x + d.z * d.z;
        if (d2 < bestD2) {
            bestD2 = d2;
            // Stand on the side opposite the threat
            outCover = Vec3(fi.pos.x - threatDir.x * (fi.halfExt.x + 0.65f),
                            fi.pos.y,
                            fi.pos.z - threatDir.z * (fi.halfExt.z + 0.65f));
            found = true;
        }
    }
    return found;
}

// ===========================================================================
// Phase 7 live load interface
// ===========================================================================

float Interiors::buildingFurnitureMassKg(uint32_t buildingId) const {
    auto it = loadedBuildings_.find(buildingId);
    if (it == loadedBuildings_.end()) return 0.0f;
    float total = 0.0f;
    for (const auto& kv : it->second.floors) total += kv.second.totalMassKg;
    return total;
}

void Interiors::applyLiveLoadToStructure(uint32_t buildingId, StructuralManager& sm) const {
    auto it = loadedBuildings_.find(buildingId);
    if (it == loadedBuildings_.end()) return;
    for (const auto& kv : it->second.floors) {
        if (kv.second.totalMassKg > 0.0f) {
            sm.addLiveLoad(kv.second.centerW, kv.second.radiusM, kv.second.totalMassKg);
        }
    }
}

// ===========================================================================
// Sparse persistence (ACIN v1)
// ===========================================================================

bool Interiors::saveDeltas(const std::string& path) const {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const char magic[4] = {'A', 'C', 'I', 'N'};
    uint32_t version = 1;
    uint32_t count = (uint32_t)deltas_.size();
    std::fwrite(magic, 1, 4, f);
    std::fwrite(&version, 4, 1, f);
    std::fwrite(&count, 4, 1, f);
    for (const auto& kv : deltas_) {
        uint64_t key = kv.first;
        const FurnDelta& d = kv.second;
        std::fwrite(&key, 8, 1, f);
        std::fwrite(&d.state, 1, 1, f);
        std::fwrite(&d.x, 4, 1, f);
        std::fwrite(&d.y, 4, 1, f);
        std::fwrite(&d.z, 4, 1, f);
        std::fwrite(&d.yaw, 4, 1, f);
    }
    std::fclose(f);
    return true;
}

bool Interiors::loadDeltas(const std::string& path) {
    deltas_.clear();
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    char magic[4] = {};
    uint32_t version = 0, count = 0;
    if (std::fread(magic, 1, 4, f) != 4 || std::memcmp(magic, "ACIN", 4) != 0 ||
        std::fread(&version, 4, 1, f) != 1 || version != 1 ||
        std::fread(&count, 4, 1, f) != 1) {
        std::fclose(f);
        return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        uint64_t key = 0;
        FurnDelta d;
        if (std::fread(&key, 8, 1, f) != 1 ||
            std::fread(&d.state, 1, 1, f) != 1 ||
            std::fread(&d.x, 4, 1, f) != 1 ||
            std::fread(&d.y, 4, 1, f) != 1 ||
            std::fread(&d.z, 4, 1, f) != 1 ||
            std::fread(&d.yaw, 4, 1, f) != 1) {
            std::fclose(f);
            return false;
        }
        deltas_[key] = d;
    }
    std::fclose(f);
    return true;
}



int Interiors::extinguish(const Vec3& center, float radius) {
    const float r2 = radius * radius;
    int count = 0;
    for (auto& kv : items_) {
        auto& fi = kv.second;
        if (!fi.burning) continue;
        if (length2(fi.pos - center) <= r2) {
            fi.burning = false;
            ++count;
        }
    }
    if (count > 0) stats_.burningItems = std::max(0, stats_.burningItems - count);
    return count;
}

}  // namespace ag
