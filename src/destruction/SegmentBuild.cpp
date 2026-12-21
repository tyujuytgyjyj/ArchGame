#include "destruction/SegmentBuild.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <numeric>
#include <unordered_map>
#include <cstdio>
#include <cstdlib>

#include "destruction/StructuralGraph.h"

namespace ag {

JointStrength jointStrength(const MaterialTables& mt, uint8_t pal) {
    const uint8_t m = mt.material[pal];
    const StructMatSpec& s = structuralMaterialSpec(m);
    if (!s.loadBearing) return {0.025e6f, 1.0e6f, 0.05e6f};  // 50% adhesion scale (was 0.05/2.0/0.10 MPa)
    // tension / bending across a joint is what its ties, anchors, mortar or welds take (connectionPa); a
    // material without an explicit joint strength (sheet metal, stone) falls back to a quarter of its tensile strength
    const float t = s.connectionPa > 0.0f ? s.connectionPa : 0.25f * s.tensilePa;
    const float sh = s.shearPa > 0.0f ? s.shearPa : 0.5f * t;
    // Compression: what a storey's members carry before they crush or buckle under a dynamic load. The static
    // model's compressivePa is tuned for the intact building (every type stands with a safety factor >= 1.5 under
    // its calibrated capacities) and is about twice a real crushing strength; a falling block meets the real one.
    // Concrete 30 MPa, reinforced concrete 42 MPa (with its bars), brick masonry 12, stone 35, timber 20 along the
    // grain, steel 160 MPa (solid voxel steel stands in for hollow sections that buckle well below yield).
    // Tension / bending and shear across a joint between two storey-bay segments: likewise the real values, which is
    // what reinforcement and stirrups give a section (a slab with ~0.4 % steel: ~2 MPa over its whole area), not the
    // static model's connection strengths (10 / 14 MPa for reinforced concrete).
    float c = s.compressivePa, tt = t, ss = sh;
    switch (m) {
        case 1: c = 30.0e6f; tt = 0.5e6f; ss = 1.0e6f; break;     // concrete (plain)
        case 2: c = 42.0e6f; tt = 2.5e6f; ss = 2.5e6f; break;     // reinforced concrete
        case 3: c = 12.0e6f; tt = 0.2e6f; ss = 0.4e6f; break;     // brick masonry (mortar)
        case 5: c = 160.0e6f; tt = 120.0e6f; ss = 80.0e6f; break; // steel (bolted / welded connections)
        case 6: c = 20.0e6f; tt = 3.0e6f; ss = 1.5e6f; break;     // wood (nailed / bolted)
        case 8: c = 35.0e6f; tt = 0.3e6f; ss = 0.6e6f; break;     // stone
        case 10: c = 30.0e6f; tt = 10.0e6f; ss = 5.0e6f; break;   // sheet metal
        case 14: c = 60.0e6f; tt = 3.0e6f; ss = 4.0e6f; break;    // foundation
        case 21: c = 160.0e6f; tt = 120.0e6f; ss = 80.0e6f; break; // pipe steel
        default: c = std::min(c, 0.45f * s.compressivePa); tt = 0.25f * t; ss = 0.25f * sh; return {tt, c, ss}; // already scaled 0.5x in materialTable()
    }
    constexpr float kJointScale = 0.5f;
    return {tt * kJointScale, c * kJointScale, ss * kJointScale};
}

namespace {

struct Dsu {
    std::vector<int> p;
    explicit Dsu(int n) : p((size_t)n) { std::iota(p.begin(), p.end(), 0); }
    int find(int x) { while (p[(size_t)x] != x) { p[(size_t)x] = p[(size_t)p[(size_t)x]]; x = p[(size_t)x]; } return x; }
};

inline uint64_t pairKey(int a, int b, int axis) {
    // a may be -1 (world): shift by one so it fits unsigned
    return ((uint64_t)(uint32_t)(a + 1) << 34) | ((uint64_t)(uint32_t)(b + 1) << 2) | (uint64_t)axis;
}

}  // namespace

void buildSegmentAssembly(const SegBuildInput& in, const MaterialTables& mt, SegBuildOutput& out) {
    using Clock = std::chrono::steady_clock;
    auto msSince = [](Clock::time_point a) { return std::chrono::duration<double, std::milli>(Clock::now() - a).count(); };
    const auto t0 = Clock::now();
    const VoxelGrid& g = in.grid;
    const int sx = g.sx, sy = g.sy, sz = g.sz;
    out.comps.clear();
    out.joints.clear();
    if (sx <= 0 || sy <= 0 || sz <= 0) return;

    // ---- tile lookup per axis ---------------------------------------------------------------
    auto tileOf = [](const std::vector<int>& edges, int n) {
        std::vector<int> t((size_t)n, 0);
        int k = 0;
        for (int i = 0; i < n; ++i) {
            while (k + 2 < (int)edges.size() && i >= edges[(size_t)k + 1]) ++k;
            t[(size_t)i] = k;
        }
        return t;
    };
    const std::vector<int> ty = tileOf(in.yEdges, sy), tx = tileOf(in.xEdges, sx), tz = tileOf(in.zEdges, sz);
    const int nbx = std::max(1, (int)in.xEdges.size() - 1), nbz = std::max(1, (int)in.zEdges.size() - 1);
    const int nby = std::max(1, (int)in.yEdges.size() - 1);
    const int nTiles = nby * nbx * nbz;
    auto tileAt = [&](int x, int y, int z) { return (ty[(size_t)y] * nbx + tx[(size_t)x]) * nbz + tz[(size_t)z]; };

    // ---- 1. connected components inside each tile (6-connected; uint16 tile-local labels) -----
    const size_t N = (size_t)sx * sy * sz;
    std::vector<uint16_t> lab(N, 0);
    std::vector<int> tileCount((size_t)nTiles, 0);
    std::vector<uint32_t> stack;
    for (int bi = 0; bi < nby; ++bi)
        for (int xi = 0; xi < nbx; ++xi)
            for (int zi = 0; zi < nbz; ++zi) {
                const int y0 = in.yEdges[(size_t)bi], y1 = in.yEdges[(size_t)bi + 1];
                const int x0 = in.xEdges[(size_t)xi], x1 = in.xEdges[(size_t)xi + 1];
                const int z0 = in.zEdges[(size_t)zi], z1 = in.zEdges[(size_t)zi + 1];
                const int tile = (bi * nbx + xi) * nbz + zi;
                int count = 0;
                for (int y = y0; y < y1; ++y)
                    for (int z = z0; z < z1; ++z)
                        for (int x = x0; x < x1; ++x) {
                            const size_t i = g.index(x, y, z);
                            if (!g.v[i] || lab[i]) continue;
                            if (count >= 65534) continue;   // (cannot happen for sane tiles; the voxel stays unlabelled and joins a neighbour below)
                            const uint16_t L = (uint16_t)(++count);
                            lab[i] = L;
                            stack.clear();
                            stack.push_back((uint32_t)i);
                            while (!stack.empty()) {
                                const uint32_t c = stack.back();
                                stack.pop_back();
                                const int cx = (int)(c % (uint32_t)sx);
                                const int cz = (int)((c / (uint32_t)sx) % (uint32_t)sz);
                                const int cy = (int)(c / ((uint32_t)sx * (uint32_t)sz));
                                const int nb[6][3] = {{cx - 1, cy, cz}, {cx + 1, cy, cz}, {cx, cy - 1, cz}, {cx, cy + 1, cz}, {cx, cy, cz - 1}, {cx, cy, cz + 1}};
                                for (const auto& n : nb) {
                                    if (n[0] < x0 || n[0] >= x1 || n[1] < y0 || n[1] >= y1 || n[2] < z0 || n[2] >= z1) continue;
                                    const size_t j = g.index(n[0], n[1], n[2]);
                                    if (!g.v[j] || lab[j]) continue;
                                    lab[j] = L;
                                    stack.push_back((uint32_t)j);
                                }
                            }
                        }
                tileCount[(size_t)tile] = count;
            }
    std::vector<int> tileBase((size_t)nTiles + 1, 0);
    for (int t = 0; t < nTiles; ++t) tileBase[(size_t)t + 1] = tileBase[(size_t)t] + tileCount[(size_t)t];
    const int K0 = tileBase[(size_t)nTiles];
    auto rawComp = [&](int x, int y, int z, size_t i) -> int {
        return lab[i] ? tileBase[(size_t)tileAt(x, y, z)] + lab[i] - 1 : -1;
    };
    out.ms[0] = msSince(t0);
    const auto t1 = Clock::now();
    if (K0 == 0) return;

    // ---- 2. sizes and raw adjacency; merge slivers into their strongest neighbour ----------
    std::vector<uint32_t> size0((size_t)K0, 0);
    std::unordered_map<uint64_t, uint32_t> adj;   // unordered pair -> shared faces
    adj.reserve(4096);
    uint64_t adjKey = ~0ull;
    uint32_t* adjCnt = nullptr;
    for (int y = 0; y < sy; ++y)
        for (int z = 0; z < sz; ++z)
            for (int x = 0; x < sx; ++x) {
                const size_t i = g.index(x, y, z);
                if (!g.v[i]) continue;
                const int c = rawComp(x, y, z, i);
                if (c < 0) continue;
                size0[(size_t)c]++;
                auto bump = [&](int d) {
                    const uint64_t k = pairKey(std::min(c, d), std::max(c, d), 0);
                    if (k != adjKey) { adjCnt = &adj[k]; adjKey = k; }
                    ++*adjCnt;
                };
                if (x + 1 < sx) { const size_t j = i + 1; if (g.v[j]) { int d = rawComp(x + 1, y, z, j); if (d >= 0 && d != c) bump(d); } }
                if (z + 1 < sz) { const size_t j = g.index(x, y, z + 1); if (g.v[j]) { int d = rawComp(x, y, z + 1, j); if (d >= 0 && d != c) bump(d); } }
                if (y + 1 < sy) { const size_t j = g.index(x, y + 1, z); if (g.v[j]) { int d = rawComp(x, y + 1, z, j); if (d >= 0 && d != c) bump(d); } }
            }
    std::vector<std::vector<std::pair<int, uint32_t>>> nbrs((size_t)K0);
    for (const auto& kv : adj) {
        const int a = (int)((kv.first >> 34) & 0x3FFFFFFFull) - 1, b = (int)((kv.first >> 2) & 0xFFFFFFFFull) - 1;
        nbrs[(size_t)a].push_back({b, kv.second});
        nbrs[(size_t)b].push_back({a, kv.second});
    }
    Dsu dsu(K0);
    std::vector<uint64_t> rootSize(size0.begin(), size0.end());
    std::vector<int> order((size_t)K0);
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](int a, int b) { return size0[(size_t)a] < size0[(size_t)b]; });
    for (int c : order) {
        const int rc = dsu.find(c);
        if (rootSize[(size_t)rc] >= (uint64_t)in.minSegVoxels) continue;
        int best = -1;
        uint32_t bestFaces = 0;
        for (const auto& nb : nbrs[(size_t)c]) {
            const int rn = dsu.find(nb.first);
            if (rn == rc) continue;
            if (nb.second > bestFaces) { bestFaces = nb.second; best = rn; }
        }
        if (best < 0) continue;   // isolated sliver: stays a small piece of its own
        dsu.p[(size_t)rc] = best;
        rootSize[(size_t)best] += rootSize[(size_t)rc];
        out.mergedSlivers++;
    }
    std::vector<int> finalId((size_t)K0, -1);
    int K = 0;
    for (int c = 0; c < K0; ++c) {
        const int r = dsu.find(c);
        if (finalId[(size_t)r] < 0) finalId[(size_t)r] = K++;
    }
    for (int c = 0; c < K0; ++c) finalId[(size_t)c] = finalId[(size_t)dsu.find(c)];
    auto comp = [&](int x, int y, int z, size_t i) -> int { const int r = rawComp(x, y, z, i); return r < 0 ? -1 : finalId[(size_t)r]; };

    // ---- 3. per component: bounds, band / tile, layer counts; interfaces ----------------------
    struct Box { int x0 = INT32_MAX, y0 = INT32_MAX, z0 = INT32_MAX, x1 = -1, y1 = -1, z1 = -1; uint32_t n = 0; int band = 0, tile = 0; };
    std::vector<Box> box((size_t)K);
    for (int y = 0; y < sy; ++y)
        for (int z = 0; z < sz; ++z)
            for (int x = 0; x < sx; ++x) {
                const size_t i = g.index(x, y, z);
                if (!g.v[i]) continue;
                const int c = comp(x, y, z, i);
                if (c < 0) continue;
                Box& b = box[(size_t)c];
                if (b.n == 0) { b.band = ty[(size_t)y]; b.tile = tileAt(x, y, z); }
                b.n++;
                b.x0 = std::min(b.x0, x); b.x1 = std::max(b.x1, x);
                b.y0 = std::min(b.y0, y); b.y1 = std::max(b.y1, y);
                b.z0 = std::min(b.z0, z); b.z1 = std::max(b.z1, z);
            }
    std::vector<std::vector<uint32_t>> layers((size_t)K), lbLayers((size_t)K);
    for (int c = 0; c < K; ++c) {
        layers[(size_t)c].assign((size_t)std::max(0, box[(size_t)c].y1 - box[(size_t)c].y0 + 1), 0);
        lbLayers[(size_t)c].assign(layers[(size_t)c].size(), 0);
    }
    std::vector<uint8_t> lb(256, 0);
    for (int p = 1; p < 256; ++p) lb[(size_t)p] = structuralMaterialSpec(mt.material[p]).loadBearing ? 1 : 0;

    std::unordered_map<uint64_t, SegInterface> ifs;
    ifs.reserve(4096);
    // faces of one pair come in runs (scan order): remember the last pair looked up instead of hashing every face
    uint64_t lastKey = ~0ull;
    SegInterface* lastIf = nullptr;
    auto addFace = [&](int a, int b, int axis, float fx, float fy, float fz, uint8_t pa, uint8_t pb) {
        const uint64_t key = pairKey(a, b, axis);
        if (key != lastKey) { lastIf = &ifs[key]; lastKey = key; }
        SegInterface& s = *lastIf;
        s.a = a; s.b = b; s.axis = axis;
        s.faces++;
        const float p[3] = {fx, fy, fz};
        for (int k = 0; k < 3; ++k) {
            s.sum[k] += p[k];
            s.sq[k] += (double)p[k] * p[k];
            s.mn[k] = std::min(s.mn[k], p[k]);
            s.mx[k] = std::max(s.mx[k], p[k]);
        }
        JointStrength A = jointStrength(mt, pb);
        if (pa) {   // a real voxel on the other side: the weaker of the two decides
            JointStrength B = jointStrength(mt, pa);
            A.tensile = std::min(A.tensile, B.tensile);
            A.compressive = std::min(A.compressive, B.compressive);
            A.shear = std::min(A.shear, B.shear);
        }
        s.sigT += A.tensile;
        s.sigC += A.compressive;
        s.tau += A.shear;
    };
    for (int y = 0; y < sy; ++y)
        for (int z = 0; z < sz; ++z)
            for (int x = 0; x < sx; ++x) {
                const size_t i = g.index(x, y, z);
                const uint8_t v = g.v[i];
                if (!v) continue;
                const int c = comp(x, y, z, i);
                if (c < 0) continue;
                layers[(size_t)c][(size_t)(y - box[(size_t)c].y0)]++;
                if (lb[v]) lbLayers[(size_t)c][(size_t)(y - box[(size_t)c].y0)]++;
                if (x + 1 < sx) { const size_t j = i + 1; const uint8_t w = g.v[j]; if (w) { int d = comp(x + 1, y, z, j); if (d >= 0 && d != c) addFace(c, d, 0, x + 1.0f, y + 0.5f, z + 0.5f, v, w); } }
                if (z + 1 < sz) { const size_t j = g.index(x, y, z + 1); const uint8_t w = g.v[j]; if (w) { int d = comp(x, y, z + 1, j); if (d >= 0 && d != c) addFace(c, d, 2, x + 0.5f, y + 0.5f, z + 1.0f, v, w); } }
                if (y + 1 < sy) { const size_t j = g.index(x, y + 1, z); const uint8_t w = g.v[j]; if (w) { int d = comp(x, y + 1, z, j); if (d >= 0 && d != c) addFace(c, d, 1, x + 0.5f, y + 1.0f, z + 0.5f, v, w); } }
                if (y == 0 && !in.baseSolid.empty() && in.baseSolid[(size_t)x + (size_t)sx * (size_t)z])
                    addFace(-1, c, 1, x + 0.5f, 0.0f, z + 0.5f, 0, v);
            }
    // keep the main interface of each pair; a sliver of faces across a second axis adds nothing
    std::unordered_map<uint64_t, uint32_t> pairMax;
    for (const auto& kv : ifs) {
        const SegInterface& s = kv.second;
        uint64_t k = pairKey(std::min(s.a, s.b), std::max(s.a, s.b), 0);
        pairMax[k] = std::max(pairMax[k], s.faces);
    }
    for (const auto& kv : ifs) {
        const SegInterface& s = kv.second;
        const uint32_t m = pairMax[pairKey(std::min(s.a, s.b), std::max(s.a, s.b), 0)];
        if (s.faces < 4 || s.faces * 5 < m) continue;
        out.joints.push_back(s);
    }
    std::sort(out.joints.begin(), out.joints.end(), [](const SegInterface& p, const SegInterface& q) {
        if (p.a != q.a) return p.a < q.a;
        if (p.b != q.b) return p.b < q.b;
        return p.axis < q.axis;
    });   // deterministic order (the map's is not)
    // where each component's vertical members start, and their narrowest load-bearing layer
    std::vector<int> crushG((size_t)K, -1), waistG((size_t)K, -1);
    for (int c = 0; c < K; ++c) {
        const std::vector<uint32_t>& L = layers[(size_t)c];
        uint32_t full = 0;
        for (uint32_t n : L) full = std::max(full, n);
        int k = 0;
        while (k < (int)L.size() && L[(size_t)k] * 2 >= full) ++k;
        if (k >= (int)L.size() - 1) continue;
        if (k > 0) crushG[(size_t)c] = box[(size_t)c].y0 + k;   // k == 0: columns / walls with no slab of their own (waist still measured)
        // the narrowest layer between the slab and the top (the top two layers are the beams / the next slab's seat)
        const std::vector<uint32_t>& B = lbLayers[(size_t)c];
        int best = -1;
        uint32_t bestN = UINT32_MAX;
        for (int q = k; q < (int)B.size() - 2; ++q)
            if (B[(size_t)q] < bestN) { bestN = B[(size_t)q]; best = q; }
        if (best >= 0) waistG[(size_t)c] = box[(size_t)c].y0 + best;
    }
    std::vector<SegInterface> waist((size_t)K);
    for (int c = 0; c < K; ++c) { waist[(size_t)c].a = waist[(size_t)c].b = c; waist[(size_t)c].axis = 1; }
    for (int c = 0; c < K; ++c) {
        const int y = waistG[(size_t)c];
        if (y < 0) continue;
        const Box& b = box[(size_t)c];
        SegInterface& w = waist[(size_t)c];
        for (int z = b.z0; z <= b.z1; ++z)
            for (int x = b.x0; x <= b.x1; ++x) {
                const size_t i = g.index(x, y, z);
                const uint8_t v = g.v[i];
                if (!v || !lb[v] || comp(x, y, z, i) != c) continue;
                const float p[3] = {x + 0.5f, y + 0.5f, z + 0.5f};
                w.faces++;
                for (int q = 0; q < 3; ++q) {
                    w.sum[q] += p[q];
                    w.sq[q] += (double)p[q] * p[q];
                    w.mn[q] = std::min(w.mn[q], p[q]);
                    w.mx[q] = std::max(w.mx[q], p[q]);
                }
                const JointStrength js = jointStrength(mt, v);
                w.sigT += js.tensile;
                w.sigC += js.compressive;
                w.tau += js.shear;
            }
    }
    out.ms[1] = msSince(t1);
    const auto t2 = Clock::now();

    // ---- 4. one body piece per component ----------------------------------------------------
    BuildParams bp = in.bp;
    bp.splitComponents = false;
    out.comps.resize((size_t)K);
    for (int c = 0; c < K; ++c) {
        const Box& b = box[(size_t)c];
        SegComponent& sc = out.comps[(size_t)c];
        sc.band = b.band;
        sc.tile = b.tile;
        sc.voxels = b.n;
        VoxelGrid sub;
        sub.vs = g.vs;
        sub.resize(b.x1 - b.x0 + 1, b.y1 - b.y0 + 1, b.z1 - b.z0 + 1);
        for (int y = b.y0; y <= b.y1; ++y)
            for (int z = b.z0; z <= b.z1; ++z)
                for (int x = b.x0; x <= b.x1; ++x) {
                    const size_t i = g.index(x, y, z);
                    if (g.v[i] && comp(x, y, z, i) == c) sub.ref(x - b.x0, y - b.y0, z - b.z0) = g.v[i];
                }
        std::vector<BuiltPiece> pieces;
        buildPieces(sub, mt, bp, pieces);
        if (pieces.empty()) continue;
        sc.piece = std::move(pieces.front());
        sc.piece.ox += b.x0;
        sc.piece.oy += b.y0;
        sc.piece.oz += b.z0;
        // where its vertical members start: the bottom run of "slab" layers (>= half of its fullest
        // layer) ends there. A component that does not stand on a slab of its own has nothing to crush.
        if (crushG[(size_t)c] >= 0) sc.crushY = crushG[(size_t)c] - sc.piece.oy;
        sc.waist = waist[(size_t)c];
    }
    out.ms[2] = msSince(t2);
    out.ms[3] = msSince(t0);
    if (std::getenv("SEG_DEBUG")) {
        int hist[6] = {}, noNb = 0, noJoint = 0;
        std::vector<int> deg((size_t)K, 0);
        for (const SegInterface& j : out.joints) { if (j.a >= 0) deg[(size_t)j.a]++; deg[(size_t)j.b]++; }
        for (int c = 0; c < K; ++c) {
            const uint32_t n = out.comps[(size_t)c].voxels;
            hist[n < 6 ? 0 : n < 64 ? 1 : n < 400 ? 2 : n < 4000 ? 3 : n < 40000 ? 4 : 5]++;
            if (!deg[(size_t)c]) ++noJoint;
        }
        for (int c = 0; c < K0; ++c) if (nbrs[(size_t)c].empty()) ++noNb;
        std::fprintf(stderr, "seg debug: K0 %d K %d; sizes <6 %d, <64 %d, <400 %d, <4k %d, <40k %d, more %d; raw comps without neighbours %d, final comps without joints %d\n",
                     K0, K, hist[0], hist[1], hist[2], hist[3], hist[4], hist[5], noNb, noJoint);
    }
}

}  // namespace ag
