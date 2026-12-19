#include "fx/Particles.h"
#include "fx/SmokeField.h"
#include "fx/VolumeSmoke.h"
#include "voxel/TerrainSystem.h"
#include "voxel/VoxelWorld.h"
#include <unordered_map>

#include <algorithm>
#include <cmath>

namespace ag {

uint32_t rgba(float r, float g, float b, float a) {
    auto c = [](float v) { return (uint32_t)std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f); };
    return c(r) | (c(g) << 8) | (c(b) << 16) | (c(a) << 24);
}

uint32_t lerpColor(uint32_t a, uint32_t b, float t) {
    uint32_t out = 0;
    for (int i = 0; i < 4; ++i) {
        float x = (float)((a >> (i * 8)) & 255), y = (float)((b >> (i * 8)) & 255);
        out |= (uint32_t)std::lround(x + (y - x) * t) << (i * 8);
    }
    return out;
}

int Particles::scaleCount(int base, int level) {
    if (level <= 0 || base <= 0) return 0;
    if (level == 1) return std::max(1, (int)std::lround(base * 0.4f));
    if (level >= 3) return (int)std::lround(base * 1.5f);
    return base;
}

float Particles::scaleChance(float base, int level) {
    if (level <= 0) return 0.0f;
    if (level == 1) return base * 0.4f;
    if (level >= 3) return std::min(1.0f, base * 1.5f);
    return base;
}

void Particles::setEffects(const EffectsSettings& e) {
    setEffects(e.effectiveSmoke(), e.effectiveDust(), e.effectiveFire(), e.effectiveSparks(), e.effectiveLights());
}

void Particles::setEffects(int smoke, int dust, int fire, int sparks, int lights) {
    fxSmoke_ = std::clamp(smoke, 0, 3);
    fxDust_ = std::clamp(dust, 0, 3);
    fxFire_ = std::clamp(fire, 0, 3);
    fxSparks_ = std::clamp(sparks, 0, 3);
    fxLights_ = std::clamp(lights, 0, 3);
    if (!items_.empty() && (fxSmoke_ == 0 || fxDust_ == 0 || fxFire_ == 0 || fxSparks_ == 0)) {
        items_.erase(std::remove_if(items_.begin(), items_.end(), [&](const Particle& q) {
            if (fxSmoke_ == 0 && q.type == PType::Smoke) return true;
            if (fxDust_ == 0 && (q.type == PType::Dust || q.type == PType::Shock)) return true;
            if (fxFire_ == 0 && (q.type == PType::Fire || q.type == PType::Flash)) return true;
            if (fxSparks_ == 0 && (q.type == PType::Spark || q.type == PType::Ember)) return true;
            return false;
        }), items_.end());
    }
    if (fxLights_ == 0 && !lights_.empty()) lights_.clear();
}

Particle& Particles::add() {
    if ((int)items_.size() < limit_) {
        items_.emplace_back();
        return items_.back();
    }
    // replace the particle closest to the end of its life
    size_t best = 0;
    float bestT = -1;
    for (size_t i = 0; i < items_.size(); i += std::max<size_t>(1, items_.size() / 64)) {
        float t = items_[i].life / items_[i].maxLife;
        if (t > bestT) { bestT = t; best = i; }
    }
    items_[best] = Particle();
    return items_[best];
}

Particle& Particles::addSmoke() {
    int smokeCnt = 0;
    size_t oldestIdx = 0;
    float oldestT = -1.0f;
    for (size_t i = 0; i < items_.size(); ++i) {
        if (items_[i].type == PType::Smoke) {
            ++smokeCnt;
            float ageT = items_[i].life / std::max(0.01f, items_[i].maxLife);
            if (ageT > oldestT) { oldestT = ageT; oldestIdx = i; }
        }
    }
    if (smokeCnt >= kMaxSmokeParticles) {
        items_[oldestIdx] = Particle();
        return items_[oldestIdx];
    }
    return add();
}

void Particles::light(const Vec3& p, const Vec3& color, float radius, float life) {
    if (fxLights_ <= 0) return;
    if (lights_.size() >= 32) {
        auto it = std::min_element(lights_.begin(), lights_.end(),
                                   [](const DynLight& a, const DynLight& b) { return a.maxLife - a.life < b.maxLife - b.life; });
        lights_.erase(it);
    }
    lights_.push_back({p, color, radius, 0, life});
}

bool Particles::volumeSmokeOn() const { return volume_ && volume_->enabled() && fxSmoke_ > 0; }

void Particles::explosion(const Vec3& p, float r) {
    const bool vol = volumeSmokeOn();
    if (vol) {
        // energy of the blast from its radius (about 0.05 MJ per cubic metre of fireball); the 3D fluid makes the smoke
        const float mj = 0.05f * r * r * r;
        volume_->emitBlast(p + Vec3(0, r * 0.25f, 0), mj, r * 0.9f);
    }
    if (teardownVfx_) {
        // 1. Brief blinding white-orange detonation core flash (additive)
        int nFlash = scaleCount(std::min(16, (int)(6 + r * 2)), fxFire_);
        for (int i = 0; i < nFlash; ++i) {
            Particle& q = add();
            Vec3 d = rng_.unitSphere();
            q.p = p + d * (r * 0.25f * rng_.f01());
            q.v = d * (r * rng_.range(2.5f, 5.5f));
            q.size = r * rng_.range(0.55f, 1.15f);
            q.grow = r * 2.2f;
            q.maxLife = rng_.range(0.14f, 0.28f);
            q.drag = 4.5f; q.gravity = -0.2f;
            q.c0 = rgba(1.0f, 0.96f, 0.80f, 1.0f);
            q.c1 = rgba(1.0f, 0.50f, 0.08f, 0.0f);
            q.type = PType::Fire; q.additive = 1;
            q.rot = rng_.range(0, 6.28f); q.spin = rng_.range(-3.0f, 3.0f);
        }
        // 2. Non-additive turbulent blackbody fire tongues (gives Teardown's crisp fiery-orange + charred-soot look!)
        int nFire = scaleCount(std::min(44, (int)(14 + r * 7)), fxFire_);
        for (int i = 0; i < nFire; ++i) {
            Particle& q = add();
            Vec3 d = rng_.unitSphere();
            d.y = std::fabs(d.y) * 0.9f + 0.25f;
            q.p = p + d * (r * 0.42f * rng_.f01());
            q.v = d * (r * rng_.range(1.6f, 4.4f)) + Vec3(0, r * rng_.range(1.4f, 3.0f), 0);
            q.size = r * rng_.range(0.45f, 0.95f);
            q.grow = r * rng_.range(0.9f, 1.6f);
            q.maxLife = rng_.range(0.55f, 1.45f);
            q.drag = 2.8f; q.gravity = -1.1f;
            q.c0 = rgba(1.0f, 0.82f, 0.45f, 1.0f);
            q.c1 = rgba(0.75f, 0.16f, 0.02f, 0.0f);
            q.type = PType::Fire; q.additive = 0;
            q.rot = rng_.range(0, 6.28f); q.spin = rng_.range(-2.2f, 2.2f);
        }
        // 3. Multi-scale towering billowing dark-charcoal & warm-gray volumetric smoke plume
        int nSmoke = vol ? 0 : scaleCount(std::min(240, (int)(65 + r * 32)), fxSmoke_);
        for (int i = 0; i < nSmoke; ++i) {
            Particle& q = add();
            Vec3 d = rng_.unitSphere();
            d.y = std::fabs(d.y) * 1.15f + 0.15f;
            int layer = (i < nSmoke / 3) ? 0 : ((i < (nSmoke * 3) / 4) ? 1 : 2);
            q.p = p + d * (r * (layer == 0 ? 0.35f : (layer == 1 ? 0.68f : 0.95f)));
            q.v = d * (r * rng_.range(0.7f, 2.5f)) + Vec3(0, r * rng_.range(layer == 2 ? 1.0f : 1.6f, 3.2f), 0);
            q.size = r * (layer == 0 ? rng_.range(0.32f, 0.58f) : (layer == 1 ? rng_.range(0.48f, 0.85f) : rng_.range(0.75f, 1.25f)));
            q.grow = r * (layer == 2 ? rng_.range(0.22f, 0.36f) : rng_.range(0.12f, 0.24f));
            q.maxLife = rng_.range(layer == 2 ? 4.5f : 6.0f, layer == 2 ? 8.5f : 12.0f);
            q.drag = layer == 2 ? 2.1f : 1.65f; q.gravity = -0.22f;
            float tone = layer == 0 ? rng_.range(0.18f, 0.28f) : (layer == 1 ? rng_.range(0.26f, 0.36f) : rng_.range(0.32f, 0.44f));
            float al = layer == 0 ? 0.92f : (layer == 1 ? 0.78f : 0.55f);
            q.c0 = rgba(tone, tone * 0.98f, tone * 0.96f, al);
            q.c1 = rgba(tone * 1.25f, tone * 1.24f, tone * 1.22f, 0.0f);
            q.type = PType::Smoke; q.additive = 0;
            q.rot = rng_.range(0, 6.28f); q.spin = rng_.range(-0.22f, 0.22f);
        }
        // 4. Rolling ground-hugging concrete/sand shockwave dust ring
        int nDust = 0; // Suppress beige 6-Way dust billboards over volumetric smoke
        for (int i = 0; i < nDust; ++i) {
            float a = (6.283185f * i) / nDust + rng_.range(-0.12f, 0.12f);
            Particle& q = add();
            Vec3 rd(std::cos(a), 0.10f, std::sin(a));
            bool veil = (i % 3 == 0);
            q.p = p + rd * (r * 0.55f) + Vec3(0, r * 0.32f, 0);
            q.v = rd * (r * rng_.range(3.2f, 7.2f)) + Vec3(0, rng_.range(0.5f, 1.8f), 0);
            q.size = r * (veil ? rng_.range(0.55f, 0.90f) : rng_.range(0.30f, 0.58f));
            q.grow = r * (veil ? 0.32f : 0.20f);
            q.maxLife = rng_.range(3.2f, 6.5f);
            q.drag = 2.4f; q.gravity = 0.04f;
            q.c0 = rgba(0.56f, 0.51f, 0.44f, veil ? 0.24f : 0.48f);
            q.c1 = rgba(0.74f, 0.70f, 0.65f, 0.0f);
            q.type = PType::Dust; q.additive = 0;
            q.rot = rng_.range(0, 6.28f); q.spin = rng_.range(-0.26f, 0.26f);
        }
        // 5. Glowing hot embers & sparks
        sparks(p, Vec3(0, 1, 0), std::min(75, (int)(18 + r * 9)), 14.0f + r * 2.5f);
        if (fxLights_ > 0) {
            float lscale = fxLights_ == 1 ? 0.65f : (fxLights_ >= 3 ? 1.25f : 1.0f);
            light(p + Vec3(0, r * 0.45f, 0),
                  Vec3(1.0f, 0.56f, 0.16f) * (std::min(38.0f, 8.0f + r * 2.8f) * lscale),
                  std::min(85.0f, r * 5.2f), std::min(1.8f, 0.45f + r * 0.06f));
        }
        return;
    }
    // fireball
    int n = scaleCount((int)(14 + r * 10), fxFire_);
    for (int i = 0; i < n; ++i) {
        Particle& q = add();
        Vec3 d = rng_.unitSphere();
        q.p = p + d * (r * 0.3f * rng_.f01());
        q.v = d * (r * rng_.range(2.0f, 5.0f)) + Vec3(0, r * 1.5f, 0);
        q.size = r * rng_.range(0.5f, 0.9f);
        q.grow = r * 1.2f;
        q.maxLife = rng_.range(0.35f, 0.8f);
        q.drag = 3.5f;
        q.gravity = -0.6f;
        q.c0 = rgba(1.0f, 0.75f, 0.35f, 1.0f);
        q.c1 = rgba(0.9f, 0.25f, 0.05f, 0.0f);
        q.type = PType::Fire;
        q.additive = 1;
        q.rot = rng_.range(0, 6.28f);
        q.spin = rng_.range(-2, 2);
    }
    // thick smoke
    n = vol ? 0 : scaleCount((int)(10 + r * 8), fxSmoke_);
    for (int i = 0; i < n; ++i) {
        Particle& q = add();
        Vec3 d = rng_.unitSphere();
        d.y = std::fabs(d.y);
        q.p = p + d * (r * 0.5f);
        q.v = d * (r * rng_.range(1.0f, 3.0f)) + Vec3(0, r * 0.8f, 0);
        q.size = r * rng_.range(0.7f, 1.2f);
        q.grow = r * 0.5f;
        q.maxLife = rng_.range(4.0f, 9.0f);
        q.drag = 1.2f;
        q.gravity = -0.12f;
        float g = rng_.range(0.12f, 0.25f);
        q.c0 = rgba(g, g * 0.95f, g * 0.9f, 0.85f);
        q.c1 = rgba(g * 1.6f, g * 1.6f, g * 1.6f, 0.0f);
        q.type = PType::Smoke;
        q.rot = rng_.range(0, 6.28f);
        q.spin = rng_.range(-0.4f, 0.4f);
    }
    sparks(p, Vec3(0, 1, 0), (int)(20 + r * 12), 14.0f + r * 4.0f);
    // shockwave ring and flash
    if (fxDust_ > 0) {
        Particle& s = add();
        s.p = p;
        s.size = r * 0.5f;
        s.grow = r * 18.0f;
        s.maxLife = 0.35f;
        s.drag = 0;
        s.c0 = rgba(1, 1, 1, 0.55f);
        s.c1 = rgba(1, 1, 1, 0);
        s.type = PType::Shock;
    }
    if (fxFire_ > 0) {
        Particle& f = add();
        f.p = p;
        f.size = r * 3.0f;
        f.maxLife = 0.12f;
        f.c0 = rgba(1, 0.9f, 0.7f, 1);
        f.c1 = rgba(1, 0.6f, 0.3f, 0);
        f.type = PType::Flash;
        f.additive = 1;
    }
    light(p + Vec3(0, r * 0.5f, 0), Vec3(18, 11, 5) * (r * 0.6f), r * 9.0f, 0.45f);
}

void Particles::dust(const Vec3& p, float size, uint32_t c, int count) {
    int n = scaleCount(count, fxDust_);
    if (n <= 0) return;
    for (int i = 0; i < n; ++i) {
        Particle& q = add();
        Vec3 d = rng_.unitSphere();
        bool veil = (i % 3 == 0);
        q.p = p + d * (size * 0.3f) + Vec3(0, std::min(size * 0.25f, 0.8f), 0);
        q.v = d * rng_.range(0.5f, 2.5f) + Vec3(0, rng_.range(0.3f, 1.5f), 0);
        q.size = std::min(size * (veil ? rng_.range(0.55f, 0.95f) : rng_.range(0.35f, 0.68f)), 4.6f);
        q.grow = std::min(size * (veil ? 0.30f : 0.20f), 1.20f);
        q.maxLife = rng_.range(2.4f, 5.2f);
        q.drag = 1.85f;
        q.gravity = -0.02f;
        q.c0 = (c & 0x00FFFFFF) | ((uint32_t)((veil ? 0.22f : 0.44f) * 255) << 24);
        q.c1 = (c & 0x00FFFFFF);
        q.type = PType::Dust;
        q.rot = rng_.range(0, 6.28f);
        q.spin = rng_.range(-0.20f, 0.20f);
    }
}

void Particles::sparks(const Vec3& p, const Vec3& n, int count, float speed) {
    int cnt = scaleCount(count, fxSparks_);
    if (cnt <= 0) return;
    for (int i = 0; i < cnt; ++i) {
        Particle& q = add();
        Vec3 d = normalize(rng_.unitSphere() + n * 0.8f);
        q.p = p;
        q.v = d * (speed * rng_.range(0.3f, 1.0f));
        q.size = rng_.range(0.03f, 0.07f);
        q.maxLife = rng_.range(0.3f, 1.1f);
        q.drag = 0.6f;
        q.gravity = 1.0f;
        q.c0 = rgba(1.0f, 0.85f, 0.4f, 1);
        q.c1 = rgba(1.0f, 0.3f, 0.05f, 0);
        q.type = PType::Spark;
        q.additive = 1;
    }
}

// The event profiles. Amounts are volume units (density x m^3; 0.5 reads as thick dust) per cubic metre of material broken,
// or per tonne that came down for a collapse. Concrete and stone are pulverised most, brick less (and its dust is red-brown),
// glass makes little dust but a burst of glints, wood and metal hardly any; a storey crushed under a falling mass squeezes its
// air out along the floor (the ring). Fire and burning wood are continuous emitters (Particles::fire / burnSmoke) with hot,
// sooty gas; the explosion is VolumeSmoke::emitBlast (gas expansion + dust). They are listed so the table is complete.
const Particles::DustProfile& Particles::dustProfile(DustEvent e) {
    static const DustProfile k[(int)DustEvent::Count] = {
        {"explosion", (int)SmokeKind::Explosion, 0.0f, 0.0f, 0.0f, 0, 1},                 // VolumeSmoke::emitBlast (by blast energy)
        {"concrete impact", (int)SmokeKind::ConcreteDust, 3.0f, 0.8f, 0.0f, 0, 1},
        {"concrete collapse", (int)SmokeKind::ConcreteDust, 1.6f, 1.5f, 3.5f, 6, 0},      // per tonne
        {"brick destruction", (int)SmokeKind::BrickDust, 2.0f, 0.7f, 0.0f, 0, 1},
        {"wood burning", (int)SmokeKind::WoodSmoke, 0.0f, 0.6f, 0.0f, 0, 0},             // continuous, from burning voxels
        {"fire", (int)SmokeKind::FireSmoke, 0.0f, 0.6f, 0.0f, 0, 0},                      // continuous, room and debris fires
        {"glass fragmentation", (int)SmokeKind::GlassDust, 1.0f, 0.5f, 0.0f, 0, 2},
        {"fine debris", (int)SmokeKind::GlassDust, 2.4f, 0.4f, 0.0f, 0, 1},              // plaster, tiles: chalky fine powder that hangs
        {"heavy dust", (int)SmokeKind::ConcreteDust, 3.0f, 0.5f, 6.0f, 4, 1},            // a storey crushed: dust squeezed out along the floor
    };
    return k[std::min((int)e, (int)DustEvent::Count - 1)];
}

void Particles::dustEvent(DustEvent e, const Vec3& p, float units, uint32_t c) {
    const DustProfile& pr = dustProfile(e);
    if (units <= 0.0f || pr.perUnit <= 0.0f) return;
    const float total = std::min(6000.0f, pr.perUnit * units) * (fxDust_ >= 2 ? 1.0f : 0.6f);
    if (total < 0.02f) return;
    const SmokeKind kind = (SmokeKind)pr.kind;
    if (pr.ring > 0 && total > 4.0f) {
        const float each = total / (float)(pr.ring + 1);
        const float er = std::clamp(std::cbrt(3.0f * each / (4.0f * 3.14159265f * 0.5f)), 0.6f, 9.0f);
        for (int i = 0; i < pr.ring; ++i) {
            const float a = 6.2831853f * (float)i / (float)pr.ring + rng_.range(-0.4f, 0.4f);
            const Vec3 dir(std::cos(a), 0.0f, std::sin(a));
            volume_->emit(kind, p + dir * er, each, er, dir * pr.spread + Vec3(0, 0.5f, 0), 0.0f);
        }
        volume_->emit(kind, p, each, er, Vec3(0, pr.rise, 0), 0.0f);
    } else {
        const float r = std::clamp(std::cbrt(3.0f * total / (4.0f * 3.14159265f * 0.5f)), 0.4f, 6.0f);
        volume_->emit(kind, p, total, r, Vec3(0, pr.rise, 0), 0.0f);
    }
    const float m3 = units;
    if (pr.chips == 2) glass(p, std::clamp((int)(m3 * 40.0f), 4, 30));
    else if (pr.chips == 1) dust(p, std::clamp(0.4f + std::cbrt(m3) * 0.6f, 0.4f, 3.0f), c, std::clamp((int)(2 + m3 * 3.0f), 2, 14));
}

void Particles::materialDust(const Vec3& p, int soundClass, float crushedM3, bool heavy, uint32_t c) {
    if (crushedM3 <= 0.0f) return;
    if (!volumeSmokeOn() || fxDust_ <= 0) {
        // classic (billboard) effects: glass still bursts into glints (they follow the sparks setting, not the dust one)
        if (soundClass == 2) glass(p, std::clamp((int)(crushedM3 * 40.0f), 4, 30));
        if (fxDust_ > 0) dust(p, std::clamp(0.6f + std::cbrt(crushedM3) * 1.2f, 0.6f, 6.0f), c, std::clamp((int)((soundClass == 2 ? 2 : 4) + crushedM3 * 6.0f), 2, 40));
        return;
    }
    switch (soundClass) {
        case 0: dustEvent(heavy ? DustEvent::HeavyDust : DustEvent::ConcreteImpact, p, crushedM3, c); break;   // concrete, stone
        case 1: dustEvent(DustEvent::BrickDestruction, p, crushedM3, c); break;                                  // brick
        case 2: dustEvent(DustEvent::GlassFragmentation, p, crushedM3, c); break;                                // glass
        case 3: dustEvent(DustEvent::FineDebris, p, crushedM3 * 0.1f, c); break;                                 // metal: hardly any dust
        case 4: dustEvent(DustEvent::FineDebris, p, crushedM3 * 0.25f, c); break;                                // wood: splinters, a little dust
        default: dustEvent(DustEvent::FineDebris, p, crushedM3, c); break;                                       // plaster, tiles
    }
}

void Particles::glass(const Vec3& p, int count) {
    int cnt = scaleCount(count, fxSparks_);
    if (cnt <= 0) return;
    for (int i = 0; i < cnt; ++i) {
        Particle& q = add();
        q.p = p + rng_.unitSphere() * 0.3f;
        q.v = rng_.unitSphere() * rng_.range(1.0f, 6.0f) + Vec3(0, 1.5f, 0);
        q.size = rng_.range(0.03f, 0.08f);
        q.maxLife = rng_.range(0.8f, 1.8f);
        q.drag = 0.2f;
        q.gravity = 1.0f;
        q.c0 = rgba(0.8f, 0.92f, 1.0f, 0.9f);
        q.c1 = rgba(0.8f, 0.92f, 1.0f, 0.0f);
        q.type = PType::Spark;
        q.additive = 1;
    }
}

void Particles::flame(const Vec3& p, const Vec3& dir, float size) {
    if (fxFire_ > 0 && (fxFire_ >= 2 || rng_.f01() < 0.45f)) {
        Particle& q = add();
        q.p = p + rng_.unitSphere() * 0.08f;
        q.v = dir * 0.4f + Vec3(0, rng_.range(1.2f, 2.4f), 0);
        q.size = size * rng_.range(0.4f, 0.7f);
        q.grow = -size * 0.4f;
        q.maxLife = rng_.range(0.4f, 0.8f);
        q.drag = 1.0f;
        q.gravity = -0.3f;
        q.c0 = rgba(1.0f, 0.7f, 0.25f, 1.0f);
        q.c1 = rgba(0.8f, 0.15f, 0.02f, 0.0f);
        q.type = PType::Fire;
        q.additive = 1;
        q.rot = rng_.range(0, 6.28f);
    }
    if (fxSmoke_ > 0 && rng_.f01() < scaleChance(0.75f, fxSmoke_)) smokePuff(p + Vec3(0, size * 0.85f, 0), size * 1.15f, 0.85f);
    if (fxSparks_ > 0 && rng_.f01() < scaleChance(0.2f, fxSparks_)) {
        Particle& e = add();
        e.p = p;
        e.v = Vec3(rng_.range(-0.5f, 0.5f), rng_.range(1.5f, 3.5f), rng_.range(-0.5f, 0.5f));
        e.size = 0.03f;
        e.maxLife = rng_.range(1.0f, 2.5f);
        e.drag = 0.8f;
        e.gravity = -0.1f;
        e.c0 = rgba(1, 0.6f, 0.2f, 1);
        e.c1 = rgba(1, 0.2f, 0.0f, 0);
        e.type = PType::Ember;
        e.additive = 1;
    }
    if (fxLights_ > 0 && rng_.f01() < scaleChance(0.05f, fxLights_))
        light(p + Vec3(0, 0.5f, 0), Vec3(1.35f, 0.48f, 0.08f), 3.6f, 0.25f);
}


void Particles::extinguisherSpray(const Vec3& origin, const Vec3& dirIn, float rangeM, float dt) {
    if (fxSmoke_ <= 0 && fxDust_ <= 0) return;
    Vec3 dir = normalize(dirIn);
    int n = std::clamp((int)std::lround(dt * 180.0f), 2, 12);
    for (int i = 0; i < n; ++i) {
        Particle& q = add();
        Vec3 jitter = rng_.unitSphere() * 0.14f;
        Vec3 vdir = normalize(dir + jitter);
        float speed = rng_.range(13.0f, 20.0f);
        q.p = origin + dir * rng_.range(0.2f, 0.7f);
        q.v = vdir * speed;
        q.size = rng_.range(0.20f, 0.36f);
        q.grow = rng_.range(1.1f, 1.9f);
        q.maxLife = std::min(0.65f, rangeM / speed + rng_.range(0.05f, 0.22f));
        q.drag = 2.6f;
        q.gravity = -0.35f; // slight downward settle as CO2 cools
        q.c0 = rgba(0.92f, 0.96f, 1.0f, 0.68f);
        q.c1 = rgba(0.82f, 0.88f, 0.94f, 0.0f);
        q.type = PType::Splash;
        q.additive = 0;
        q.rot = rng_.range(0, 6.28f);
        q.spin = rng_.range(-2.0f, 2.0f);
    }
}

void Particles::smokePuff(const Vec3& p, float size, float dark) {
    if (fxSmoke_ <= 0) return;
    if (volumeSmokeOn()) {
        // one puff of a fire: a little hot smoke that rises with the flow (the dark, sooty kind when the fuel is dirty)
        volume_->emit(dark > 0.6f ? SmokeKind::FireSmoke : SmokeKind::WoodSmoke, p, 0.16f * size, 0.5f * size, Vec3(0, 0.6f, 0), 1.0f);
        return;
    }
    int cnt = scaleCount(4, fxSmoke_);
    for (int i = 0; i < cnt; ++i) {
        Particle& q = addSmoke();
        q.p = p + rng_.unitSphere() * (size * 0.28f);
        q.v = Vec3(rng_.range(-0.35f, 0.35f), rng_.range(2.6f, 4.2f), rng_.range(-0.35f, 0.35f));
        q.size = size * rng_.range(0.55f, 0.88f);
        q.grow = size * rng_.range(0.24f, 0.42f);
        q.maxLife = rng_.range(7.8f, 12.6f);
        q.drag = 0.55f;
        q.gravity = 0.0f;
        q.temp = rng_.range(0.75f, 1.25f);
        q.soot = std::clamp(dark, 0.25f, 1.0f);
        q.rPhys = 0.28f;
        // Cohesive dark-medium charcoal gray in sRGB (pow 2.2 in shader -> true dark-medium gray)
        float g0 = std::clamp(0.46f * (1.0f - dark * 0.38f) + rng_.range(-0.04f, 0.04f), 0.26f, 0.46f);
        float g1 = std::clamp(g0 * 1.18f, 0.34f, 0.54f);
        float al = rng_.range(0.52f, 0.70f);
        q.c0 = rgba(g0, g0 * 0.99f, g0 * 0.97f, al);
        q.c1 = rgba(g1, g1 * 0.99f, g1 * 0.98f, 0.0f);
        q.type = PType::Smoke;
        q.rot = rng_.range(0, 6.28f);
        q.spin = rng_.range(-0.55f, 0.55f);
    }
}

void Particles::smokeRoomPuff(const Vec3& p, float size, float dark) {
    if (fxSmoke_ <= 0) return;
    if (volumeSmokeOn()) {
        volume_->emit(dark > 0.5f ? SmokeKind::FireSmoke : SmokeKind::WoodSmoke, p, 0.9f * size, 0.9f * size, Vec3(), 0.8f);
        return;
    }
    int cnt = scaleCount(36, fxSmoke_);
    for (int i = 0; i < cnt; ++i) {
        Particle& q = addSmoke();
        q.temp = rng_.range(0.65f, 1.10f); q.soot = std::clamp(dark + 0.30f, 0.55f, 0.95f); q.rPhys = 0.24f;
        q.p = p + rng_.unitSphere() * (size * 0.85f);
        q.v = rng_.unitSphere() * 0.85f + Vec3(0, rng_.range(0.35f, 1.10f), 0);
        q.maxLife = rng_.range(11.0f, 16.0f);
        q.drag = 0.65f;
        q.gravity = -0.05f;
        q.size = size * rng_.range(0.38f, 0.58f);
        q.grow = size * rng_.range(0.16f, 0.28f);
        float g0 = std::clamp(0.38f * (1.0f - dark * 0.35f) + rng_.range(-0.04f, 0.04f), 0.22f, 0.40f);
        float g1 = std::clamp(g0 * 1.18f, 0.28f, 0.48f);
        q.c0 = rgba(g0, g0 * 0.99f, g0 * 0.97f, rng_.range(0.66f, 0.84f));
        q.c1 = rgba(g1, g1 * 0.99f, g1 * 0.98f, 0.0f);
        q.type = PType::Smoke;
        q.rot = rng_.range(0, 6.28f);
        q.spin = rng_.range(-0.35f, 0.35f);
    }
}

void Particles::applyExtinguisherToParticles(const Vec3& origin, const Vec3& dirIn, float rangeM, float dt) {
    if (dt <= 0.0f) return;
    Vec3 dir = normalize(dirIn);
    for (Particle& q : items_) {
        if (q.type != PType::Smoke) continue;
        Vec3 off = q.p - origin;
        float proj = dot(off, dir);
        if (proj < 0.1f || proj > rangeM + 1.5f) continue;
        float perp2 = length2(off - dir * proj);
        float coneR = 0.65f + 0.18f * proj;
        if (perp2 > coneR * coneR) continue;
        float w = 1.0f - std::sqrt(perp2) / coneR;
        float force = std::max(4.0f, 22.0f * (1.0f - proj / (rangeM + 2.0f)));
        Vec3 radial = (perp2 > 1e-4f) ? normalize(off - dir * proj) : Vec3(0, 1, 0);
        q.v = q.v + (dir * force + radial * (force * 0.35f)) * w * dt * 2.4f;
        q.temp *= std::max(0.0f, 1.0f - 6.0f * w * dt);
        q.life += dt * 3.8f * w; // rapidly cool & dissipate smoke in spray cone
    }
}

void Particles::pushParticlesByBody(const Vec3& wp, const Vec3& vel, float radiusM, float dt) {
    if (dt <= 0.0f || length2(vel) < 0.04f) return;
    float r = std::max(1.8f, radiusM * 1.35f);
    float r2 = r * r;
    float spd = length(vel);
    Vec3 vDir = vel * (1.0f / spd);
    for (Particle& q : items_) {
        if (q.type != PType::Smoke) continue;
        Vec3 off = q.p - wp;
        float d2 = length2(off);
        if (d2 > r2) continue;
        float d = std::sqrt(d2);
        float w = 1.0f - d / r;
        Vec3 pushDir = (d > 0.1f) ? (off * (1.0f / d)) : vDir;
        Vec3 target = vel * 1.15f + pushDir * (spd * 0.65f) + Vec3(0, spd * 0.25f, 0);
        q.v = q.v + (target - q.v) * std::min(1.0f, 9.0f * w * dt);
    }
}

void Particles::splash(const Vec3& p, float size) {
    int n = (int)(12 + size * 12);
    for (int i = 0; i < n; ++i) {
        Particle& q = add();
        Vec3 d = rng_.unitSphere();
        d.y = std::fabs(d.y) * 2.5f;
        q.p = p;
        q.v = normalize(d) * rng_.range(2.0f, 7.0f) * std::sqrt(size);
        q.size = rng_.range(0.15f, 0.4f) * std::sqrt(size);
        q.grow = 0.6f;
        q.maxLife = rng_.range(0.6f, 1.4f);
        q.drag = 0.4f;
        q.gravity = 1.0f;
        q.c0 = rgba(0.85f, 0.95f, 1.0f, 0.8f);
        q.c1 = rgba(0.85f, 0.95f, 1.0f, 0.0f);
        q.type = PType::Splash;
    }
}

void Particles::waveSpray(const Vec3& p, const Vec3& flowDir, float strength) {
    float s = std::clamp(strength, 0.3f, 3.0f);
    Vec3 back = flowDir * -1.0f;
    int n = (int)(18 + 26 * s);
    for (int i = 0; i < n; ++i) {   // the sheet: thrown up the wall and back against the flow
        Particle& q = add();
        Vec3 d = rng_.unitSphere();
        d = normalize(Vec3(d.x * 0.6f + back.x * 0.5f, std::fabs(d.y) * 2.2f + 1.2f, d.z * 0.6f + back.z * 0.5f));
        q.p = p + Vec3(rng_.range(-1.0f, 1.0f), rng_.range(0.0f, 0.6f), rng_.range(-1.0f, 1.0f)) * s;
        q.v = d * rng_.range(3.0f, 9.0f) * std::sqrt(s);
        q.size = rng_.range(0.18f, 0.5f) * std::sqrt(s);
        q.grow = 0.9f;
        q.maxLife = rng_.range(0.8f, 1.8f);
        q.drag = 0.35f;
        q.gravity = 1.0f;
        q.c0 = rgba(0.92f, 0.97f, 1.0f, 0.85f);
        q.c1 = rgba(0.92f, 0.97f, 1.0f, 0.0f);
        q.type = PType::Splash;
    }
    int m = (int)(4 + 6 * s);
    for (int i = 0; i < m; ++i) {   // mist hanging over the impact
        Particle& q = add();
        q.p = p + Vec3(rng_.range(-1.5f, 1.5f), rng_.range(0.5f, 2.0f), rng_.range(-1.5f, 1.5f)) * s;
        q.v = Vec3(back.x, 0.6f, back.z) * rng_.range(0.5f, 1.5f);
        q.size = rng_.range(1.2f, 2.4f) * s;
        q.grow = 1.4f;
        q.maxLife = rng_.range(2.0f, 3.5f);
        q.drag = 1.2f;
        q.gravity = -0.02f;
        q.c0 = rgba(0.88f, 0.92f, 0.96f, 0.32f);
        q.c1 = rgba(0.88f, 0.92f, 0.96f, 0.0f);
        q.type = PType::Smoke;
        q.rot = rng_.range(0, 6.28f);
    }
}

void Particles::waterStream(const Vec3& top, const Vec3& land, float flow) {
    float f = std::clamp(flow, 0.1f, 4.0f);
    float drop = std::max(0.5f, top.y - land.y);
    int n = (int)(2 + 3 * f);
    for (int i = 0; i < n; ++i) {   // drops leaving the edge (they fall with gravity to the landing)
        Particle& q = add();
        q.p = top + Vec3(rng_.range(-0.25f, 0.25f), 0, rng_.range(-0.25f, 0.25f));
        q.v = Vec3(rng_.range(-0.3f, 0.3f), rng_.range(-0.5f, 0.0f), rng_.range(-0.3f, 0.3f));
        q.size = rng_.range(0.08f, 0.2f);
        q.grow = 0.05f;
        q.maxLife = std::sqrt(2.0f * drop / 9.81f) + 0.05f;
        q.drag = 0.05f;
        q.gravity = 1.0f;
        q.c0 = rgba(0.85f, 0.93f, 1.0f, 0.75f);
        q.c1 = rgba(0.85f, 0.93f, 1.0f, 0.5f);
        q.type = PType::Splash;
    }
    if (rng_.f01() < 0.5f + 0.15f * f) splash(land + Vec3(0, 0.05f, 0), 0.25f + 0.12f * f * std::min(1.0f, drop / 4.0f));
}

void Particles::muzzle(const Vec3& p, const Vec3& dir) {
    if (fxFire_ > 0) {
        Particle& q = add();
        q.p = p + dir * 0.1f;
        q.size = 0.35f;
        q.maxLife = 0.05f;
        q.c0 = rgba(1, 0.85f, 0.5f, 1);
        q.c1 = rgba(1, 0.5f, 0.2f, 0);
        q.type = PType::Flash;
        q.additive = 1;
        q.rot = rng_.range(0, 6.28f);
    }
    light(p, Vec3(4, 2.6f, 1.2f), 5.0f, 0.06f);
    smokePuff(p + dir * 0.3f, 0.12f, 0.2f);
}

void Particles::tracer(const Vec3& a, const Vec3& b) {
    Particle& q = add();
    Vec3 d = b - a;
    float len = length(d);
    if (len < 1e-3f) return;
    q.p = b;
    q.v = d / len * std::max(len, 12.0f) * 16.666f;
    q.size = 0.045f;
    q.maxLife = 0.045f;
    q.drag = 0;
    q.c0 = rgba(1.0f, 0.78f, 0.30f, 1.0f);
    q.c1 = rgba(1.0f, 0.50f, 0.12f, 0.0f);
    q.type = PType::Tracer;
    q.additive = 1;
}

void Particles::aircraftTracer(const Vec3& head, const Vec3& vel, float lengthM, bool cannon) {
    float sp = length(vel);
    if (sp < 1.0f) return;
    Vec3 dir = vel / sp;
    Particle& q = add();
    q.p = head;
    // Encode exact physical streak vector into q.v (buildInstances scales Tracer by 0.06f)
    q.v = dir * (std::clamp(lengthM, 6.0f, 52.0f) / 0.06f);
    q.size = cannon ? 0.135f : 0.085f;
    // Short single-frame persistence with zero double-motion ghosting (bullet updates each tick)
    q.maxLife = 0.028f;
    q.drag = 0.0f;
    q.gravity = 0.0f;
    q.c0 = cannon ? rgba(1.0f, 0.68f, 0.18f, 1.0f) : rgba(1.0f, 0.80f, 0.32f, 1.0f);
    q.c1 = cannon ? rgba(1.0f, 0.38f, 0.06f, 0.15f) : rgba(1.0f, 0.52f, 0.14f, 0.10f);
    q.type = PType::Tracer;
    q.additive = 1;
}

void Particles::vaporCone(const Vec3& pos, const Vec3& vel, const Vec3& fwd, const Vec3& right, const Vec3& up, float radius, float intensity) {
    // Mach 1.0 Prandtl-Glauert shock condensation cone using real 4K studio volumetric cloud flipbooks
    // Matches jet velocity (vel * 0.88) so the dense white shock cone hugs the fuselage cleanly!
    if (fxSmoke_ <= 0 || intensity < 0.05f) return;
    const int n = 14;
    for (int i = 0; i < n; ++i) {
        float a = ((float)i / (float)n) * 6.283185f + rng_.range(-0.14f, 0.14f);
        Vec3 radial = right * std::cos(a) + up * std::sin(a);
        float ring = rng_.range(0.55f, 1.02f);
        Particle& q = add();
        q.p = pos + radial * (radius * ring) - fwd * (ring * 2.4f + rng_.range(-0.3f, 0.5f));
        q.v = vel * 0.88f + radial * rng_.range(4.0f, 9.0f) - fwd * rng_.range(8.0f, 16.0f);
        q.size = radius * rng_.range(0.52f, 0.82f);
        q.grow = 9.0f;
        q.maxLife = rng_.range(0.065f, 0.115f);
        q.drag = 1.5f;
        q.gravity = 0.0f;
        q.type = PType::Splash;
        q.additive = 0;
        float al = std::clamp(0.90f * intensity, 0.20f, 0.96f);
        q.c0 = rgba(0.98f, 0.99f, 1.00f, al);
        q.c1 = rgba(0.93f, 0.96f, 1.00f, 0.0f);
        q.rot = rng_.range(0.0f, 6.28f);
        q.spin = rng_.range(-2.2f, 2.2f);
    }
}

void Particles::wingCloud(const Vec3& pos, const Vec3& vel, const Vec3& right, const Vec3& up, const Vec3& fwd, float halfSpan, float strength) {
    // War Thunder style over-wing & LEX high-G condensation vapor cloud (moves with the jet so it wraps the wings!)
    if (fxSmoke_ <= 0 || strength < 0.05f) return;
    const int perSide = (strength > 0.55f) ? 4 : 3;
    for (int side = -1; side <= 1; side += 2) {
        for (int i = 0; i < perSide; ++i) {
            float spanT = rng_.range(0.22f, 0.88f);
            float xOff = (float)side * (0.9f + spanT * (halfSpan - 1.1f));
            float zOff = 1.15f - spanT * 2.55f + rng_.range(-0.55f, 0.45f);
            float yOff = 0.28f + rng_.range(0.0f, 0.42f) * strength;
            Particle& q = add();
            q.p = pos + right * xOff + up * yOff + fwd * zOff;
            // Inherit 90% of jet velocity so the condensation sheet hugs & streams cleanly over the upper wing!
            q.v = vel * 0.90f - fwd * rng_.range(4.0f, 12.0f) + up * rng_.range(0.8f, 2.8f) + right * ((float)side * rng_.range(0.5f, 2.2f));
            q.size = (1.35f + 1.45f * strength) * (1.15f - 0.35f * spanT);
            q.grow = 6.5f;
            q.maxLife = rng_.range(0.065f, 0.125f);
            q.drag = 1.8f;
            q.gravity = 0.0f;
            q.type = PType::Splash;
            q.additive = 0;
            float al = std::clamp(0.86f * strength, 0.24f, 0.94f);
            q.c0 = rgba(0.97f, 0.99f, 1.00f, al);
            q.c1 = rgba(0.92f, 0.96f, 1.00f, 0.0f);
            q.rot = rng_.range(0.0f, 6.28f);
            q.spin = rng_.range(-2.5f, 2.5f);
        }
    }
}

void Particles::wingtipVapor(const Vec3& pos, const Vec3& vel, float strength) {
    // High-G / LEX volumetric condensation ribbon using real 4K studio smoke flipbooks
    if (fxSmoke_ <= 0 || strength < 0.05f) return;
    Particle& q = add();
    q.p = pos + rng_.unitSphere() * 0.06f;
    q.v = vel * 0.22f + rng_.unitSphere() * 0.5f;
    q.size = 0.46f + 0.48f * strength;
    q.grow = 1.85f;
    q.maxLife = rng_.range(0.32f, 0.55f);
    q.drag = 2.4f;
    q.gravity = 0.0f;
    q.type = PType::Splash;
    q.additive = 0;
    float al = std::clamp(0.78f * strength, 0.18f, 0.88f);
    q.c0 = rgba(0.96f, 0.98f, 1.00f, al);
    q.c1 = rgba(0.91f, 0.95f, 1.00f, 0.0f);
    q.rot = rng_.range(0.0f, 6.28f);
    q.spin = rng_.range(-1.8f, 1.8f);
}

void Particles::flareTrail(const Vec3& pos, const Vec3& vel) {
    // Incandescent countermeasure flare core (real Houdini Flame02) + volumetric white smoke + dynamic RT light!
    if (fxFire_ > 0) {
        Particle& f = add();
        f.p = pos;
        f.v = vel * 0.15f + rng_.unitSphere() * 1.2f;
        f.size = 0.95f;
        f.grow = 0.8f;
        f.maxLife = 0.08f;
        f.drag = 2.5f;
        f.gravity = 0.0f;
        f.type = PType::Fire;
        f.additive = 1;
        f.c0 = rgba(1.0f, 0.96f, 0.78f, 1.0f);
        f.c1 = rgba(1.0f, 0.58f, 0.14f, 0.0f);
        f.rot = rng_.range(0.0f, 6.28f);
    }
    if (fxSmoke_ > 0) {
        Particle& s = add();
        s.p = pos;
        s.v = vel * 0.08f + rng_.unitSphere() * 1.4f;
        s.size = 0.65f;
        s.grow = 2.2f;
        s.maxLife = rng_.range(1.2f, 2.2f);
        s.drag = 2.2f;
        s.gravity = -0.04f;
        s.type = PType::Smoke;
        s.additive = 0;
        s.c0 = rgba(0.94f, 0.93f, 0.90f, 0.68f);
        s.c1 = rgba(0.88f, 0.88f, 0.86f, 0.0f);
        s.rot = rng_.range(0.0f, 6.28f);
        s.spin = rng_.range(-1.5f, 1.5f);
    }
    light(pos, Vec3(4.8f, 3.5f, 1.6f), 28.0f, 0.07f);
}

void Particles::rocketTrail(const Vec3& p, const Vec3& v) {
    if (fxSmoke_ > 0) {
        Particle& q = add();
        q.p = p - normalize(v) * 0.3f;
        q.v = rng_.unitSphere() * 0.4f;
        q.size = 0.35f;
        q.grow = 1.2f;
        q.maxLife = rng_.range(1.5f, 3.0f);
        q.drag = 1.0f;
        q.gravity = -0.05f;
        q.c0 = rgba(0.75f, 0.75f, 0.72f, 0.7f);
        q.c1 = rgba(0.85f, 0.85f, 0.85f, 0);
        q.type = PType::Smoke;
        q.rot = rng_.range(0, 6.28f);
    }
    if (fxFire_ > 0) {
        Particle& f = add();
        f.p = p - normalize(v) * 0.35f;
        f.size = 0.3f;
        f.maxLife = 0.06f;
        f.c0 = rgba(1, 0.8f, 0.4f, 1);
        f.c1 = rgba(1, 0.4f, 0.1f, 0);
        f.type = PType::Fire;
        f.additive = 1;
    }
}

void Particles::collapseDust(const Vec3& p, float size, uint32_t c, int count, float massKg, int soundClass) {
    if (volumeSmokeOn() && fxDust_ > 0) {
        // a collapse throws a ring of dust out along the ground and lifts a cloud: six emitters around the footprint and one above it.
        // The amount follows the mass that came down (a fraction of it is pulverised), spread so that the cloud starts about as dense as
        // thick dust (0.5): the radius of each emitter is the one that gives that density.
        const float tonnes = massKg > 0.0f ? massKg * 0.001f : 0.04f * size * size * size;
        const DustProfile& pr = dustProfile(DustEvent::ConcreteCollapse);
        const SmokeKind kind = soundClass == 1 ? SmokeKind::BrickDust : SmokeKind::ConcreteDust;   // a brick building comes down in red-brown dust
        const float total = std::clamp(pr.perUnit * tonnes, 0.3f, 12000.0f) * (fxDust_ >= 2 ? 1.0f : 0.6f);
        const float each = total / 7.0f;
        const float er = std::clamp(std::cbrt(3.0f * each / (4.0f * 3.14159265f * 0.5f)), 0.8f, 14.0f);
        const float ring = std::min(size * 0.45f, 12.0f);
        for (int i = 0; i < 6; ++i) {
            const float a = 6.2831853f * (float)i / 6.0f + rng_.range(-0.2f, 0.2f);
            const Vec3 dir(std::cos(a), 0.0f, std::sin(a));
            volume_->emit(kind, p + dir * ring + Vec3(0, size * 0.1f, 0), each, er, dir * pr.spread, 0.0f);
        }
        volume_->emit(kind, p + Vec3(0, size * 0.25f, 0), each, er, Vec3(0, pr.rise, 0), 0.0f);
        return;
    }
    int n = scaleCount(count >= 0 ? count : std::min(60, (int)(size * 1.5f) + 10), fxDust_);
    if (n <= 0) return;
    for (int i = 0; i < n; ++i) {
        Particle& q = add();
        Vec3 d = rng_.unitSphere();
        d.y = std::fabs(d.y) * 0.4f;
        q.p = p + Vec3(d.x, 0, d.z) * (size * 0.6f);
        q.v = normalize(Vec3(d.x, 0.2f, d.z)) * rng_.range(2.0f, 6.0f);
        q.size = size * 0.25f * rng_.range(0.6f, 1.2f);
        q.grow = size * 0.12f;
        q.maxLife = rng_.range(6.0f, 12.0f);
        q.drag = 0.7f;
        q.gravity = -0.02f;
        q.c0 = (c & 0x00FFFFFF) | ((uint32_t)(0.7f * 255) << 24);
        q.c1 = (c & 0x00FFFFFF);
        q.type = PType::Dust;
        q.rot = rng_.range(0, 6.28f);
        q.spin = rng_.range(-0.2f, 0.2f);
    }
}

void Particles::crater(const Vec3& p, float size) {
    dust(p, size * 0.5f, rgba(0.45f, 0.38f, 0.3f, 1), (int)(8 + size * 4));
}

void Particles::stepPbfSmoke(float dt, const Vec3& wind, const VoxelWorld* voxels, const TerrainSystem* terrain) {
    if (dt <= 0.0f) return;
    std::vector<uint32_t> sidx;
    sidx.reserve(items_.size());
    for (uint32_t i = 0; i < (uint32_t)items_.size(); ++i) {
        if (items_[i].type == PType::Smoke) sidx.push_back(i);
    }
    const size_t N = sidx.size();
    if (N == 0) return;

    auto isSolidPt = [&](const Vec3& pt) -> bool {
        if (terrain && pt.y <= terrain->height(pt.x, pt.z) + 0.08f) return true;
        if (voxels) {
            int vx = (int)std::floor(pt.x / VS);
            int vy = (int)std::floor(pt.y / VS);
            int vz = (int)std::floor(pt.z / VS);
            if (voxels->get(vx, vy, vz) != 0) return true;
        }
        return false;
    };
    auto isSolidSphere = [&](const Vec3& pt, float r) -> bool {
        if (isSolidPt(pt)) return true;
        if (r <= 0.05f) return false;
        static const Vec3 dirs[6] = {
            Vec3(1,0,0), Vec3(-1,0,0), Vec3(0,1,0), Vec3(0,-1,0), Vec3(0,0,1), Vec3(0,0,-1)
        };
        for (const Vec3& d : dirs) {
            if (isSolidPt(pt + d * r)) return true;
        }
        return false;
    };
    auto collidePos = [&](const Vec3& oldP, Vec3& newP, Vec3& vel, float r) {
        if (!voxels && !terrain) return;
        Vec3 cur = oldP;
        Vec3 dx(newP.x - oldP.x, 0, 0);
        if (!isSolidSphere(cur + dx, r)) cur.x += dx.x; else vel.x *= -0.15f;
        Vec3 dy(0, newP.y - oldP.y, 0);
        if (!isSolidSphere(cur + dy, r)) cur.y += dy.y; else vel.y *= -0.10f;
        Vec3 dz(0, 0, newP.z - oldP.z);
        if (!isSolidSphere(cur + dz, r)) cur.z += dz.z; else vel.z *= -0.15f;
        newP = cur;
    };
    auto measureFreeRadius = [&](const Vec3& pt) -> float {
        float minDist = 2.25f;
        static const Vec3 dirs[6] = {
            Vec3(1,0,0), Vec3(-1,0,0), Vec3(0,1,0), Vec3(0,-1,0), Vec3(0,0,1), Vec3(0,0,-1)
        };
        for (const Vec3& d : dirs) {
            for (float s = 0.25f; s <= minDist; s += 0.35f) {
                if (isSolidPt(pt + d * s)) {
                    minDist = std::min(minDist, s);
                    break;
                }
            }
        }
        return minDist;
    };

    const float windLen = length(wind);
    const Vec3 windDir = (windLen > 1e-4f) ? (wind * (1.0f / windLen)) : Vec3(1, 0, 0);
    auto isWindBlocked = [&](const Vec3& pt) -> bool {
        if (!voxels) return false;
        for (float d = 0.45f; d <= 2.2f; d += 0.55f) {
            if (isSolidPt(pt - windDir * d)) return true;
        }
        return false;
    };

    std::vector<Vec3> predP(N);
    std::vector<Vec3> dp(N, Vec3());
    std::vector<float> lambda(N, 0.0f);

    // 1. External forces (thermal buoyancy, sheltered/height-sheared wind, drag) & predict positions
    const float gustX = std::sin(simTime_ * 0.95f) * 0.75f + std::cos(simTime_ * 2.15f) * 0.35f;
    const float gustZ = std::cos(simTime_ * 1.15f) * 0.65f + std::sin(simTime_ * 1.85f) * 0.30f;
    for (size_t k = 0; k < N; ++k) {
        Particle& q = items_[sidx[k]];
        float ageT = std::clamp(q.life / std::max(0.01f, q.maxLife), 0.0f, 1.0f);
        q.temp *= std::exp(-0.20f * dt);
        q.v.y += (q.temp * 3.6f - 0.12f) * dt;

        bool blocked = isWindBlocked(q.p);
        Vec3 effWind = blocked ? Vec3() : (wind * (0.45f + 1.55f * ageT) + Vec3(gustX, 0.0f, gustZ) * (0.4f + 0.8f * ageT));
        q.v = q.v - (q.v - effWind) * std::min(1.0f, q.drag * dt);

        Vec3 cand = q.p + q.v * dt;
        collidePos(q.p, cand, q.v, q.rPhys);
        predP[k] = cand;
    }

    // 2. Spatial Hash Grid (h = 1.15m)
    constexpr float h = 1.15f;
    constexpr float h2 = h * h;
    constexpr float kPi = 3.14159265f;
    const float poly6K = 315.0f / (64.0f * kPi * std::pow(h, 9));
    const float spikyGradK = -45.0f / (kPi * std::pow(h, 6));
    const float rho0 = 4.2f;       // rest density for one-sided gas constraint (our design)
    const float epsRelax = 120.0f;

    auto keyOf = [&](const Vec3& p) -> uint64_t {
        int ix = (int)std::floor(p.x / h) + 4096;
        int iy = (int)std::floor(p.y / h) + 512;
        int iz = (int)std::floor(p.z / h) + 4096;
        return ((uint64_t)(uint32_t)ix << 40) | ((uint64_t)(uint32_t)iy << 24) | (uint64_t)(uint32_t)iz;
    };

    std::unordered_map<uint64_t, std::vector<uint32_t>> bins;
    bins.reserve(N);
    for (uint32_t k = 0; k < (uint32_t)N; ++k) {
        bins[keyOf(predP[k])].push_back(k);
    }

    auto forEachNeighbor = [&](uint32_t k, auto&& fn) {
        const Vec3& pk = predP[k];
        int bx = (int)std::floor(pk.x / h) + 4096;
        int by = (int)std::floor(pk.y / h) + 512;
        int bz = (int)std::floor(pk.z / h) + 4096;
        for (int dz = -1; dz <= 1; ++dz) {
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    uint64_t key = ((uint64_t)(uint32_t)(bx + dx) << 40) | ((uint64_t)(uint32_t)(by + dy) << 24) | (uint64_t)(uint32_t)(bz + dz);
                    auto it = bins.find(key);
                    if (it == bins.end()) continue;
                    const auto& list = it->second;
                    size_t m = std::min<size_t>(list.size(), 24);
                    for (size_t t = 0; t < m; ++t) fn(list[t]);
                }
            }
        }
    };

    // 3. PBF Density Constraint Solver (4 iterations, one-sided C_i = max(0, rho_i/rho_0 - 1))
    for (int iter = 0; iter < 4; ++iter) {
        for (uint32_t k = 0; k < (uint32_t)N; ++k) {
            float rho = 0.0f;
            Vec3 gradSum(0, 0, 0);
            float sumGrad2 = 0.0f;
            forEachNeighbor(k, [&](uint32_t j) {
                Vec3 r = predP[k] - predP[j];
                float r2 = length2(r);
                if (r2 >= h2) return;
                float diff = h2 - r2;
                rho += poly6K * diff * diff * diff;
                if (j != k && r2 > 1e-7f) {
                    float dist = std::sqrt(r2);
                    float hr = h - dist;
                    Vec3 g = r * (spikyGradK * hr * hr / (dist * rho0));
                    gradSum = gradSum + g;
                    sumGrad2 += length2(g);
                }
            });
            sumGrad2 += length2(gradSum);
            float Ci = std::max(0.0f, rho / rho0 - 1.0f); // one-sided gas anti-clumping constraint
            lambda[k] = (Ci > 0.0f) ? (-Ci / (sumGrad2 + epsRelax)) : 0.0f;
        }
        for (uint32_t k = 0; k < (uint32_t)N; ++k) {
            Vec3 corr(0, 0, 0);
            forEachNeighbor(k, [&](uint32_t j) {
                if (j == k) return;
                Vec3 r = predP[k] - predP[j];
                float r2 = length2(r);
                if (r2 >= h2 || r2 <= 1e-7f) return;
                float dist = std::sqrt(r2);
                float hr = h - dist;
                Vec3 g = r * (spikyGradK * hr * hr / dist);
                corr = corr + g * ((lambda[k] + lambda[j]) / rho0);
            });
            float cl = length(corr);
            if (cl > 0.22f) corr = corr * (0.22f / cl);
            dp[k] = corr;
        }
        for (uint32_t k = 0; k < (uint32_t)N; ++k) {
            Particle& q = items_[sidx[k]];
            Vec3 cand = predP[k] + dp[k];
            Vec3 dummyV = q.v;
            collidePos(predP[k], cand, dummyV, q.rPhys);
            predP[k] = cand;
        }
    }

    // 4. Velocity update + XSPH viscosity + PBF Vorticity Confinement + decoupled visual size
    std::vector<Vec3> newV(N);
    for (uint32_t k = 0; k < (uint32_t)N; ++k) {
        Particle& q = items_[sidx[k]];
        Vec3 v = (predP[k] - q.p) * (1.0f / std::max(1e-4f, dt));
        float sp = length(v);
        if (sp > 18.0f) v = v * (18.0f / sp);
        newV[k] = v;
    }

    // XSPH viscosity + Vorticity (curl omega)
    std::vector<Vec3> xsphV(N);
    std::vector<Vec3> omega(N, Vec3());
    std::vector<float> omegaMag(N, 0.0f);
    for (uint32_t k = 0; k < (uint32_t)N; ++k) {
        Vec3 vDiffSum(0, 0, 0);
        Vec3 wCurl(0, 0, 0);
        forEachNeighbor(k, [&](uint32_t j) {
            if (j == k) return;
            Vec3 r = predP[k] - predP[j];
            float r2 = length2(r);
            if (r2 >= h2 || r2 <= 1e-7f) return;
            float diff = h2 - r2;
            float w = poly6K * diff * diff * diff;
            Vec3 vij = newV[j] - newV[k];
            vDiffSum = vDiffSum + vij * (w / rho0);

            float dist = std::sqrt(r2);
            float hr = h - dist;
            Vec3 gradW = r * (spikyGradK * hr * hr / dist);
            wCurl = wCurl + cross(vij, gradW);
        });
        xsphV[k] = newV[k] + vDiffSum * 0.28f;
        omega[k] = wCurl;
        omegaMag[k] = length(wCurl);
    }

    // Apply Vorticity Confinement + commit positions + update decoupled visual size & soot tone
    const float epsVort = 0.42f;
    for (uint32_t k = 0; k < (uint32_t)N; ++k) {
        Vec3 eta(0, 0, 0);
        forEachNeighbor(k, [&](uint32_t j) {
            if (j == k) return;
            Vec3 r = predP[k] - predP[j];
            float r2 = length2(r);
            if (r2 >= h2 || r2 <= 1e-7f) return;
            float dist = std::sqrt(r2);
            float hr = h - dist;
            Vec3 gradW = r * (spikyGradK * hr * hr / dist);
            eta = eta + gradW * (omegaMag[j] - omegaMag[k]);
        });
        float etaLen = length(eta);
        Vec3 vortForce(0, 0, 0);
        if (etaLen > 1e-4f) {
            Vec3 nVec = eta * (1.0f / etaLen);
            vortForce = cross(nVec, omega[k]) * epsVort;
            float vfLen = length(vortForce);
            if (vfLen > 4.5f) vortForce = vortForce * (4.5f / vfLen);
        }
        Particle& q = items_[sidx[k]];
        q.v = xsphV[k] + vortForce * dt;
        q.p = predP[k];

        // Decoupled visual size: shrink near walls/inside rooms, expand freely in open air
        float nextSz = std::max(0.01f, q.size + q.grow * dt);
        if (voxels || terrain) {
            float freeR = measureFreeRadius(q.p);
            float maxAllowed = std::max(0.22f, freeR * 0.72f);
            if (nextSz > maxAllowed) {
                nextSz = q.size + (maxAllowed - q.size) * std::min(1.0f, 8.0f * dt);
            }
        }
        q.size = nextSz;
        q.rot += q.spin * dt;

        // Phase A dark-medium charcoal gray color evolution (darker near hot soot base, lighter translucent gray higher up)
        float sootTone = std::clamp(0.50f - q.soot * 0.22f + (1.0f - std::min(1.0f, q.temp)) * 0.06f, 0.26f, 0.54f);
        q.c0 = (q.c0 & 0xFF000000u) | (rgba(sootTone, sootTone * 0.99f, sootTone * 0.97f, 1.0f) & 0x00FFFFFFu);
    }
}

void Particles::update(float dt, const Vec3& wind, const SmokeField* /*smoke*/,
                       const VoxelWorld* voxels, const TerrainSystem* terrain) {
    simTime_ += dt;
    for (size_t i = 0; i < items_.size();) {
        Particle& q = items_[i];
        q.life += dt;
        if (q.life >= q.maxLife) {
            q = items_.back();
            items_.pop_back();
            continue;
        }
        if (q.type != PType::Smoke) {
            q.v.y -= 9.81f * q.gravity * dt;
            Vec3 effWind = (q.type == PType::Dust) ? wind : Vec3();
            Vec3 rel = q.v - effWind;
            q.v = q.v - rel * std::min(1.0f, q.drag * dt);
            if (q.type != PType::Tracer) q.p = q.p + q.v * dt;
            q.size = std::max(0.01f, q.size + q.grow * dt);
            q.rot += q.spin * dt;
        }
        ++i;
    }
    stepPbfSmoke(dt, wind, voxels, terrain);
    if (volume_) volume_->update(dt, wind);
    for (size_t i = 0; i < lights_.size();) {
        lights_[i].life += dt;
        if (lights_[i].life >= lights_[i].maxLife) {
            lights_[i] = lights_.back();
            lights_.pop_back();
            continue;
        }
        ++i;
    }
}

void Particles::buildInstances(const Vec3& cam, std::vector<ParticleInstance>& out, uint32_t& additiveCount, uint32_t& smokeCount) const {
    out.clear();
    out.reserve(items_.size());
    auto make = [&](const Particle& q) {
        ParticleInstance pi;
        float t = q.life / q.maxLife;
        pi.x = q.p.x; pi.y = q.p.y; pi.z = q.p.z;
        pi.size = q.size;
        Vec3 d(0, 0, 0);
        if (q.type == PType::Tracer || q.type == PType::Spark) d = q.v * (q.type == PType::Tracer ? 0.06f : 0.03f);
        pi.dx = d.x; pi.dy = d.y; pi.dz = d.z;
        pi.rot = q.rot;
        // fade in quickly for soft particles
        uint32_t c = lerpColor(q.c0, q.c1, t);
        if (!q.additive && q.maxLife >= 0.22f && t < 0.08f) {
            uint32_t a = (uint32_t)((c >> 24) * (t / 0.08f));
            c = (c & 0x00FFFFFF) | (a << 24);
        }
        pi.color = c;
        uint32_t age8 = (uint32_t)std::clamp((int)(t * 255.0f), 0, 255);
        uint32_t variant = ((uint32_t)std::abs((int)(q.maxLife * 997.0f + q.spin * 131.0f))) & 15u;
        pi.flags = (q.additive ? 1u : 0u) | (teardownVfx_ ? 2u : 0u) | ((uint32_t)q.type << 8) | (age8 << 16) | (variant << 24);
        return pi;
    };
    for (const Particle& q : items_)
        if (q.additive) out.push_back(make(q));
    additiveCount = (uint32_t)out.size();
    std::vector<std::pair<float, uint32_t>> smokeOrder;
    std::vector<std::pair<float, uint32_t>> order;
    smokeOrder.reserve(items_.size());
    order.reserve(items_.size());
    for (uint32_t i = 0; i < items_.size(); ++i) {
        if (items_[i].additive) continue;
        float d2 = length2(items_[i].p - cam);
        if (items_[i].type == PType::Smoke) smokeOrder.push_back({d2, i});
        else order.push_back({d2, i});
    }
    std::sort(smokeOrder.begin(), smokeOrder.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (auto& o : smokeOrder) out.push_back(make(items_[o.second]));
    smokeCount = (uint32_t)smokeOrder.size();
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (auto& o : order) out.push_back(make(items_[o.second]));
}


// Literal port of ArchGame_Ultra.cpp L4267-4283: crisp BM-21 breech flame/smoke backblast (ZERO explosion lag!)
void Particles::gradBackblast(const Vec3& breech, const Vec3& muzzle, const Vec3& dir) {
    for (int i = 0; i < 4; ++i) {
        bool isFire = (i < 2);
        if (isFire && fxFire_ <= 0) continue;
        if (!isFire && fxSmoke_ <= 0) continue;
        Particle& q = add();
        q.p = breech - dir * (rng_.f01() * 0.9f);
        q.v = -dir * rng_.range(20.0f, 44.0f) + Vec3(rng_.range(-2.25f, 2.25f), rng_.range(1.2f, 4.0f), rng_.range(-2.25f, 2.25f));
        q.size = isFire ? 0.95f : rng_.range(1.5f, 2.8f);
        q.grow = 3.6f;
        q.maxLife = isFire ? 0.14f : rng_.range(0.60f, 1.05f);
        q.drag = 3.2f;
        q.gravity = isFire ? -0.4f : -0.15f;
        q.type = isFire ? PType::Fire : PType::Smoke;
        q.additive = isFire ? 1 : 0;
        q.c0 = isFire ? rgba(1.0f, 0.82f, 0.35f, 1.0f) : rgba(0.62f, 0.60f, 0.57f, 0.78f);
        q.c1 = isFire ? rgba(0.95f, 0.30f, 0.04f, 0.0f) : rgba(0.75f, 0.74f, 0.72f, 0.0f);
        q.rot = rng_.range(0, 6.28f); q.spin = rng_.range(-2.5f, 2.5f);
    }
    // Subtle front muzzle ignition puff
    if (fxSmoke_ <= 0) return;
    Particle& mf = add();
    mf.p = muzzle + dir * 0.15f;
    mf.v = dir * 8.0f + Vec3(rng_.range(-1.0f, 1.0f), 1.0f, rng_.range(-1.0f, 1.0f));
    mf.size = 0.45f; mf.grow = 2.8f; mf.maxLife = 0.28f; mf.drag = 4.0f; mf.gravity = -0.1f;
    mf.type = PType::Smoke; mf.additive = 0;
    mf.c0 = rgba(0.72f, 0.70f, 0.68f, 0.65f); mf.c1 = rgba(0.8f, 0.8f, 0.8f, 0.0f);
    mf.rot = rng_.range(0, 6.28f); mf.spin = rng_.range(-2.0f, 2.0f);
}

// Literal port of ArchGame_Ultra.cpp L6002-6010: twin-trench lateral ICBM ignition exhaust jets!
void Particles::icbmPadTrench(const Vec3& padPos) {
    for (int i = 0; i < 6; ++i) {
        float side = (i % 2 == 0) ? 1.0f : -1.0f;
        bool isFire = (i < 2);
        if (isFire && fxFire_ <= 0) continue;
        if (!isFire && fxSmoke_ <= 0) continue;
        Particle& q = add();
        q.p = padPos + Vec3(rng_.range(-1.2f, 1.2f), rng_.range(1.2f, 2.6f), side * rng_.range(2.0f, 6.0f));
        q.v = Vec3(rng_.range(-4.0f, 4.0f), rng_.range(2.5f, 8.5f), side * rng_.range(22.0f, 50.0f));
        q.size = rng_.range(3.2f, 7.4f);
        q.grow = 6.5f;
        q.maxLife = rng_.range(1.4f, 2.8f);
        q.drag = 1.6f; q.gravity = -0.2f;
        q.type = isFire ? PType::Fire : PType::Smoke;
        q.additive = isFire ? 1 : 0;
        q.c0 = isFire ? rgba(1.0f, 0.88f, 0.42f, 1.0f) : rgba(0.86f, 0.85f, 0.82f, 0.88f);
        q.c1 = isFire ? rgba(0.95f, 0.32f, 0.04f, 0.0f) : rgba(0.92f, 0.92f, 0.90f, 0.0f);
        q.rot = rng_.range(0, 6.28f); q.spin = rng_.range(-1.5f, 1.5f);
    }
}

// Literal ArchGame_Ultra.cpp in-flight rocket motor flame & smoke contrail (for BM-21 rockets & ICBM)
void Particles::rocketTrail(const Vec3& pos, const Vec3& dir, bool isIcbm, bool reentry) {
    // 1. Bright motor exhaust flame bead (or hypersonic reentry plasma)
    if (fxFire_ > 0) {
        Particle& f = add();
        f.p = pos - dir * (isIcbm ? 6.5f : 1.45f);
        f.v = -dir * (isIcbm ? 32.0f : 14.0f) + rng_.unitSphere() * (isIcbm ? 2.5f : 0.6f);
        f.size = isIcbm ? (reentry ? 4.2f : 3.2f) : 0.42f;
        f.grow = isIcbm ? 4.5f : 1.2f;
        f.maxLife = isIcbm ? 0.16f : 0.09f;
        f.drag = 3.0f; f.gravity = 0.0f;
        f.type = PType::Fire; f.additive = 1;
        f.c0 = reentry ? rgba(1.0f, 0.95f, 0.85f, 1.0f) : rgba(1.0f, 0.78f, 0.28f, 1.0f);
        f.c1 = rgba(0.95f, 0.25f, 0.03f, 0.0f);
        f.rot = rng_.range(0, 6.28f); f.spin = rng_.range(-3.0f, 3.0f);
    }
    // 2. Crisp white/gray contrail smoke puff
    if (fxSmoke_ > 0) {
        Particle& s = add();
        s.p = pos - dir * (isIcbm ? 9.5f : 1.75f);
        s.v = -dir * (isIcbm ? 10.0f : 3.0f) + rng_.unitSphere() * (isIcbm ? 2.0f : 0.5f);
        s.size = isIcbm ? 3.8f : 0.52f;
        s.grow = isIcbm ? 5.2f : 1.35f;
        s.maxLife = isIcbm ? 4.5f : 1.55f;
        s.drag = 1.4f; s.gravity = -0.05f;
        s.type = PType::Smoke; s.additive = 0;
        s.c0 = rgba(0.84f, 0.83f, 0.80f, isIcbm ? 0.80f : 0.65f);
        s.c1 = rgba(0.90f, 0.90f, 0.88f, 0.0f);
        s.rot = rng_.range(0, 6.28f); s.spin = rng_.range(-1.2f, 1.2f);
    }
}

}  // namespace ag
