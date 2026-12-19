// Water & tsunami physics (Phase 11).
//   hydrotest <worldDir>
//  1. Tsunami nesting: the 1 m local grid inside the 16 m city grid. Surface mismatch in the band
//     where both are drawn, Phase 10 coupling (mode 0) against the new two-way surface nesting.
//  2. Buoyancy: a wooden beam floats at its physical draft (600 / 1000 of its height under water),
//     a concrete block sinks to the bed, a steel-skinned air tank bobs high.
//  3. Currents: a tsunami sweeps the floating beam inland and tumbles it; it pushes the block.
//  4. Waves on walls: spray / crash events, instant breaks and progressive erosion of a wall.
//  5. Waterfall: a raised tank breached by a blast pours out as falling columns, and drains.
//  6. The player is swept by a strong flood current.
//  7. Persistence: the water survives save / load (no evaporation).
#include <chrono>
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include "core/Log.h"
#include "core/Settings.h"
#include "game/Player.h"
#include "physics/Physics.h"   // Jolt (BoxShape included there)
#include <Jolt/Physics/Body/BodyLock.h>
#include "game/Simulation.h"
#include "game/WaterSim.h"
#include "voxel/TerrainSystem.h"
#include "voxel/VoxelWorld.h"

using namespace ag;

static int fails = 0;
static bool verbose = std::getenv("HT_VERBOSE") != nullptr;
static void check(bool ok, const char* what, double v, const char* unit, double lo, double hi) {
    std::printf("    %-52s %10.3f %-6s (ok %.3g..%.3g) %s\n", what, v, unit, lo, hi, ok ? "ok" : "FAIL");
    if (!ok) ++fails;
}
static void range(const char* what, double v, const char* unit, double lo, double hi) { check(v >= lo && v <= hi, what, v, unit, lo, hi); }

struct Site { Vec3 beach, inland, sea; Vec3 dir; };

// a beach with deep water 30-60 m off it, the shore facing +dir
static bool findBeach(Simulation& s, Site& out) {
    const float sea = s.data().terrain.seaLevel;
    for (float z = -3500; z <= 3500; z += 16.0f)
        for (float x = -3500; x <= 3500; x += 16.0f) {
            float h = s.terrain().height(x, z);
            if (h < sea + 0.3f || h > sea + 4.0f) continue;
            const float dx[4] = {1, -1, 0, 0}, dz[4] = {0, 0, 1, -1};
            for (int k = 0; k < 4; ++k) {
                float h1 = s.terrain().height(x - dx[k] * 40.0f, z - dz[k] * 40.0f);
                float h2 = s.terrain().height(x + dx[k] * 30.0f, z + dz[k] * 30.0f);
                float h3 = s.terrain().height(x - dx[k] * 250.0f, z - dz[k] * 250.0f);
                float h4 = s.terrain().height(x - dx[k] * 450.0f, z - dz[k] * 450.0f);
                // open coast: deep water 250 and 450 m out, and 300 m to either side 250 m out (not a river)
                float l1 = s.terrain().height(x - dx[k] * 250.0f + dz[k] * 300.0f, z - dz[k] * 250.0f + dx[k] * 300.0f);
                float l2 = s.terrain().height(x - dx[k] * 250.0f - dz[k] * 300.0f, z - dz[k] * 250.0f - dx[k] * 300.0f);
                if (h1 < sea - 2.0f && h3 < sea - 3.0f && h4 < sea - 3.0f && l1 < sea - 2.0f && l2 < sea - 2.0f && h2 > sea + 0.5f &&
                    h2 < sea + 12.0f) {
                    out.beach = Vec3(x, h, z);
                    out.dir = Vec3(dx[k], 0, dz[k]);
                    out.sea = Vec3(x - dx[k] * 40.0f, sea, z - dz[k] * 40.0f);
                    out.inland = Vec3(x + dx[k] * 30.0f, h2, z + dz[k] * 30.0f);
                    return true;
                }
            }
        }
    return false;
}

static JPH::BodyID makeBox(Physics& ph, const Vec3& pos, const Vec3& half, float density, float friction = 0.6f) {
    JPH::BodyCreationSettings bcs(new JPH::BoxShape(toJ(half)), toJR(pos), JPH::Quat::sIdentity(), JPH::EMotionType::Dynamic, Layers::MOVING);
    bcs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
    bcs.mMassPropertiesOverride.mMass = density * 8.0f * half.x * half.y * half.z;
    bcs.mFriction = friction;
    bcs.mLinearDamping = 0.0f;
    bcs.mAngularDamping = 0.0f;
    return ph.bi().CreateAndAddBody(bcs, JPH::EActivation::Activate);
}

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: hydrotest <worldDir>\n"); return 2; }
    logInit("hydrotest.log");
    Settings set;
    set.applyPreset(Preset::Low);
    const std::string world = argv[1];
    const float dt = 1.0f / 30.0f;
    double t0 = nowSeconds();
    if (std::getenv("HT_MAP")) {   // a coarse sea map of the 8 km world (where is the open water?)
        auto s = std::make_unique<Simulation>(set);
        std::string err;
        s->init(world, err);
        for (float z = -4000; z <= 4000; z += 250) {
            for (float x = -4000; x <= 4000; x += 125) {
                float h = s->terrain().height(x, z);
                std::putchar(h < -3 ? '~' : (h < 0 ? '-' : (h < 3 ? '.' : '#')));
            }
            std::putchar('\n');
        }
        return 0;
    }

    // ---------------------------------------------------------------- 1. nesting
    std::printf("\n[1] tsunami: the 1 m local grid nested in the 16 m city grid\n");
    float rms[2] = {0, 0}, mx[2] = {0, 0};
    for (int mode = 0; mode < 2; ++mode) {
        auto s = std::make_unique<Simulation>(set);
        std::string err;
        if (!s->init(world, err)) { std::printf("init failed: %s\n", err.c_str()); return 1; }
        Site site;
        if (!findBeach(*s, site)) { std::printf("  FAIL: no beach\n"); return 1; }
        if (mode == 0)
            std::printf("  beach at (%.0f, %.0f), shore facing (%.0f, %.0f), sea bed 40 m out %.1f m below sea level\n", site.beach.x, site.beach.z,
                        site.dir.x, site.dir.z, s->data().terrain.seaLevel - s->terrain().height(site.sea.x, site.sea.z));
        Vec3 focus = site.beach + site.dir * 20.0f;
        s->preload(focus, 64.0f);
        s->waterSim().setCouplingMode(mode);
        s->waterSim().triggerWave(8.5f, 22.0f, Vec2(site.dir.x, site.dir.z));
        double acc = 0;
        int n = 0;
        for (int i = 0; i < 70 * 30; ++i) {
            s->update(dt, focus);
            const WaterSimStats& st = s->waterSim().stats();
            if (st.seamRmsM > 0) { acc += st.seamRmsM; ++n; mx[mode] = std::max(mx[mode], st.seamMaxM); }
        }
        rms[mode] = n ? (float)(acc / n) : 0.0f;
        std::printf("  %s: surface mismatch local vs city grid: mean RMS %.3f m, worst %.2f m (%d samples)\n",
                    mode ? "new two-way nesting " : "Phase 10 rim coupling", rms[mode], mx[mode], n);
    }
    // when does the new wave reach the beach? (launched offshore of the player)
    {
        auto s = std::make_unique<Simulation>(set);
        std::string err;
        s->init(world, err);
        Site site;
        findBeach(*s, site);
        Vec3 focus = site.beach + site.dir * 20.0f;
        s->preload(focus, 64.0f);
        for (int i = 0; i < 30; ++i) s->update(dt, focus);
        float base = s->waterSim().surfaceYAt(site.beach.x, site.beach.z);
        s->waterSim().triggerWave(8.5f, 22.0f, Vec2(site.dir.x, site.dir.z));
        float tArr = -1, peak = 0;
        for (int i = 0; i < 150 * 30; ++i) {
            s->update(dt, focus);
            float d = s->waterSim().depthAt(site.beach.x, site.beach.z);
            float sy = s->waterSim().surfaceYAt(site.beach.x, site.beach.z);
            if (d > 0.05f) peak = std::max(peak, sy - base);
            if (tArr < 0 && d > 0.05f && sy - base > 1.0f) tArr = i * dt;
            if (verbose && i % 150 == 0) {
                float md;
                std::printf("      t %.0f beach surface %+.2f m, city grid 200 m out %.2f, 600 m out %.2f\n", i * dt, sy - base,
                            s->waterSim().macroSurfaceAt(site.beach.x - site.dir.x * 200, site.beach.z - site.dir.z * 200, &md),
                            s->waterSim().macroSurfaceAt(site.beach.x - site.dir.x * 600, site.beach.z - site.dir.z * 600, &md));
            }
        }
        Vec2 o = s->waterSim().waveOrigin(), wd = s->waterSim().waveDirection();
        std::printf("  8.5 m tsunami launched offshore at (%.0f, %.0f), %.0f m from the beach, travelling (%.2f, %.2f): reaches the beach after %.0f s, "
                    "run-up %.1f m above the calm sea\n",
                    o.x, o.y, std::hypot(o.x - site.beach.x, o.y - site.beach.z), wd.x, wd.y, tArr, peak);
        check(tArr > 1 && tArr < 60, "arrives (from the launch line) in under a minute", tArr, "s", 1, 60);
        range("run-up at the beach", peak, "m", 2.0, 15.0);
    }
    check(rms[1] < 0.15f * rms[0], "mean seam RMS under 15 % of the Phase 10 coupling", rms[1], "m", 0, 0.15 * rms[0]);
    range("mean seam RMS while an 8.5 m bore crosses the rim", rms[1], "m", 0, 1.0);

    // ---------------------------------------------------------------- 2-3. buoyancy, current
    std::printf("\n[2] buoyancy in still water, [3] the tsunami current\n");
    {
        auto s = std::make_unique<Simulation>(set);
        std::string err;
        if (!s->init(world, err)) return 1;
        Site site;
        findBeach(*s, site);
        Vec3 focus = site.beach - site.dir * 40.0f;   // the grid centred out at sea (deepest water)
        site.sea = focus;
        s->waterSim().setSeaState(0.0f);   // a calm day: the hydrostatics, then a storm sea
        s->preload(site.beach, 64.0f);
        for (int i = 0; i < 90; ++i) s->update(dt, focus);   // the sea settles in the local grid
        Physics& ph = s->physics();
        float surf0 = s->waterSim().surfaceYAt(site.sea.x, site.sea.z);
        {   // the currents in calm water (swell only): speed percentiles over the wet cells
            std::vector<float> sp;
            // inside the grid (the outer 14 m are where the swell is forced in), in water deeper than 30 cm
            for (float z = -50; z <= 50; z += 2)
                for (float x = -50; x <= 50; x += 2) {
                    float d = s->waterSim().depthAt(focus.x + x, focus.z + z);
                    if (d < 0.3f) continue;
                    Vec2 v = s->waterSim().velocityAt(focus.x + x, focus.z + z);
                    sp.push_back(std::sqrt(v.x * v.x + v.y * v.y));
                }
            std::sort(sp.begin(), sp.end());
            if (verbose) {   // continuity check of the velocity scale: dh/dt against -div(u h), deep cells
                std::vector<float> h0, h1;
                std::vector<Vec2> q;
                std::vector<Vec3> pts;
                for (float z = -40; z <= 40; z += 4)
                    for (float x = -40; x <= 40; x += 4) pts.push_back(Vec3(focus.x + x, 0, focus.z + z));
                for (auto& p : pts) h0.push_back(s->waterSim().depthAt(p.x, p.z));
                double num = 0, den = 0;
                int used = 0;
                std::vector<float> div;
                for (auto& p : pts) {
                    auto uh = [&](float x, float z) { Vec2 v = s->waterSim().velocityAt(x, z); float d = s->waterSim().depthAt(x, z); return Vec2(v.x * d, v.y * d); };
                    float dq = (uh(p.x + 1, p.z).x - uh(p.x - 1, p.z).x) / 2.0f + (uh(p.x, p.z + 1).y - uh(p.x, p.z - 1).y) / 2.0f;
                    div.push_back(-dq);
                }
                s->update(dt, focus);
                for (size_t i = 0; i < pts.size(); ++i) {
                    float d1 = s->waterSim().depthAt(pts[i].x, pts[i].z);
                    if (h0[i] < 1.0f || d1 < 1.0f) continue;
                    float dhdt = (d1 - h0[i]) / dt;
                    num += dhdt * div[i];
                    den += div[i] * div[i];
                    ++used;
                }
                std::printf("      continuity: dh/dt = %.3f x (-div(u h)) over %d deep cells\n", den > 0 ? num / den : 0.0, used);
            }
            float p50 = sp.empty() ? 0 : sp[sp.size() / 2], p95 = sp.empty() ? 0 : sp[sp.size() * 95 / 100],
                  p99 = sp.empty() ? 0 : sp[sp.size() * 99 / 100];
            // a calm 0.15 m swell in ~2 m of water: orbital currents ~ eta sqrt(g / h) ~ 0.35 m/s,
            // the run-up on the beach faster
            std::printf("  currents in the swell: median %.2f m/s, 95th percentile %.2f m/s, 99th %.2f (%zu cells)\n", p50, p95, p99, sp.size());
            range("calm-sea currents, median", p50, "m/s", 0, 0.8);
            range("calm-sea currents, 95th percentile (beach run-up)", p95, "m/s", 0, 2.5);
        }
        float bed = s->terrain().height(site.sea.x, site.sea.z);
        std::printf("  test water: surface %.2f m, bed %.2f m (%.1f m deep)\n", surf0, bed, surf0 - bed);
        JPH::BodyID wood = makeBox(ph, Vec3(site.sea.x, surf0 + 1.5f, site.sea.z), Vec3(1.0f, 0.25f, 0.5f), 600.0f);
        JPH::BodyID conc = makeBox(ph, Vec3(site.sea.x + 6.0f * site.dir.z, surf0 + 1.5f, site.sea.z + 6.0f * site.dir.x), Vec3(0.5f, 0.5f, 0.5f), 2400.0f);
        JPH::BodyID tank = makeBox(ph, Vec3(site.sea.x - 6.0f * site.dir.z, surf0 + 1.5f, site.sea.z - 6.0f * site.dir.x), Vec3(0.6f, 0.6f, 0.6f), 150.0f);
        int maxIn = 0, maxFloat = 0;
        float offSurf = 0;   // how far the beam's centre strays from the (swell) surface once settled
        double dW = 0, dT = 0;   // drafts averaged over the last 6 s (the swell moves them)
        float tankTilt = 0;
        int nAvg = 0;
        for (int i = 0; i < 25 * 30; ++i) {
            s->update(dt, focus);
            maxIn = std::max(maxIn, s->waterSim().stats().bodiesInWater);
            maxFloat = std::max(maxFloat, s->waterSim().stats().bodiesFloating);
            if (i > 15 * 30) {
                Vec3 q = fromJ(JPH::Vec3(ph.bi().GetCenterOfMassPosition(wood)));
                offSurf = std::max(offSurf, std::fabs(q.y - s->waterSim().surfaceYAt(q.x, q.z)));
            }
            if (verbose && i % 60 == 0) {
                JPH::BodyLockRead lk(ph.system().GetBodyLockInterface(), tank);
                JPH::AABox bb = lk.GetBody().GetWorldSpaceBounds();
                Vec3 t = fromJ(JPH::Vec3(ph.bi().GetCenterOfMassPosition(tank)));
                JPH::Quat r = lk.GetBody().GetRotation();
                float best = 0;
                for (JPH::Vec3 ax : {JPH::Vec3(1, 0, 0), JPH::Vec3(0, 1, 0), JPH::Vec3(0, 0, 1)}) best = std::max(best, std::fabs((r * ax).GetY()));
                std::printf("      tank t %.0f y %.2f aabb %.2f..%.2f surface %.2f vy %.2f tilt %.0f w %.2f\n", i * dt, t.y, bb.mMin.GetY(), bb.mMax.GetY(),
                            s->waterSim().surfaceYAt(t.x, t.z), fromJ(ph.bi().GetLinearVelocity(tank)).y, std::acos(std::min(best, 1.0f)) / kDeg2Rad,
                            length(fromJ(ph.bi().GetAngularVelocity(tank))));
            }
            if (i > 19 * 30) {
                // draft from the true bottom (the lowest corner) and the true height along up
                auto draft = [&](JPH::BodyID id, float halfY) {
                    JPH::BodyLockRead lk(ph.system().GetBodyLockInterface(), id);
                    JPH::AABox bb = lk.GetBody().GetWorldSpaceBounds();
                    Vec3 c = fromJ(JPH::Vec3(lk.GetBody().GetCenterOfMassPosition()));
                    (void)halfY;
                    return std::clamp((s->waterSim().surfaceYAt(c.x, c.z) - bb.mMin.GetY()) / (bb.mMax.GetY() - bb.mMin.GetY()), 0.0f, 1.0f);
                };
                dW += draft(wood, 0.25f);
                dT += draft(tank, 0.6f);
                ++nAvg;
                if (i == 25 * 30 - 1) {
                    JPH::BodyLockRead lk(ph.system().GetBodyLockInterface(), tank);
                    // the face closest to horizontal: the body axis most aligned with world up
                    JPH::Quat r = lk.GetBody().GetRotation();
                    float best = 0;
                    for (JPH::Vec3 ax : {JPH::Vec3(1, 0, 0), JPH::Vec3(0, 1, 0), JPH::Vec3(0, 0, 1)}) best = std::max(best, std::fabs((r * ax).GetY()));
                    tankTilt = std::acos(std::clamp(best, 0.0f, 1.0f)) / kDeg2Rad;
                }
            }
        }
        auto posOf = [&](JPH::BodyID id) { return fromJ(JPH::Vec3(ph.bi().GetCenterOfMassPosition(id))); };
        Vec3 pw = posOf(wood), pc = posOf(conc), pt = posOf(tank);
        float sw = s->waterSim().surfaceYAt(pw.x, pw.z), sc = s->waterSim().surfaceYAt(pc.x, pc.z), st = s->waterSim().surfaceYAt(pt.x, pt.z);
        // draft of the beam: the part below the surface / its 0.5 m height (Archimedes: 0.6)
        float draftW = nAvg ? (float)(dW / nAvg) : 0.0f, draftT = nAvg ? (float)(dT / nAvg) : 0.0f;
        (void)sw;
        (void)st;
        float bedC = s->terrain().height(pc.x, pc.z);
        std::printf("  tank tilt %.0f deg; drafts averaged over 6 s of swell: beam %.2f, tank %.2f; the block's centre is %.2f m above the bed (%.2f m below the "
                    "surface); bodies in water %d, floating %d\n",
                    tankTilt, draftW, draftT, pc.y - bedC, sc - pc.y, maxIn, maxFloat);
        range("wooden beam draft (Archimedes 0.60)", draftW, "", 0.45, 0.75);
        range("light tank draft (Archimedes 0.15)", draftT, "", 0.05, 0.3);
        range("light box floats flat in a calm sea (tilt of its nearest face)", tankTilt, "deg", 0, 15);
        range("concrete block sank to the bed (centre above the bed)", pc.y - bedC, "m", 0.3, 0.9);
        range("beam rides the swell (centre to surface, max)", offSurf, "m", 0, 0.6);
        check(maxIn >= 3, "bodies seen in the water", maxIn, "", 3, 100);
        // a storm sea (1 m swell): everything that floats stays afloat, nothing is flung about
        s->waterSim().setSeaState(1.0f);
        float maxV = 0, minDraftW = 1;
        for (int i = 0; i < 20 * 30; ++i) {
            s->update(dt, focus);
            if (i < 8 * 30) continue;
            maxV = std::max(maxV, length(fromJ(ph.bi().GetLinearVelocity(tank))));
            JPH::BodyLockRead lk(ph.system().GetBodyLockInterface(), wood);
            JPH::AABox bb = lk.GetBody().GetWorldSpaceBounds();
            Vec3 c = fromJ(JPH::Vec3(lk.GetBody().GetCenterOfMassPosition()));
            minDraftW = std::min(minDraftW, std::clamp((s->waterSim().surfaceYAt(c.x, c.z) - bb.mMin.GetY()) / (bb.mMax.GetY() - bb.mMin.GetY()), 0.0f, 1.0f));
        }
        std::printf("  storm sea (1 m swell): light tank speed up to %.1f m/s, beam's draft never below %.2f\n", maxV, minDraftW);
        range("storm swell: the light tank rides the surf (no fling)", maxV, "m/s", 0, 8.0);
        check(minDraftW > 0.2f, "storm swell: the beam is always in the water", minDraftW, "", 0.2, 1);

    }
    {
        // the tsunami: a beam floating 12 m off the beach is carried inland and tumbles, a block in
        // the shallows is shoved up the beach
        auto s = std::make_unique<Simulation>(set);
        std::string err;
        if (!s->init(world, err)) return 1;
        Site site;
        findBeach(*s, site);
        Vec3 focus = site.beach;
        s->preload(focus, 64.0f);
        for (int i = 0; i < 60; ++i) s->update(dt, focus);
        Physics& ph = s->physics();
        Vec3 pw0 = site.beach - site.dir * 12.0f, pc0 = site.beach - site.dir * 6.0f + Vec3(site.dir.z, 0, site.dir.x) * 5.0f;
        float sw0 = s->waterSim().surfaceYAt(pw0.x, pw0.z);
        JPH::BodyID wood = makeBox(ph, Vec3(pw0.x, sw0 + 0.4f, pw0.z), Vec3(1.0f, 0.25f, 0.5f), 600.0f);
        JPH::BodyID conc = makeBox(ph, Vec3(pc0.x, s->terrain().height(pc0.x, pc0.z) + 0.6f, pc0.z), Vec3(0.5f, 0.5f, 0.5f), 2400.0f);
        for (int i = 0; i < 4 * 30; ++i) s->update(dt, focus);
        auto posOf = [&](JPH::BodyID id) { return fromJ(JPH::Vec3(ph.bi().GetCenterOfMassPosition(id))); };
        Vec3 w0 = posOf(wood), c0 = posOf(conc);
        float maxSpin = 0, maxDrag = 0;
        s->waterSim().triggerWave(6.0f, 18.0f, Vec2(site.dir.x, site.dir.z));
        for (int i = 0; i < 30 * 30; ++i) {
            s->update(dt, focus);
            maxSpin = std::max(maxSpin, length(fromJ(ph.bi().GetAngularVelocity(wood))));
            maxDrag = std::max(maxDrag, s->waterSim().stats().maxDragN);
        }
        Vec3 w1 = posOf(wood), c1 = posOf(conc);
        float carried = dot(w1 - w0, site.dir), shoved = length(Vec3(c1.x - c0.x, 0, c1.z - c0.z));
        std::printf("  6 m tsunami, 30 s: beam carried %.1f m inland (spin up to %.2f rad/s), block moved %.1f m, peak drag %.0f kN\n", carried,
                    maxSpin, shoved, maxDrag * 0.001f);
        check(carried > 15.0f, "the floating beam is swept inland", carried, "m", 15, 1e9);
        check(maxSpin > 0.5f, "the current tumbles it", maxSpin, "rad/s", 0.5, 1e9);
        check(shoved > 0.5f, "the concrete block is shoved", shoved, "m", 0.5, 1e9);
        bool finite = std::isfinite(w1.x) && std::isfinite(w1.y) && std::isfinite(c1.y);
        check(finite && length(fromJ(ph.bi().GetLinearVelocity(wood))) < 60.0f, "no physics explosion", length(fromJ(ph.bi().GetLinearVelocity(wood))), "m/s", 0, 60);
    }

    // ---------------------------------------------------------------- 4. walls
    std::printf("\n[4] tsunami against a beach-front wall: spray events, breaks, progressive erosion\n");
    {
        auto s = std::make_unique<Simulation>(set);
        std::string err;
        if (!s->init(world, err)) return 1;
        Site site;
        findBeach(*s, site);
        Vec3 focus = site.beach + site.dir * 10.0f;
        s->preload(focus, 64.0f);
        // a 12 m brick wall 3 m tall facing the sea, 6 m inland of the beach line
        Vec3 c = site.beach + site.dir * 6.0f;
        Vec3 side(site.dir.z, 0, site.dir.x);
        int placed = 0;
        uint8_t brick = 0;
        for (int i = 1; i < 256 && !brick; ++i)
            if (s->data().materialOf((uint8_t)i).name == "brick") brick = (uint8_t)i;
        if (!brick) brick = 2;
        for (int a = -24; a <= 24; ++a)
            for (int t = 0; t < 2; ++t) {
                Vec3 p = c + side * (a * VS) + site.dir * (t * VS);
                float g = s->terrain().height(p.x, p.z);
                for (int y = 0; y < 12; ++y) {
                    s->voxels().set((int)std::floor(p.x / VS), (int)std::floor(g / VS) + y, (int)std::floor(p.z / VS), brick);
                    ++placed;
                }
            }
        uint64_t dmg0 = s->waterSim().stats().voxelsDamaged;
        s->waterSim().triggerWave(5.0f, 20.0f, Vec2(site.dir.x, site.dir.z));
        int impacts = 0;
        float peakKPa = 0;
        for (int i = 0; i < 40 * 30; ++i) {
            s->update(dt, focus);
            for (const WaterImpact& im : s->waterSim().impacts()) { ++impacts; peakKPa = std::max(peakKPa, im.pressureKPa); }
            s->waterSim().impacts().clear();
        }
        const WaterSimStats& st = s->waterSim().stats();
        std::printf("  %d wall voxels; %d impact events (peak %.0f kPa), %llu voxels broken, %llu of them by progressive erosion\n", placed,
                    impacts, peakKPa, (unsigned long long)(st.voxelsDamaged - dmg0), (unsigned long long)st.voxelsEroded);
        check(impacts >= 3, "spray / crash events at the wall", impacts, "", 3, 1e9);
        check(st.voxelsDamaged > dmg0, "the wave damages the wall", (double)(st.voxelsDamaged - dmg0), "voxels", 1, 1e9);
    }

    // ---------------------------------------------------------------- 5. waterfall
    std::printf("\n[5] a raised tank breached: waterfall and drain\n");
    {
        auto s = std::make_unique<Simulation>(set);
        std::string err;
        if (!s->init(world, err)) return 1;
        const float sea = s->data().terrain.seaLevel;
        Vec3 site;
        bool found = false;
        for (float z = -1200; z <= 1200 && !found; z += 40.0f)
            for (float x = -1200; x <= 1200 && !found; x += 40.0f) {
                float h = s->terrain().height(x, z);
                if (h > sea + 8.0f && h < sea + 30.0f && std::fabs(s->terrain().height(x + 8, z) - h) < 0.6f) { site = Vec3(x, h, z); found = true; }
            }
        s->preload(site, 64.0f);
        int bx = (int)std::floor(site.x / VS), bz = (int)std::floor(site.z / VS);
        int g = (int)std::floor((site.y + 0.3f) / VS);
        int by = g + 12;   // tank floor 3 m up on a solid plinth
        for (int y = g; y < by; ++y)
            for (int dz = -10; dz <= 10; ++dz)
                for (int dx = -10; dx <= 10; ++dx) s->voxels().set(bx + dx, y, bz + dz, 1);
        for (int dy = 0; dy < 12; ++dy)
            for (int dz = -10; dz <= 10; ++dz)
                for (int dx = -10; dx <= 10; ++dx) {
                    bool wall = dy <= 1 || std::abs(dx) >= 9 || std::abs(dz) >= 9;
                    s->voxels().set(bx + dx, by + dy, bz + dz, wall ? 1 : 0);
                }
        Vec3 inside((bx + 0.5f) * VS, (by + 6.0f) * VS, (bz + 0.5f) * VS);
        for (int i = 0; i < 150; ++i) {
            s->waterSim().injectHoseWater(inside, 2.4f * dt, s->voxels(), s->terrain());
            s->update(dt, site);
        }
        float d0 = s->waterSim().voxelFluid().waterDepthAt(inside.x, inside.z);
        float vol0 = s->waterSim().voxelFluid().stats().totalVolumeM3;
        // blast a hole low in the +x wall
        for (int dy = 2; dy <= 6; ++dy)
            for (int dz = -4; dz <= 4; ++dz)
                for (int dx = 8; dx <= 11; ++dx) s->voxels().set(bx + dx, by + dy, bz + dz, 0);
        int maxCols = 0;
        float maxFlow = 0, tHalf = -1;
        for (int i = 0; i < 8 * 30; ++i) {
            s->update(dt, site);
            const VoxelFluidStats& vs = s->waterSim().voxelFluid().stats();
            maxCols = std::max(maxCols, vs.fallingColumns);
            maxFlow = std::max(maxFlow, vs.fallFlow);
            float d = s->waterSim().voxelFluid().waterDepthAt(inside.x, inside.z);
            if (tHalf < 0 && d < 0.5f * d0) tHalf = i * dt;
        }
        float d1 = s->waterSim().voxelFluid().waterDepthAt(inside.x, inside.z);
        std::printf("  tank %.2f m deep (%.1f m3); breach: up to %d falling columns (flow %.1f), half drained after %.1f s, %.2f m left after 8 s\n", d0,
                    vol0, maxCols, maxFlow, tHalf, d1);
        check(d0 > 0.6f, "the tank fills", d0, "m", 0.6, 1e9);
        check(maxCols >= 3, "a waterfall pours out of the breach", maxCols, "columns", 3, 1e9);
        check(tHalf > 0 && tHalf < 6.0f, "it drains quickly (head-driven outflow)", tHalf, "s", 0, 6);
    }

    // ---------------------------------------------------------------- 6. player
    std::printf("\n[6] the player in a strong flood current\n");
    {
        auto s = std::make_unique<Simulation>(set);
        std::string err;
        if (!s->init(world, err)) return 1;
        Site site;
        findBeach(*s, site);
        s->preload(site.inland, 48.0f);
        for (int i = 0; i < 20; ++i) s->update(dt, site.inland);
        Player p;
        p.init(s->physics(), site.inland + Vec3(0, 0.1f, 0), 0);
        PlayerInput none;
        for (int i = 0; i < 60; ++i) p.fixedUpdate(1 / 60.0f, none, s->physics(), s->terrain(), s->data().terrain.seaLevel);
        Vec3 a = p.feet();
        Vec2 flow(site.dir.z * 5.0f, site.dir.x * 5.0f);   // along the shore, 5 m/s
        for (int i = 0; i < 120; ++i) {
            p.setFlood(p.feet().y + 1.4f, 1.4f, flow);
            p.fixedUpdate(1 / 60.0f, none, s->physics(), s->terrain(), s->data().terrain.seaLevel);
        }
        Vec3 b = p.feet();
        float moved = length(Vec3(b.x - a.x, 0, b.z - a.z));
        std::printf("  1.4 m deep, 5 m/s current for 2 s: carried %.1f m, swept off the feet %d, swimming %d\n", moved, (int)p.sweptAway(),
                    (int)p.swimming());
        check(moved > 4.0f && p.sweptAway(), "the current takes the player", moved, "m", 4, 1e9);
        p.shutdown();
    }

    // ---------------------------------------------------------------- 7. persistence
    std::printf("\n[7] the water stays (save / load, no evaporation)\n");
    {
        auto s = std::make_unique<Simulation>(set);
        std::string err;
        if (!s->init(world, err)) return 1;
        const float sea = s->data().terrain.seaLevel;
        Vec3 site2;
        bool found = false;
        for (float z = -1200; z <= 1200 && !found; z += 40.0f)
            for (float x = -1200; x <= 1200 && !found; x += 40.0f) {
                float h = s->terrain().height(x, z);
                if (h > sea + 6.0f && h < sea + 30.0f) { site2 = Vec3(x, h, z); found = true; }
            }
        s->terrain().crater(site2, 6.0f, 3.0f);
        s->preload(site2, 64.0f);
        s->waterSim().setRainIntensity(1.0f);
        for (int i = 0; i < 20 * 30; ++i) s->update(dt, site2);
        s->waterSim().setRainIntensity(0.0f);
        for (int i = 0; i < 20 * 30; ++i) s->update(dt, site2);
        // the crater pool (a dry inland site: what stays is what the crater holds)
        float v0 = s->waterSim().depthAt(site2.x, site2.z);
        for (int i = 0; i < 60 * 30; ++i) s->update(dt, site2);
        float v1 = s->waterSim().depthAt(site2.x, site2.z);
        bool saved = s->waterSim().saveState("hydrotest_water.bin");
        auto r = std::make_unique<Simulation>(set);
        r->init(world, err);
        r->terrain().crater(site2, 6.0f, 3.0f);
        r->preload(site2, 64.0f);
        r->update(dt, site2);
        bool loaded = r->waterSim().loadState("hydrotest_water.bin", r->voxels(), r->terrain());
        r->update(dt, site2);
        float v2 = r->waterSim().depthAt(site2.x, site2.z);
        std::printf("  crater pool %.2f m deep; after another minute %.2f m; saved %d, reloaded %d: %.2f m\n", v0, v1, (int)saved, (int)loaded, v2);
        check(v0 > 0.3f, "rain pooled in the crater", v0, "m", 0.3, 1e9);
        check(v1 > 0.9f * v0, "no evaporation over a minute", v1 / std::max(v0, 1e-3f), "ratio", 0.9, 1e9);
        check(saved && loaded && std::fabs(v2 - v1) < 0.05f * v1 + 0.02f, "save / load keeps the water", v2 / std::max(v1, 1e-3f), "ratio", 0.95, 1.05);
        std::remove("hydrotest_water.bin");
    }

    std::printf("\n%s (%d failures) in %.0f s\n", fails ? "FAILED" : "PASSED", fails, nowSeconds() - t0);
    return fails ? 1 : 0;
}
