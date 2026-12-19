// Evidence scenes for the Destruction Laboratory (included by main.cpp inside its anonymous namespace).
//
// Two things live here:
//   1. `Capture`: hooks into a running lab scenario, feeds the engine's destruction FX events through the game's own `Particles`
//      emitters into the 3D smoke (the same calls Game::routeFx makes), steps the smoke, and renders the live simulation state with
//      the CPU preview renderer at before / impact / +1 s / +3 s / +5 s / +10 s. The pictures are HEADLESS SOFTWARE PREVIEWS, not
//      game captures: see preview.h.
//   2. The lab scenes E..L (and thin wrappers for A..D, H, I) with regression checks on real positions, voxel counts, masses and
//      structural state, plus a per-frame performance log.


#include "fx/CollapseFx.h"
#include "fx/Particles.h"

struct Capture {
    std::string dir, tag;
    preview::Cam cam;
    bool camSet = false;
    std::vector<float> times{-1.0f, 0.0f, 1.0f, 3.0f, 5.0f, 10.0f};
    size_t next = 0;
    Particles parts;
    Lab* L = nullptr;
    SmokeQuality sq = SmokeQuality::Low;
    bool renderFrames = true;
    bool autoDegrade = false;    // off: what the scene checks must not depend on this machine's speed; on for the performance scenes
    float clipZ = 1e30f;
    std::vector<std::string> files;
    struct Row { float t, simMs, smokeMs, fxMs; int bodies, active, smokeCells; float smokeMB; double smokeMass; size_t debris; };
    std::vector<Row> rows;
    std::vector<float> simMsV, smokeMsV;
    double smokePeak = 0.0, smokeAtT[6] = {};
    size_t maxParticles = 0;
    int maxSmokeCells = 0;
    float minCapScale = 1.0f, maxRateScale = 1.0f;
    float phaseMax[6] = {0, 0, 0, 0, 0, 0};   // worst smoothed per-phase solver time (forces, vorticity, projection, velocity advection, density advection, books)
    double renderSec = 0.0;

    static const char* label(size_t i) {
        static const char* n[6] = {"before", "impact", "plus1s", "plus3s", "plus5s", "plus10s"};
        return i < 6 ? n[i] : "extra";
    }

    void attach(Lab* lab) {
        if (L == lab) return;
        L = lab;
        VolumeSmoke& vs = L->sim->volumeSmoke();
        vs.setQuality(sq);
        vs.setEnabled(true);
        vs.setAutoDegrade(autoDegrade);
        parts.setEffects(2, 2, 2, 2, 2);
        parts.setVolumeSmoke(&vs);
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(dir) / tag, ec);
    }

    // The same mapping as Game::routeFx for the events that make smoke or dust.
    void sink(const std::vector<FxEvent>& ev) {
        const uint32_t grey = 0xFF9BA6B3u;
        for (const FxEvent& e : ev) {
            switch (e.type) {
            case FxType::Explosion: parts.explosion(e.pos, e.size); break;
            case FxType::Break: parts.dust(e.pos, 0.6f + std::min(3.0f, e.size * 0.5f), grey, std::min(24, 2 + e.count / 30)); break;
            case FxType::Impact: parts.dust(e.pos, 0.5f + e.size * 0.02f, grey, std::min(16, 2 + (int)(e.size * 0.1f))); break;
            case FxType::Collapse: {
                const float ds = collapsefx::dustSize(e.energy);
                parts.collapseDust(e.pos - Vec3(0, std::min(ds, e.size) * 0.3f, 0), ds, grey, collapsefx::dustParticles(e.energy), e.mass);
                break;
            }
            case FxType::Flame: parts.flame(e.pos, e.dir, e.size); break;
            case FxType::Burnout: parts.smokePuff(e.pos, 0.75f, 0.78f); break;
            case FxType::Dust: parts.dust(e.pos, e.size, grey, 6); break;
            case FxType::Creak: parts.dust(e.pos, 0.5f + e.size * 0.7f, grey, 4); break;
            default: break;
            }
        }
    }

    void setCamAround(const Vec3& focus, float radius, float azimuthDeg = 38.0f, float elevDeg = 12.0f, float distMul = 2.7f, float baseM = 14.0f) {
        const float az = azimuthDeg * 0.0174533f, el = elevDeg * 0.0174533f;
        const float dist = radius * distMul + baseM;
        cam.target = focus;
        cam.eye = focus + Vec3(std::sin(az) * std::cos(el), std::sin(el), std::cos(az) * std::cos(el)) * dist;
        cam.fovDeg = 52.0f;
        camSet = true;
    }

    void frame(float t) {
        if (!L) attach(g_lab);
        if (!L) return;
        if (t >= 0.0f) {
            auto t0 = std::chrono::steady_clock::now();
            parts.update(1.0f / 60.0f, Vec3(0, 0, 0));
            lastSmokeMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
            smokeMsV.push_back(lastSmokeMs);
            const VolumeSmokeStats& ss = L->sim->volumeSmoke().stats();
            maxSmokeCells = std::max(maxSmokeCells, ss.cellsAfterStep);
            minCapScale = std::min(minCapScale, ss.capScale);
            for (int pi = 0; pi < 6; ++pi) phaseMax[pi] = std::max(phaseMax[pi], ss.phaseMs[pi]);
            maxRateScale = std::max(maxRateScale, ss.rateScale);
            maxParticles = std::max(maxParticles, parts.items().size());
            smokePeak = std::max(smokePeak, ss.massNow);
            const SimStats& st = L->sim->stats();
            rows.push_back({t, L->lastStepMs, lastSmokeMs, L->lastSinkMs, (int)L->des().bodies().size(), L->sim->physics().activeBodies(), ss.activeCells, ss.memoryBytes / 1048576.0f, ss.massNow, L->des().debris().items().size()});
            (void)st;
        }
        while (next < times.size() && t >= times[next] - 1e-4f && (times[next] >= 0.0f || t < 0.0f)) {
            if (times[next] < 0.0f && t >= 0.0f) { ++next; continue; }
            if (renderFrames) render(next);
            smokeAtT[std::min<size_t>(next, 5)] = L->sim->volumeSmoke().stats().massNow;
            ++next;
        }
    }
    float lastSmokeMs = 0.0f;

    void render(size_t idx) {
        if (!camSet) {
            if (g_capFocus.set) setCamAround(g_capFocus.c, g_capFocus.r);
            else { cam.eye = Vec3(0, 40, 80); cam.target = Vec3(0, 10, 0); camSet = true; }
        }
        auto t0 = std::chrono::steady_clock::now();
        preview::Scene S;
        S.world = &L->sim->voxels(); S.des = &L->des(); S.mt = &L->des().materials(); S.terrain = &L->sim->terrain(); S.smoke = &L->sim->volumeSmoke();
        S.clipMaxZ = clipZ;
        std::vector<uint8_t> rgb;
        preview::render(S, cam, rgb);
        char name[256];
        std::snprintf(name, sizeof(name), "%s/%s/%s_%zu_%s.ppm", dir.c_str(), tag.c_str(), tag.c_str(), idx, label(idx));
        if (preview::writePpm(name, rgb, cam.w, cam.h)) files.push_back(name);
        renderSec += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    }

    void install() {
        g_fxSink = [this](const std::vector<FxEvent>& ev) { sink(ev); };
        g_frameHook = [this](float t) { frame(t); };
    }
    void uninstall() { g_fxSink = nullptr; g_frameHook = nullptr; g_capFocus.set = false; }

    static float pct(std::vector<float> v, double q) {
        if (v.empty()) return 0.0f;
        std::sort(v.begin(), v.end());
        return v[std::min(v.size() - 1, (size_t)(q * (double)(v.size() - 1) + 0.5))];
    }
    void writeCsv() const {
        char name[256]; std::snprintf(name, sizeof(name), "%s/%s/%s_perf.csv", dir.c_str(), tag.c_str(), tag.c_str());
        FILE* f = std::fopen(name, "w"); if (!f) return;
        std::fprintf(f, "t_s,sim_ms,smoke_ms,fx_emit_ms,bodies,active_bodies,smoke_active_cells,smoke_MB,smoke_mass,debris_items\n");
        for (const Row& r : rows) std::fprintf(f, "%.4f,%.3f,%.3f,%.3f,%d,%d,%d,%.2f,%.4f,%zu\n", r.t, r.simMs, r.smokeMs, r.fxMs, r.bodies, r.active, r.smokeCells, r.smokeMB, r.smokeMass, r.debris);
        std::fclose(f);
    }
    std::string perfLine() const {
        std::vector<float> a, b;
        for (const Row& r : rows) { a.push_back(r.simMs); b.push_back(r.smokeMs); }
        double sa = 0, sb = 0; for (float x : a) sa += x; for (float x : b) sb += x;
        int maxB = 0, maxAct = 0; for (const Row& r : rows) { maxB = std::max(maxB, r.bodies); maxAct = std::max(maxAct, r.active); }
        return fmt("%zu frames: sim avg %.1f / p95 %.1f / p99 %.1f / max %.1f ms, smoke avg %.1f / p95 %.1f / max %.1f ms, bodies <= %d (active <= %d), smoke cells <= %d (auto-degrade: cap down to %.2f, step length up to x%.2f), billboard particles <= %zu, %zu frames rendered in %.0f s [smoke solver, worst smoothed phase ms: forces %.1f vorticity %.1f projection %.1f velocity-advect %.1f density-advect %.1f books %.1f]",
                   rows.size(), a.empty() ? 0.0 : sa / (double)a.size(), pct(a, 0.95), pct(a, 0.99), pct(a, 1.0), b.empty() ? 0.0 : sb / (double)b.size(), pct(b, 0.95), pct(b, 1.0), maxB, maxAct, maxSmokeCells, (double)minCapScale, (double)maxRateScale, maxParticles, files.size(), renderSec, (double)phaseMax[0], (double)phaseMax[1], (double)phaseMax[2], (double)phaseMax[3], (double)phaseMax[4], (double)phaseMax[5]);
    }
};

// Steps the lab with the capture running (the runners that create their own Lab call the hook themselves).
inline void capStep(Lab& L, Capture& cap, const Vec3& focus, float seconds) {
    const int n = (int)std::round(seconds * 60.0f);
    for (int i = 0; i < n; ++i) {
        L.step(focus, 1.0f / 60.0f);
        g_frameHook((float)(i + 1) / 60.0f);
    }
}

// All finite and not under the ground: no body has been flung out of the world or left inside the terrain.
struct BodyAudit { int n = 0, nonFinite = 0, underground = 0, farAway = 0; double massT = 0.0; uint64_t voxels = 0; float lowestAboveGround = 1e9f; };
inline BodyAudit auditBodies(Lab& L) {
    BodyAudit a;
    for (const auto& kv : L.des().bodies()) {
        const VoxelBody& b = *kv.second;
        ++a.n;
        const Vec3 p = b.toWorld(b.mass.com);
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) { ++a.nonFinite; continue; }
        const float g = L.sim->terrain().height(p.x, p.z);
        a.lowestAboveGround = std::min(a.lowestAboveGround, p.y - g);
        if (p.y < g - 3.0f) ++a.underground;
        if (std::fabs(p.x) > 2000.0f || std::fabs(p.z) > 2000.0f || p.y > 1500.0f) ++a.farAway;
        a.massT += b.mass.mass * 0.001; a.voxels += b.mass.voxels;
    }
    return a;
}

inline long rssKB() {
    long pages = 0, rss = 0;
    FILE* f = std::fopen("/proc/self/statm", "r");
    if (f) { if (std::fscanf(f, "%ld %ld", &pages, &rss) != 2) rss = 0; std::fclose(f); }
#ifndef _WIN32
    return rss * (sysconf(_SC_PAGESIZE) / 1024);
#else
    return 0;   // (not measured on Windows: scene L's memory bound is skipped there)
#endif
}

struct SceneOut { bool ok = true; std::string detail; };

// Builds a solid concrete block (x * y * z metres) as a voxel grid.
inline VoxelGrid concreteBlock(Lab& L, float mx, float my, float mz) {
    VoxelGrid g; g.vs = VS;
    g.resize((int)std::round(mx / VS), (int)std::round(my / VS), (int)std::round(mz / VS));
    const uint8_t pal = paletteFor(L.des().materials(), world::MAT_CONCRETE) ? paletteFor(L.des().materials(), world::MAT_CONCRETE) : 1;
    for (auto& v : g.v) v = pal;
    return g;
}

// ------------------------------------------------------------------------------------------------ shared checks
// What every scene must satisfy at the end, whatever else it checks: nothing lost, nothing flung out of the world or buried,
// the smoke's books balanced and its size inside the preset's cap.
inline void commonChecks(Lab& L, Capture& cap, SceneOut& out, const char* tag) {
    const VoxelLedger& lg = L.des().ledger();
    BodyAudit a = auditBodies(L);
    const VolumeSmokeStats& ss = L.sim->volumeSmoke().stats();
    const double bal = ss.massIn - (ss.massOut + ss.massSettled + ss.massDissipated + ss.massNow);
    const double tol = 0.002 * std::max(1.0, ss.massIn);
    const SmokeQualityParams& qp = VolumeSmoke::preset(L.sim->volumeSmoke().quality());
    std::string why;
    if (lg.lostTotal() != 0) why += fmt(" [%llu voxels LOST]", (unsigned long long)lg.lostTotal());
    if (a.nonFinite) why += fmt(" [%d bodies with a non-finite position]", a.nonFinite);
    if (a.underground) why += fmt(" [%d bodies buried in the terrain]", a.underground);
    if (a.farAway) why += fmt(" [%d bodies flung out of the world]", a.farAway);
    if (std::fabs(bal) > tol) why += fmt(" [smoke books off by %.4f of %.2f]", bal, ss.massIn);
    if (cap.maxSmokeCells > qp.maxActiveCells * qp.maxDomains) why += fmt(" [smoke cells %d over the preset cap %d x %d domains]", cap.maxSmokeCells, qp.maxActiveCells, qp.maxDomains);
    if (cap.maxParticles > (size_t)cap.parts.limit()) why += fmt(" [%zu billboard particles over the limit %d]", cap.maxParticles, cap.parts.limit());
    if (!why.empty()) out.ok = false;
    out.detail += fmt("; bodies %d (%.0f t, %llu voxels, lowest %.1f m above ground, 0 = on it), lost (must be 0) %llu, smoke mass in %.2f / out %.2f / settled %.2f / dissipated %.2f / now %.2f, peak %.2f", a.n, a.massT,
                      (unsigned long long)a.voxels, (double)(a.n ? a.lowestAboveGround : 0.0f), (unsigned long long)lg.lostTotal(), ss.massIn, ss.massOut, ss.massSettled, ss.massDissipated, ss.massNow, cap.smokePeak) + why;
    (void)tag;
}

inline void finishScene(Lab* L, Capture& cap, SceneOut& out, const char* tag) {
    if (L) commonChecks(*L, cap, out, tag);
    cap.writeCsv();
    out.detail += "; " + cap.perfLine();
    cap.uninstall();
}

// ------------------------------------------------------------------------------------------------ A: base removal of the 20-storey tower (and I: of five buildings at once)
inline SceneOut sceneBaseRemoval(const std::string& worldDir, Capture& cap, const std::vector<uint32_t>& ids, int quality, int seconds, const char* tag, const Vec3* camFocus = nullptr, float camRadius = 0, int side = 0) {
    SceneOut out;
    cap.tag = tag;
    if (camFocus) cap.setCamAround(*camFocus, camRadius, 38.0f, 14.0f, 2.2f);
    cap.install();
    BaseRemovalParams P; P.quality = quality; P.det = false; P.mode = 1; P.ids = ids; P.seconds = seconds; P.side = side;
    // the Lab is created inside the runner and the capture attaches to it at the first hook; keep a copy of the end state through g_lab
    BaseRemovalResult R = runBaseRemoval(worldDir, P);
    out.ok = R.ok && R.idleReached && R.retainedIdle >= 0.60 && R.lostTotal == 0 && R.largestPiece >= 5000 && R.bodiesEnd > 0 && R.floatBefore == 0 && R.floatIdle <= 0.02 * (double)(R.initialVox - R.cutVox) && R.badBodies == 0
             && R.unexplained == 0;   // D6: zero unexplained loss
    out.detail = fmt("%llu voxels before, %llu cut; hand-over idle after %.1f s sim / %.1f s wall (first body at %.1f s sim / %.1f s wall): world %llu + bodies %llu = %.1f %% of what the cut left standing; to bodies %llu voxels (%.0f t in all; largest piece %llu voxels), to particles %llu, LOST %llu, deferred attempts %llu; "
                     "booked on the way: purged specks %llu, bake overlap dropped %llu, body fragments to particles %llu; at the end world %llu, in bodies %llu (%llu bodies, %d bad)", (unsigned long long)R.initialVox, (unsigned long long)R.cutVox,
                     R.idleSimS, R.idleWallS, R.firstBodySimS, R.firstBodyWallS, (unsigned long long)R.idleWorld, (unsigned long long)R.idleBodyVox, 100.0 * R.retainedIdle,
                     (unsigned long long)R.toBodies, R.massToBodiesT, (unsigned long long)R.largestPiece, (unsigned long long)R.toParticles, (unsigned long long)R.lostTotal, (unsigned long long)R.deferred,
                     (unsigned long long)R.purged, (unsigned long long)R.bakeDropped, (unsigned long long)R.bodyFragments, (unsigned long long)R.worldEnd, (unsigned long long)R.bodyVoxEnd, (unsigned long long)R.bodiesEnd, R.badBodies)
                     + fmt("; floating voxels (independent flood fill from the ground): before %llu, at hand-over idle %llu, at the end %llu of %llu solid", (unsigned long long)R.floatBefore, (unsigned long long)R.floatIdle, (unsigned long long)R.floatEnd, (unsigned long long)R.solidEnd)
                     + fmt("; D6 books: before %llu = world %llu + bodies %llu + booked %lld (cut/explosions %llu, crushing %llu, fire %llu, small elements %llu, SICD %llu, hinge %llu, body damage %llu, body seams %llu, the rest particles/specks/overlap %lld) + UNEXPLAINED %lld",
                           (unsigned long long)R.initialVox, (unsigned long long)R.worldEnd, (unsigned long long)R.bodyVoxEnd, (long long)R.booked,
                           (unsigned long long)R.worldRemovedWhy[0], (unsigned long long)R.worldRemovedWhy[1], (unsigned long long)R.worldRemovedWhy[2], (unsigned long long)R.worldRemovedWhy[3],
                           (unsigned long long)R.worldRemovedWhy[4], (unsigned long long)R.worldRemovedWhy[5], (unsigned long long)R.bodyDamaged, (unsigned long long)R.bodySeams,
                           (long long)(R.booked - (int64_t)R.worldRemovedWhy[0] - R.worldRemovedWhy[1] - R.worldRemovedWhy[2] - R.worldRemovedWhy[3] - R.worldRemovedWhy[4] - R.worldRemovedWhy[5] - R.bodyDamaged - R.bodySeams),
                           (long long)R.unexplained);
    if (!R.series.empty()) {
        out.detail += "; (world + bodies) / what the cut left standing, per second after the cut:";
        for (const auto& pr : R.series) out.detail += fmt(" %.0fs=%.0f%%", pr.first, 100.0 * pr.second);
    }
    // the Lab is gone by now: the common checks that need it were done by the runner's own census; the capture's numbers are what is left
    cap.writeCsv();
    out.detail += "; " + cap.perfLine();
    cap.uninstall();
    return out;
}

// ------------------------------------------------------------------------------------------------ B / C / D: column loss and storey collapse of the tower
inline SceneOut sceneTowerCollapse(const std::string& worldDir, Capture& cap, Scenario sc, int n, int seconds, const char* tag, int quality) {
    SceneOut out; cap.tag = tag;
    Lab L; if (!L.init(worldDir, 2, quality, true)) { out.ok = false; out.detail = "no world"; return out; }
    const world::Building* t = findTower(L.data());
    if (!t) { out.ok = false; out.detail = "no tower"; return out; }
    cap.install();
    CollapseRun r = runCollapse(L, *t, sc, n, (float)seconds);
    out.ok = r.ok;
    out.detail = fmt("cut %d column(s)/%llu voxels; failed elements %d of %d on %d storeys, %llu pieces, %llu impacts (%.0f MJ), %llu voxels removed in all", r.cutColumns, (unsigned long long)r.cutVoxels, r.failedElems, r.totalElems, r.failedFloors,
                     (unsigned long long)r.pieces, (unsigned long long)r.impacts, r.impactEnergyJ / 1e6, (unsigned long long)r.voxelsRemoved);
    if (sc == Scenario::Columns && n == 1 && (r.failedElems < 1 || r.failedFloors > 3)) out.ok = false;
    if (sc == Scenario::Columns && n >= 6 && r.failedFloors < 3) out.ok = false;
    if (sc == Scenario::StoreyCut && (r.failedFloors < 10 || r.impacts < 20)) out.ok = false;
    finishScene(&L, cap, out, tag);
    return out;
}

// ------------------------------------------------------------------------------------------------ E: a charge against the ground-floor wall of an office building
inline SceneOut sceneWallBlast(const std::string& worldDir, Capture& cap, int quality) {
    SceneOut out; cap.tag = "E_wall_blast";
    Lab L; if (!L.init(worldDir, 2, quality, false)) { out.ok = false; out.detail = "no world"; return out; }
    const world::Building& b = L.data().buildings[56];   // the 5-storey brick-walled building
    const Vec3 c = centerOf(b);
    L.sim->voxels().loadAround(c, 70.0f);
    L.st().buildAndSolveSync(b.id, 2);
    const MaterialTables& mt = L.des().materials();
    const float yCharge = b.aabbMin[1] * VS + 2.2f;
    const float zWall = b.aabbMin[2] * VS;
    auto bandSolid = [&]() { return countSolid(L.sim->voxels(), mt, (int)(c.x / VS) - 24, (int)((yCharge - 1.6f) / VS), (int)(zWall / VS) - 2, (int)(c.x / VS) + 24, (int)((yCharge + 1.6f) / VS), (int)(zWall / VS) + 6); };
    const int upperRef = (int)((b.aabbMin[1] * VS + 8.0f) / VS);
    auto upper = [&]() { return countSolid(L.sim->voxels(), mt, b.aabbMin[0], upperRef, b.aabbMin[2], b.aabbMax[0], b.aabbMax[1], b.aabbMax[2]); };
    const int band0 = bandSolid(), up0 = upper();
    cap.setCamAround(Vec3(c.x, yCharge + 4.0f, c.z), 9.0f, 205.0f, 12.0f, 2.2f, 8.0f);
    cap.install(); cap.attach(&L);
    g_frameHook(-1.0f);
    L.des().explode(Vec3(c.x, yCharge, zWall - 0.4f), 3.0f, 1.0f);
    g_frameHook(0.0f);
    capStep(L, cap, c, 12.0f);
    const int band1 = bandSolid(), up1 = upper();
    const BuildingStructure* bs = L.st().getGraph(b.id);
    const int failed = bs ? bs->failedCount : -1, total = bs ? (int)bs->elements.size() : 0;
    const double bandLoss = band0 ? 100.0 * (band0 - band1) / band0 : 0.0, upLoss = up0 ? 100.0 * (up0 - up1) / up0 : 0.0;
    out.ok = bandLoss >= 8.0 && upLoss <= 5.0 && failed >= 0 && failed < total / 10;
    out.detail = fmt("charge 0.4 m outside the ground-floor brick wall of the 5-storey building 56: wall band %d -> %d solid voxels (-%.1f%%), upper storeys %d -> %d (-%.1f%%), failed structural elements %d of %d", band0, band1, bandLoss, up0, up1, upLoss, failed, total);
    finishScene(&L, cap, out, "E");
    return out;
}

// ------------------------------------------------------------------------------------------------ F: large explosion against a 10-storey building's foot
inline SceneOut sceneLargeBlast(const std::string& worldDir, Capture& cap, int quality) {
    SceneOut out; cap.tag = "F_large_explosion";
    Lab L; if (!L.init(worldDir, 2, quality, false)) { out.ok = false; out.detail = "no world"; return out; }
    const world::Building& b = L.data().buildings[54];
    const Vec3 c = centerOf(b);
    L.sim->voxels().loadAround(c, 90.0f);
    L.st().buildAndSolveSync(b.id, 2);
    const float ground = L.sim->terrain().height(b.aabbMin[0] * VS - 3.0f, c.z);
    cap.setCamAround(Vec3(c.x, 16.0f, c.z), 20.0f, 40.0f, 12.0f, 2.6f);
    cap.install(); cap.attach(&L);
    g_frameHook(-1.0f);
    const uint64_t rem0 = L.des().stats().voxelsRemoved;
    L.des().explode(Vec3(b.aabbMin[0] * VS - 1.0f, std::max(ground, b.aabbMin[1] * VS) + 2.0f, c.z), 9.0f, 2.5f);
    g_frameHook(0.0f);
    capStep(L, cap, c, 12.0f);
    const uint64_t removed = L.des().stats().voxelsRemoved - rem0;
    const double peak = cap.smokePeak, at10 = cap.smokeAtT[5], at1 = cap.smokeAtT[2];
    // smoke must not vanish at once: at +1 s most of it is still there, at +10 s a good part of it is (dust settles, the rest thins)
    const bool lasts = peak > 0 && at1 >= 0.7 * peak && at10 >= 0.2 * peak;
    out.ok = removed > 3000 && peak > 1.0 && lasts;
    out.detail = fmt("9 m / power 2.5 charge at the foot of the 10-storey building 54: %llu voxels removed, smoke mass peak %.1f, +1 s %.1f, +10 s %.1f (%.0f%% of peak)", (unsigned long long)removed, peak, at1, at10, peak > 0 ? 100.0 * at10 / peak : 0.0);
    finishScene(&L, cap, out, "F");
    return out;
}

// ------------------------------------------------------------------------------------------------ H: smoke fills a closed concrete room, then a wall is blown out
struct RoomGeom { int x0, y0, z0, in, hgt, wt; float cx, cz; };
inline RoomGeom buildRoom(Lab& L, float cxm, float czm) {
    VoxelWorld& vw = L.sim->voxels();
    const MaterialTables& mt = L.des().materials();
    vw.loadAround(Vec3(cxm, 10, czm), 40.0f);
    const float ground = L.sim->terrain().height(cxm, czm);
    const uint8_t pal = paletteFor(mt, world::MAT_REINFORCED_CONCRETE);
    RoomGeom R; R.in = 48; R.hgt = 24; R.wt = 2; R.cx = cxm; R.cz = czm;
    R.x0 = (int)(cxm / VS) - R.in / 2; R.z0 = (int)(czm / VS) - R.in / 2; R.y0 = (int)std::ceil(ground / VS);
    for (int y = -R.wt; y < R.hgt + R.wt; ++y) for (int z = -R.wt; z < R.in + R.wt; ++z) for (int x = -R.wt; x < R.in + R.wt; ++x) {
        const bool inside = x >= 0 && x < R.in && z >= 0 && z < R.in && y >= 0 && y < R.hgt;
        if (!inside) vw.set(R.x0 + x, R.y0 + y, R.z0 + z, pal);
    }
    return R;
}
// summed density (x 0.5 m cells) inside / outside the room's interior, over the area round it
inline void smokeSplit(const VolumeSmoke& vs, const RoomGeom& R, double& inside, double& outside, double& inSolid, double* outsideHoleSide = nullptr) {
    inside = outside = inSolid = 0.0;
    if (outsideHoleSide) *outsideHoleSide = 0.0;
    VolumeSmoke::DomainView dv0; const float cellM = vs.domainView(0, dv0) ? dv0.cellM : 1.0f;
    const float x0 = R.x0 * VS, z0 = R.z0 * VS, y0 = R.y0 * VS, w = R.in * VS, hh = R.hgt * VS, wt = R.wt * VS;
    for (float y = y0 - 1.0f; y < y0 + hh + 6.0f; y += 0.5f)
        for (float z = z0 - 14.0f; z < z0 + w + 14.0f; z += 0.5f)
            for (float x = x0 - 14.0f; x < x0 + w + 14.0f; x += 0.5f) {
                const float d = vs.densityAt(Vec3(x + 0.25f, y + 0.25f, z + 0.25f)) * 0.125f;
                if (d <= 0) continue;
                const bool in = x >= x0 && x < x0 + w && z >= z0 && z < z0 + w && y >= y0 && y < y0 + hh;
                // the grid cannot resolve a 0.25 m wall: smoke in the cells that hold it reads (interpolated) up to one cell outside it.
                // Those samples are neither inside nor outside; "outside" starts one cell width beyond the wall's outer face.
                const float mg = wt + cellM;
                const bool nearWall = !in && x >= x0 - mg && x < x0 + w + mg && z >= z0 - mg && z < z0 + w + mg && y >= y0 - mg && y < y0 + hh + mg;
                if (in) inside += d; else if (!nearWall) { outside += d; if (outsideHoleSide && x < x0) *outsideHoleSide += d; }
                // the middle of the three untouched walls (not the -x wall that is blown out) and the roof: no smoke may sit inside the solid
                const bool wallZ0 = z >= z0 - wt + 0.1f && z < z0 - 0.1f && x > x0 + 1.0f && x < x0 + w - 1.0f && y > y0 + 0.3f && y < y0 + hh - 0.3f;
                const bool wallZ1 = z >= z0 + w + 0.1f && z < z0 + w + wt - 0.1f && x > x0 + 1.0f && x < x0 + w - 1.0f && y > y0 + 0.3f && y < y0 + hh - 0.3f;
                const bool wallX1 = x >= x0 + w + 0.1f && x < x0 + w + wt - 0.1f && z > z0 + 1.0f && z < z0 + w - 1.0f && y > y0 + 0.3f && y < y0 + hh - 0.3f;
                if (wallZ0 || wallZ1 || wallX1) inSolid += d;
            }
}
inline SceneOut sceneRoomBlast(const std::string& worldDir, Capture& cap, int quality) {
    SceneOut out; cap.tag = "H_smoke_room_wall_destroyed";
    Lab L; if (!L.init(worldDir, 2, quality, false)) { out.ok = false; out.detail = "no world"; return out; }
    RoomGeom R = buildRoom(L, 90.0f, 120.0f);
    const Vec3 mid(R.cx, R.y0 * VS + 1.5f, R.cz);
    cap.clipZ = R.z0 * VS + R.in * VS * 0.5f;           // cut-away: the half of the room nearest the camera is not drawn, so the inside shows
    cap.setCamAround(Vec3(R.cx - 2.5f, R.y0 * VS + 1.6f, R.cz), 4.5f, 14.0f, 16.0f, 2.0f, 1.0f);
    cap.install(); cap.attach(&L);
    VolumeSmoke& vs = L.sim->volumeSmoke();
    // 9 s of a fire's smoke in the closed room (the game's own smoke emitter), then the "before" frame
    for (int i = 0; i < 540; ++i) {
        if (i % 6 == 0) cap.parts.smokeRoomPuff(Vec3(R.cx, R.y0 * VS + 0.5f, R.cz), 1.0f, 0.8f);
        L.step(mid, 1.0f / 60.0f);
        cap.parts.update(1.0f / 60.0f, Vec3(0, 0, 0));
    }
    double in0, out0, sol0; smokeSplit(vs, R, in0, out0, sol0);
    g_frameHook(-1.0f);
    // the blast: a 1.4 m charge against the inside of the -x wall at 1.3 m
    L.des().explode(Vec3((R.x0 + 2) * VS, R.y0 * VS + 1.3f, R.cz), 1.4f, 1.0f);
    g_frameHook(0.0f);
    capStep(L, cap, mid, 12.0f);
    double in1, out1, sol1, left1; smokeSplit(vs, R, in1, out1, sol1, &left1);
    const double madeKept = in0 + out0;
    const double outFrac = (in1 + out1) > 0 ? out1 / (in1 + out1) : 0.0;
    const float wx = (R.x0 - R.wt) * VS;
    int open = 0;   // open positions through the blown wall plane
    for (int y = 0; y < R.hgt; ++y) for (int z = 0; z < R.in; ++z) {
        bool through = true;
        for (int x = -R.wt; x < 0 && through; ++x) if (L.sim->voxels().get(R.x0 + x, R.y0 + y, R.z0 + z)) through = false;
        if (through) ++open;
    }
    (void)wx;
    const bool closedHeld = madeKept > 0 && out0 / madeKept < 0.02;
    // the fire drives gas out by expansion only (a single opening has no inflow at the other height), so a few percent leave in 12 s;
    // what matters is that they leave through the hole: on its side of the room, not through the other walls
    out.ok = closedHeld && open >= 16 && outFrac > 0.03 && left1 >= 0.8 * out1 && sol1 < 0.01 * std::max(1e-9, in1 + out1) + 0.02;
    out.detail = fmt("closed room before the blast: %.1f%% of the smoke outside (%.3f of %.3f); wall opened by the real explosion: %d open positions through it; at +12 s %.1f%% of the smoke is outside, %.0f%% of that on the blown wall's side, smoke inside the three intact walls %.4f", madeKept > 0 ? 100.0 * out0 / madeKept : 0.0, out0, madeKept, open, 100.0 * outFrac, out1 > 0 ? 100.0 * left1 / out1 : 0.0, sol1);
    finishScene(&L, cap, out, "H");
    return out;
}

// ------------------------------------------------------------------------------------------------ J / K: heavy blocks dropped onto a building
struct DropResult { uint64_t removed = 0, impacts = 0; double energyJ = 0, maxJ = 0; int failed = 0, total = 0; int bodiesEnd = 0; double massT = 0; uint64_t bodyVox = 0; BodyAudit audit; uint64_t lost = 0; };
inline DropResult dropBlocks(Lab& L, Capture* cap, const world::Building& b, int n, float side, float dropHeight, float interval, float seconds) {
    DropResult D;
    const Vec3 c = centerOf(b);
    L.sim->voxels().loadAround(c, 60.0f);
    L.st().buildAndSolveSync(b.id, 2);
    const float roof = b.aabbMax[1] * VS;
    VoxelGrid g = concreteBlock(L, side, side, side);
    L.des().impactHook = [&D](const ContactEvent&, float e) { ++D.impacts; D.energyJ += e; D.maxJ = std::max(D.maxJ, (double)e); };
    const uint64_t rem0 = L.des().stats().voxelsRemoved;
    if (cap) g_frameHook(-1.0f);
    int spawned = 0;
    const int frames = (int)std::round(seconds * 60.0f), every = std::max(1, (int)std::round(interval * 60.0f));
    // first block exists at t = 0 (so the "before" frame shows it in the air above the roof)
    auto spawn = [&](int i) {
        const float ox = ((i % 3) - 1) * (side + 0.6f), oz = (((i / 3) % 2) - 0.5f) * (side + 0.6f);
        L.des().spawnBody(g, Vec3(c.x + ox - side * 0.5f, roof + dropHeight, c.z + oz - side * 0.5f), Quat(), Vec3(), Vec3(), 0);
        ++spawned;
    };
    if (n > 0) spawn(0);
    if (cap) g_frameHook(0.0f);
    for (int f = 0; f < frames; ++f) {
        if (f > 0 && f % every == 0 && spawned < n) spawn(spawned);
        L.step(c, 1.0f / 60.0f);
        if (cap) g_frameHook((float)(f + 1) / 60.0f);
    }
    L.des().impactHook = nullptr;
    D.removed = L.des().stats().voxelsRemoved - rem0;
    const BuildingStructure* bs = L.st().getGraph(b.id);
    D.failed = bs ? bs->failedCount : -1; D.total = bs ? (int)bs->elements.size() : 0;
    D.audit = auditBodies(L);
    D.bodiesEnd = D.audit.n; D.massT = D.audit.massT; D.bodyVox = D.audit.voxels;
    D.lost = L.des().ledger().lostTotal();
    return D;
}

inline SceneOut sceneHeavyImpact(const std::string& worldDir, Capture& cap, int quality) {
    SceneOut out; cap.tag = "J_heavy_debris_impact";
    Lab L; if (!L.init(worldDir, 2, quality, false)) { out.ok = false; out.detail = "no world"; return out; }
    const world::Building& b = L.data().buildings[55];
    const Vec3 c = centerOf(b);
    cap.setCamAround(Vec3(c.x, b.aabbMax[1] * VS * 0.5f + 3.0f, c.z), 14.0f, 35.0f, 10.0f, 2.8f);
    cap.install(); cap.attach(&L);
    // a 3 m concrete cube (about 65 t) released 15 m above the roof
    DropResult D = dropBlocks(L, &cap, b, 1, 3.0f, 15.0f, 1.0f, 12.0f);
    const double expectJ = 0.5 * 65000.0 * 2.0 * 9.81 * 15.0;
    out.ok = D.impacts >= 1 && D.maxJ >= 0.05 * expectJ && D.removed > 0 && D.lost == 0 && D.bodiesEnd >= 1;
    out.detail = fmt("65 t block from 15 m (free-fall energy ~%.1f MJ): %llu physics impacts (%.1f MJ summed, largest single %.1f MJ), %llu voxels removed from the building / block, failed elements %d of %d, bodies at the end %d", expectJ / 1e6,
                     (unsigned long long)D.impacts, D.energyJ / 1e6, D.maxJ / 1e6, (unsigned long long)D.removed, D.failed, D.total, D.bodiesEnd);
    finishScene(&L, cap, out, "J");
    return out;
}

// K: weight matters - the same roof under one block and under six
inline SceneOut sceneDebrisWeight(const std::string& worldDir, Capture& cap, int quality) {
    SceneOut out; cap.tag = "K_debris_weight";
    DropResult light, heavy;
    {
        Lab L; if (!L.init(worldDir, 2, quality, true)) { out.ok = false; out.detail = "no world"; return out; }
        Capture dummy; dummy.renderFrames = false; dummy.tag = "K_light"; dummy.dir = cap.dir; dummy.sq = cap.sq;
        dummy.install(); dummy.attach(&L);
        light = dropBlocks(L, &dummy, L.data().buildings[57], 1, 3.0f, 6.0f, 0.5f, 10.0f);
        dummy.uninstall();
    }
    Lab L; if (!L.init(worldDir, 2, quality, true)) { out.ok = false; out.detail = "no world"; return out; }
    const world::Building& b = L.data().buildings[57];
    const Vec3 c = centerOf(b);
    cap.setCamAround(Vec3(c.x, 3.5f, c.z), 10.0f, 35.0f, 12.0f, 3.0f);
    cap.install(); cap.attach(&L);
    heavy = dropBlocks(L, &cap, b, 6, 3.0f, 6.0f, 0.5f, 10.0f);
    out.ok = heavy.lost == 0 && light.lost == 0 && heavy.failed >= light.failed && heavy.removed > light.removed && heavy.massT >= 4.0 * light.massT * 0.5;
    out.detail = fmt("one 65 t block on the 1-storey building 57's roof: failed elements %d of %d, %llu voxels removed, %.0f t of blocks left as bodies; six blocks (390 t): failed %d of %d, %llu voxels removed, %.0f t left as bodies", light.failed, light.total,
                     (unsigned long long)light.removed, light.massT, heavy.failed, heavy.total, (unsigned long long)heavy.removed, heavy.massT);
    finishScene(&L, cap, out, "K");
    return out;
}

// ------------------------------------------------------------------------------------------------ L: six different buildings destroyed one after another in one session (time / memory trend)
inline SceneOut sceneRepeated(const std::string& worldDir, Capture& cap, int quality) {
    SceneOut out; cap.tag = "L_repeated_destruction";
    cap.renderFrames = false;
    Lab L; if (!L.init(worldDir, 2, quality, false)) { out.ok = false; out.detail = "no world"; return out; }
    cap.install(); cap.attach(&L);
    const uint32_t ids[6] = {52, 55, 56, 57, 53, 54};
    std::vector<float> p95s; std::vector<long> rss; std::vector<int> bodies;
    const long rss0 = rssKB();
    for (int cyc = 0; cyc < 6; ++cyc) {
        const world::Building& b = L.data().buildings[ids[cyc]];
        const Vec3 c = centerOf(b);
        L.sim->voxels().loadAround(c, 70.0f);
        L.st().buildAndSolveSync(b.id, 2);
        const size_t r0 = cap.rows.size();
        // base of the building cut away, a charge against its side, two blocks dropped on what is left
        for (float yy = b.aabbMin[1] * VS + 0.5f; yy < b.aabbMin[1] * VS + 2.5f; yy += 1.2f)
            for (float zz = b.aabbMin[2] * VS; zz <= b.aabbMax[2] * VS; zz += 1.8f)
                for (float xx = b.aabbMin[0] * VS; xx <= b.aabbMax[0] * VS; xx += 1.8f) L.des().carve(Vec3(xx, yy, zz), 1.6f, 12.0f, false);
        L.des().explode(Vec3(b.aabbMin[0] * VS - 0.5f, b.aabbMin[1] * VS + 2.0f, c.z), 4.0f, 1.5f);
        VoxelGrid g = concreteBlock(L, 2.0f, 2.0f, 2.0f);
        for (int i = 0; i < 2; ++i) L.des().spawnBody(g, Vec3(c.x - 4.0f + 6.0f * i, b.aabbMax[1] * VS + 10.0f, c.z), Quat(), Vec3(), Vec3(), 0);
        capStep(L, cap, c, 9.0f);
        std::vector<float> ms; for (size_t i = r0; i < cap.rows.size(); ++i) ms.push_back(cap.rows[i].simMs);
        p95s.push_back(Capture::pct(ms, 0.95));
        rss.push_back(rssKB());
        bodies.push_back((int)L.des().bodies().size());
    }
    // (the six buildings differ in size, so the cycles are not equal work: the time check is an absolute bound on every cycle's p95)
    float worstP95 = 0.0f; for (float v : p95s) worstP95 = std::max(worstP95, v);
    const bool timeOk = p95s.size() == 6 && worstP95 <= 50.0f;
    const bool memOk = rss.back() - rss[1] <= std::max(400000L, (long)(0.35 * (double)rss[1]));
    out.ok = timeOk && memOk;
    std::string cyc;
    for (int i = 0; i < 6; ++i) cyc += fmt("%s[%d] p95 %.1f ms, %d bodies, RSS %.0f MB", i ? "; " : "", i + 1, (double)p95s[i], bodies[i], rss[i] / 1024.0);
    out.detail = fmt("six DIFFERENT buildings destroyed one after another (not the same area again): %s; RSS at start %.0f MB; time ok %d, memory ok %d", cyc.c_str(), rss0 / 1024.0, (int)timeOk, (int)memOk);
    finishScene(&L, cap, out, "L");
    return out;
}
