// Sandbox tools: explosives (C4), rocket launcher, rifle, wrecking ball,
// car launcher and hammer.
#include <Jolt/Jolt.h>

#include <Jolt/Physics/Constraints/DistanceConstraint.h>

#include <algorithm>
#include <cmath>

#include "game/Game.h"

namespace ag {

static const float kChargeSizes[4] = {1.5f, 2.5f, 4.0f, 6.0f};
static const char* kChargeNames[4] = {"Small", "Medium", "Large", "Huge"};

Game::AimHit Game::aim(const Vec3& from, const Vec3& dirIn, float maxDist, int ignorePlane) {
    AimHit h;
    Vec3 dir = normalize(dirIn);
    float best = maxDist;
    VoxelHit vh = sim_->voxels().raycast(from, dir, maxDist);
    if (vh.hit) {
        best = vh.t;
        h.hit = true;
        h.point = from + dir * vh.t;
        h.normal = Vec3((float)vh.nx, (float)vh.ny, (float)vh.nz);
        h.palette = vh.value;
        h.dist = vh.t;
    }
    // bodies, props, terrain (everything but the static voxel chunks)
    Physics::RayHit ph = sim_->physics().castRayNoChunks(from, dir, best);
    if (ph.hit && ph.t < best) {
        best = ph.t;
        h = AimHit();
        h.hit = true;
        h.point = ph.point;
        h.normal = ph.normal;
        h.body = ph.userData;
        h.terrain = tagOf(ph.userData) == BodyTag::Terrain;
        h.dist = ph.t;
    }
    // Raycast against active aircraft (F-16, B-52, P-51) so RPGs & bullets hit airframes directly!
    for (size_t pi = 0; pi < planes_.size(); ++pi) {
        if ((int)pi == ignorePlane) continue;
        const Plane& p = planes_[pi];
        if (p.wreck) continue;
        const AircraftParts& parts = acParts_[p.type];
        float halfX = std::max(4.0f, parts.radius * 0.72f);
        float halfY = std::max(2.0f, parts.radius * 0.22f);
        float halfZ = std::max(5.5f, parts.radius * 0.75f);
        // Transform ray into plane local space
        Quat invR = p.fm.rot.conj();
        Vec3 lo = invR.rotate(from - p.fm.pos);
        Vec3 ld = invR.rotate(dir);
        float tmin = 0.0f, tmax = best;
        Vec3 hitN(0, 1, 0);
        bool ok = true;
        auto slab = [&](float o, float d, float ext, Vec3 nNeg, Vec3 nPos) {
            if (std::fabs(d) < 1e-6f) {
                if (o < -ext || o > ext) ok = false;
                return;
            }
            float t1 = (-ext - o) / d;
            float t2 = ( ext - o) / d;
            Vec3 n1 = nNeg;
            if (t1 > t2) { std::swap(t1, t2); n1 = nPos; }
            if (t1 > tmin) { tmin = t1; hitN = n1; }
            if (t2 < tmax) tmax = t2;
            if (tmin > tmax) ok = false;
        };
        slab(lo.x, ld.x, halfX, Vec3(-1, 0, 0), Vec3(1, 0, 0));
        slab(lo.y, ld.y, halfY, Vec3(0, -1, 0), Vec3(0, 1, 0));
        slab(lo.z, ld.z, halfZ, Vec3(0, 0, -1), Vec3(0, 0, 1));
        if (ok && tmin >= 0.0f && tmin < best) {
            best = tmin;
            h = AimHit();
            h.hit = true;
            h.point = from + dir * tmin;
            h.normal = p.fm.rot.rotate(hitN);
            h.dist = tmin;
        }
    }
    // Raycast against ICBM (on pad or in ballistic flight) so RPGs can intercept it mid-air!
    {
        float icbmT = 0.0f;
        Vec3 icbmPt, icbmN;
        if (vehicles_.getIcbmRayHit(from, dir, best, icbmT, icbmPt, icbmN) && icbmT < best) {
            best = icbmT;
            h = AimHit();
            h.hit = true;
            h.point = icbmPt;
            h.normal = icbmN;
            h.dist = icbmT;
        }
    }
    if (!h.hit) {
        // far terrain without a physics tile: march the height field
        const TerrainSystem& T = sim_->terrain();
        for (float t = 1.0f; t < maxDist; t += 2.0f) {
            Vec3 p = from + dir * t;
            if (p.y < T.height(p.x, p.z)) {
                h.hit = true;
                h.point = p;
                h.normal = T.normal(p.x, p.z);
                h.terrain = true;
                h.dist = t;
                break;
            }
        }
    }
    return h;
}

void Game::explodeAt(const Vec3& p, float radius, float power) {
    sim_->destruction().explode(p, radius, power);
    // a pit in the sand layer (the 2 m terrain crater is made by the destruction system)
    if (sand_ && p.y - sim_->terrain().height(p.x, p.z) < radius * 0.8f) {
        sand_->crater(p.x, p.z, std::min(4.0f, radius * 0.55f), std::min(0.6f, 0.08f * radius));
        pressScatter(p.x, p.z, 0, 0, radius * 1.5f, true);
        coastalDebris_.onBlast(p, radius, power);
    }
    props_.blast(p, radius, power, sim_->destruction(), sim_->physics());
    interiors_.blast(p, radius, power, sim_->destruction(), sim_->physics(), settings_);
    damagePlanesNear(p, radius, power);
    if (!(settings_.sicd.enabled && settings_.sicd.invincibleVehicles))
        vehicles_.damageNear(p, radius, power, [this]() { campaign_.onConvoyDestroyed(); }, sim_.get(), &meshBank_, &particles_);
    bots_.onExplosion(p, radius, power,
        [this, p](bool hs) { campaign_.onEnemyKilled(hs); objectives_.onEnemyKilled(p); },
        [this]() { campaign_.onHostageKilled(); });
    if (settings_.gameplay.autoSlowMo && radius >= 12.0f) autoSlowMoTimer_ = std::max(autoSlowMoTimer_, 1.6f);
}

void Game::useTool(bool primary, bool held, float dt) {
    switch (tool_) {
    case Tool::Explosives:
        if (held) return;
        if (primary) placeCharge();
        else {
            settings_.gameplay.explosiveSize = (settings_.gameplay.explosiveSize + 1) % 4;
            tutSig_.chargeResized++;
            hint(std::string("Charge size: ") + kChargeNames[settings_.gameplay.explosiveSize]);
            audio_->play2D(SND_UI_CLICK, 0.6f, 1.3f);
        }
        break;
    case Tool::Rocket:
        if (primary && !held) fireRocket();
        break;
    case Tool::Rifle:
        if (primary) fireRifle();
        break;
    case Tool::WreckingBall:
        if (held) return;
        if (primary) ballPrimary();
        else ballRelease();
        break;
    case Tool::CarLauncher:
        if (primary && !held) launchCar();
        break;
    case Tool::Hammer:
        if (primary) hammer();
        break;
    case Tool::Extinguisher:
        if (primary) sprayExtinguisher(dt);
        break;
    case Tool::Hose:
        if (primary) sprayHose(dt);
        else if (!held) {
            hoseHighPressure_ = !hoseHighPressure_;
            tutSig_.hosePressure++;
            hint(hoseHighPressure_ ? "Water Hose: HIGH PRESSURE (2.4 m3/s)" : "Water Hose: Normal (0.9 m3/s)");
            audio_->play2D(SND_UI_CLICK, 0.6f, hoseHighPressure_ ? 1.4f : 1.0f);
        }
        break;
    default: break;
    }
}

// ------------------------------------------------------------- explosives --

void Game::placeCharge() {
    if (charges_.size() >= 32) { hint("32 charges placed: press " + keyOf(ACT_DETONATE) + " to detonate."); audio_->play2D(SND_EMPTY); return; }
    AimHit h = aim(player_.eye(), camFwd_, 6.0f);
    if (!h.hit) { audio_->play2D(SND_EMPTY, 0.6f); return; }
    Charge c;
    c.size = kChargeSizes[std::clamp(settings_.gameplay.explosiveSize, 0, 3)];
    VoxelBody* b = sim_->destruction().bodyFromUserData(h.body);
    if (b) {
        c.body = b->id;
        c.pos = b->rot.conj().rotate(h.point + h.normal * 0.04f - b->pos);
        c.lastWorld = h.point;
        c.normal = b->rot.conj().rotate(h.normal);
    } else {
        c.pos = h.point + h.normal * 0.04f;
        c.normal = h.normal;
        c.lastWorld = c.pos;
    }
    charges_.push_back(c);
    tutSig_.chargesPlaced++;
    audio_->play(SND_C4_PLACE, h.point, 0.8f);
    if (charges_.size() == 1) hint("Charge placed. " + keyOf(ACT_DETONATE) + " detonates, " + keyOf(ACT_ALT_FIRE) + " changes the size.");
}

void Game::detonate() {
    if (charges_.empty()) return;
    tutSig_.detonations++;
    // chain: each charge goes off slightly after the previous one
    for (size_t i = 0; i < charges_.size(); ++i)
        if (charges_[i].fuse < 0) charges_[i].fuse = 0.35f + i * 0.08f;
    audio_->play2D(SND_C4_BEEP, 0.8f);
}

void Game::updateCharges(float dt) {
    Destruction& D = sim_->destruction();
    std::vector<std::pair<Vec3, float>> boom;
    for (size_t i = 0; i < charges_.size();) {
        Charge& c = charges_[i];
        Vec3 wp = c.pos;
        if (c.body) {
            VoxelBody* b = D.body(c.body);
            if (!b) {   // the body was rebuilt or baked: the charge stays where it was
                c.body = 0;
                c.pos = c.lastWorld;
                c.normal = Vec3(0, 1, 0);
                wp = c.pos;
            } else {
                wp = b->toWorld(c.pos);
            }
        }
        c.lastWorld = wp;
        if (c.fuse >= 0) {
            float before = c.fuse;
            c.fuse -= dt;
            if (std::fmod(before, 0.1f) < std::fmod(c.fuse + 1.0f, 0.1f) && c.fuse > 0.05f && i == 0)
                audio_->play(SND_C4_BEEP, wp, 0.4f, 1.3f);
            if (c.fuse <= 0) {
                boom.push_back({wp, c.size});
                charges_.erase(charges_.begin() + (long)i);
                continue;
            }
        }
        ++i;
    }
    for (auto& b : boom) explodeAt(b.first, b.second, 1.0f);
}

// ---------------------------------------------------------------- rockets --

void Game::fireRocket() {
    if (cooldown_ > 0 || reload_ > 0) return;
    if (rockets_left_ <= 0) { reload_ = 2.5f; audio_->play2D(SND_RELOAD, 0.7f, 0.8f); return; }
    Rocket r;
    r.p = player_.eye() + camFwd_ * 0.7f + player_.right() * 0.15f - Vec3(0, 0.12f, 0);
    r.v = camFwd_ * 75.0f;
    r.voice = audio_->loop(SND_ROCKET_LOOP, r.p, 0.7f, true, SndCat::Effects, 8.0f);
    rockets_.push_back(r);
    tutSig_.rocketsFired++;
    --rockets_left_;
    cooldown_ = 0.55f;
    recoil_ += 0.05f;
    shake(0.18f);
    audio_->play(SND_ROCKET_LAUNCH, r.p, 1.0f, rng_.range(0.95f, 1.05f));
    particles_.muzzle(r.p, camFwd_);
    for (int i = 0; i < 6; ++i) particles_.smokePuff(r.p - camFwd_ * 0.8f, 0.4f, 0.1f);
    if (rockets_left_ == 0) { reload_ = 2.5f; audio_->play2D(SND_RELOAD, 0.6f, 0.8f); }
}

void Game::updateRockets(float dt) {
    for (size_t i = 0; i < rockets_.size();) {
        Rocket& r = rockets_[i];
        r.life += dt;
        r.v.y -= 1.5f * dt;   // slight drop
        Vec3 step = r.v * dt;
        float len = length(step);
        // Mid-air or on-pad ICBM interception check!
        {
            float icbmT = 0.0f;
            Vec3 icbmPt, icbmN;
            if (len > 1e-4f && vehicles_.getIcbmRayHit(r.p, step / len, len + 0.65f, icbmT, icbmPt, icbmN)) {
                vehicles_.tryInterceptIcbm(icbmPt, sim_.get(), &meshBank_, &particles_,
                    [this](const Vec3& ep, float rad, float pow) { explodeAt(ep, rad, pow); });
                hint("ICBM INTERCEPTED IN MID-AIR!", 3.5f);
                audio_->stopVoice(r.voice, 0.05f);
                rockets_[i] = rockets_.back();
                rockets_.pop_back();
                continue;
            }
        }
        AimHit h = aim(r.p, step, len + 0.05f);
        bool hitSea = r.p.y + step.y < sim_->data().terrain.seaLevel && r.p.y >= sim_->data().terrain.seaLevel;
        if (h.hit || r.life > 8.0f || hitSea) {
            Vec3 at = h.hit ? h.point - normalize(step) * 0.2f : r.p;
            if (hitSea) {
                particles_.splash(Vec3(r.p.x, sim_->data().terrain.seaLevel, r.p.z), 3.0f);
                audio_->play(SND_SPLASH, r.p, 1.2f);
            }
            if (int pi = props_.instanceFromUserData(h.body); pi >= 0) {
                if (props_.isLargeDestructible(props_.tmplOf((uint32_t)pi)))
                    props_.carveAt((uint32_t)pi, h.point, 1.85f, 1.25f, sim_->destruction(), sim_->physics());
                else
                    props_.convert((uint32_t)pi, sim_->destruction(), sim_->physics(), normalize(r.v) * 15.0f, rng_.unitSphere() * 3.0f);
            }
            else if (uint64_t fk = interiors_.itemKeyFromUserData(h.body); fk != 0)
                interiors_.bulletHit(h.point, normalize(r.v), 12000.0f, sim_->destruction(), sim_->physics(), settings_, fk);
            explodeAt(at, 2.3f, 1.15f);
            tutSig_.rocketHits++;
            tutSig_.lastRocketHit = at;
            audio_->stopVoice(r.voice, 0.05f);
            rockets_[i] = rockets_.back();
            rockets_.pop_back();
            continue;
        }
        r.p = r.p + step;
        audio_->setVoice(r.voice, r.p, 0.7f);
        particles_.rocketTrail(r.p, r.v);
        ++i;
    }
}

// ------------------------------------------------------------------ rifle --

void Game::fireRifle() {
    if (cooldown_ > 0 || reload_ > 0) return;
    if (rifleMag_ <= 0) {
        audio_->play2D(SND_EMPTY, 0.6f);
        reload_ = 1.8f;
        audio_->play2D(SND_RELOAD, 0.7f);
        cooldown_ = 0.2f;
        return;
    }
    --rifleMag_;
    cooldown_ = 0.1f;
    float spread = 0.0025f + std::min(0.02f, length(player_.velocity()) * 0.002f) + recoil_ * 0.1f;
    Vec3 dir = normalize(camFwd_ + rng_.unitSphere() * spread);
    Vec3 muzzle = player_.eye() + camFwd_ * 0.6f + player_.right() * 0.18f - Vec3(0, 0.15f, 0);
    Vec3 botHit;
    if (bots_.raycastBullet(player_.eye(), dir, 220.0f, 40.0f,
            [this](bool hs) { campaign_.onEnemyKilled(hs); objectives_.onEnemyKilled(player_.eye()); hint(hs ? "HEADSHOT!" : "Hostile down", 1.5f); },
            [this]() { campaign_.onHostageKilled(); }, botHit)) {
        particles_.muzzle(muzzle, camFwd_);
        particles_.tracer(muzzle, botHit);
        particles_.sparks(botHit, -dir, 8, 6.0f);
        audio_->play(SND_RIFLE, muzzle, 0.9f, rng_.range(0.95f, 1.05f));
        recoil_ += 0.012f;
        shake(0.04f);
        return;
    }
    AimHit h = aim(player_.eye(), dir, 500.0f);
    Vec3 end = h.hit ? h.point : player_.eye() + dir * 500.0f;
    particles_.muzzle(muzzle, camFwd_);
    particles_.tracer(muzzle, end);
    audio_->play(SND_RIFLE, muzzle, 0.9f, rng_.range(0.95f, 1.05f));
    recoil_ += 0.012f;
    shake(0.04f);
    tutSig_.rifleShots++;
    if (!h.hit) return;
    tutSig_.rifleHits++;
    tutSig_.lastRifleHit = h.point;
    Destruction& D = sim_->destruction();
    if (VoxelBody* b = D.bodyFromUserData(h.body)) {
        sim_->physics().bi().AddImpulse(b->body, toJ(dir * 25.0f), toJR(h.point));
        D.damageBody(b->id, h.point + dir * 0.1f, 0.15f, 0.35f);
        particles_.dust(h.point, 0.2f, rgba(0.6f, 0.6f, 0.6f, 1), 2);
    } else if (int pi = props_.instanceFromUserData(h.body); pi >= 0) {
        if (props_.isLargeDestructible(props_.tmplOf((uint32_t)pi)))
            props_.carveAt((uint32_t)pi, h.point + dir * 0.08f, 0.30f, 0.8f, D, sim_->physics());
        else
            props_.convert((uint32_t)pi, D, sim_->physics(), dir * 2.0f, rng_.unitSphere());
    } else if (uint64_t fk = interiors_.itemKeyFromUserData(h.body); fk != 0) {
        interiors_.bulletHit(h.point, dir, 4000.0f, D, sim_->physics(), settings_, fk);
    } else if (h.terrain) {
        particles_.dust(h.point, 0.3f, rgba(0.55f, 0.47f, 0.38f, 1), 3);
    } else {
        D.bulletHit(h.point, dir, 2000.0f);
    }
}

// ----------------------------------------------------------------- hammer --

void Game::hammer() {
    if (cooldown_ > 0) return;
    cooldown_ = 0.32f;
    AimHit h = aim(player_.eye(), camFwd_, 3.5f);
    audio_->play(SND_HAMMER, player_.eye() + camFwd_, h.hit ? 0.9f : 0.3f, rng_.range(0.9f, 1.1f));
    recoil_ -= 0.02f;
    if (!h.hit) return;
    tutSig_.hammerHits++;
    shake(0.08f);
    Destruction& D = sim_->destruction();
    if (VoxelBody* b = D.bodyFromUserData(h.body)) {
        D.damageBody(b->id, h.point + camFwd_ * 0.1f, 0.45f, 0.8f);
        sim_->physics().bi().AddImpulse(b->body, toJ(camFwd_ * 700.0f), toJR(h.point));
    } else if (int pi = props_.instanceFromUserData(h.body); pi >= 0) {
        if (props_.isLargeDestructible(props_.tmplOf((uint32_t)pi)))
            props_.carveAt((uint32_t)pi, h.point + camFwd_ * 0.12f, 0.65f, 1.35f, D, sim_->physics());
        else
            props_.convert((uint32_t)pi, D, sim_->physics(), camFwd_ * 5.0f, rng_.unitSphere() * 2.0f);
    } else if (uint64_t fk = interiors_.itemKeyFromUserData(h.body); fk != 0) {
        interiors_.bulletHit(h.point, camFwd_, 9000.0f, D, sim_->physics(), settings_, fk);
    } else if (!h.terrain) {
        D.carve(h.point + camFwd_ * 0.12f, 0.65f, 1.35f, true);
    } else {
        particles_.dust(h.point, 0.4f, rgba(0.55f, 0.47f, 0.38f, 1), 4);
    }
}

// ----------------------------------------------------------- car launcher --

void Game::launchCar() {
    if (cooldown_ > 0) return;
    const auto& veh = props_.vehicleTemplates();
    if (veh.empty()) { hint("No vehicle templates in this world."); return; }
    cooldown_ = 0.9f;
    int tid = veh[rng_.next() % veh.size()];
    VoxelGrid g = props_.templateGrid(tid);
    float yawCar = player_.yaw() + kPi * 0.5f;   // template +x points along the view
    Quat rot = Quat::axisAngle(Vec3(0, 1, 0), yawCar);
    Vec3 centre = player_.eye() + camFwd_ * 6.0f - Vec3(0, 0.5f, 0);
    Vec3 half(g.sx * g.vs * 0.5f, g.sy * g.vs * 0.5f, g.sz * g.vs * 0.5f);
    Vec3 origin = centre - rot.rotate(half);
    Vec3 vel = camFwd_ * 38.0f + Vec3(0, 3.0f, 0) + player_.velocity();
    uint32_t id = sim_->destruction().spawnBody(g, origin, rot, vel, rng_.unitSphere() * 1.5f, 1);
    if (!id) return;
    tutSig_.carsLaunched++;
    audio_->play(SND_CAR_LAUNCH, centre, 1.0f, rng_.range(0.9f, 1.1f));
    shake(0.12f);
    recoil_ += 0.03f;
}

// ---------------------------------------------------------- wrecking ball --

void Game::ballPrimary() {
    for (const Ball& b : balls_)
        if (b.attached) { hint("Swing the camera to swing the ball. Right click releases it."); return; }
    auto& sys = sim_->physics().system();
    auto& bi = sim_->physics().bi();
    Ball ball;
    Vec3 anchorPos = player_.eye() + player_.flatForward() * 10.0f + Vec3(0, ball.ropeLength + 2.0f, 0);
    JPH::BodyCreationSettings as(new JPH::SphereShape(0.2f), toJR(anchorPos), JPH::Quat::sIdentity(), JPH::EMotionType::Kinematic,
                                 Layers::MOVING);
    as.mIsSensor = true;
    as.mUserData = makeUserData(BodyTag::Anchor, 0);
    ball.anchor = bi.CreateAndAddBody(as, JPH::EActivation::Activate);
    Vec3 ballPos = anchorPos - Vec3(0, ball.ropeLength, 0);
    JPH::BodyCreationSettings bs(new JPH::SphereShape(1.2f), toJR(ballPos), JPH::Quat::sIdentity(), JPH::EMotionType::Dynamic,
                                 Layers::MOVING);
    bs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
    bs.mMassPropertiesOverride.mMass = 6000.0f;
    bs.mMotionQuality = JPH::EMotionQuality::LinearCast;
    bs.mUserData = makeUserData(BodyTag::Ball, 0);
    bs.mLinearDamping = 0.02f;
    bs.mAngularDamping = 0.3f;
    bs.mRestitution = 0.15f;
    ball.body = bi.CreateAndAddBody(bs, JPH::EActivation::Activate);
    if (ball.anchor.IsInvalid() || ball.body.IsInvalid()) return;
    JPH::DistanceConstraintSettings dc;
    dc.mSpace = JPH::EConstraintSpace::WorldSpace;
    dc.mPoint1 = toJR(anchorPos);
    dc.mPoint2 = toJR(ballPos + Vec3(0, 1.2f, 0));
    dc.mMinDistance = 0.0f;
    dc.mMaxDistance = ball.ropeLength - 1.2f;
    JPH::TwoBodyConstraint* c = bi.CreateConstraint(&dc, ball.anchor, ball.body);
    if (!c) return;
    ball.rope = c;
    sys.AddConstraint(c);
    ball.attached = true;
    balls_.push_back(ball);
    tutSig_.ballsLaunched++;
    // keep at most 4 balls in the world
    while (balls_.size() > 4) {
        Ball& old = balls_.front();
        if (old.rope) sys.RemoveConstraint(old.rope);
        bi.RemoveBody(old.body);
        bi.DestroyBody(old.body);
        bi.RemoveBody(old.anchor);
        bi.DestroyBody(old.anchor);
        balls_.erase(balls_.begin());
    }
    audio_->play(SND_C4_PLACE, ballPos, 0.8f, 0.5f);
    hint("Wrecking ball: swing the view to swing it, right click to let go.");
}

void Game::ballRelease() {
    auto& sys = sim_->physics().system();
    for (Ball& b : balls_)
        if (b.attached) {
            if (b.rope) { sys.RemoveConstraint(b.rope); b.rope = nullptr; }
            b.attached = false;
            audio_->play2D(SND_UI_BACK, 0.5f, 0.7f);
        }
}

void Game::updateBall(float dt) {
    auto& bi = sim_->physics().bi();
    for (Ball& b : balls_) {
        if (!b.attached) continue;
        Vec3 target = player_.eye() + player_.flatForward() * (b.ropeLength * 0.55f + 7.0f) + Vec3(0, b.ropeLength + 2.0f, 0);
        target.y += player_.pitch() * 8.0f;
        JPH::RVec3 cur = bi.GetPosition(b.anchor);
        Vec3 c((float)cur.GetX(), (float)cur.GetY(), (float)cur.GetZ());
        Vec3 next = lerp(c, target, std::min(1.0f, dt * 4.0f));
        bi.MoveKinematic(b.anchor, toJR(next), JPH::Quat::sIdentity(), dt);
        bi.ActivateBody(b.body);
        float speed = length(fromJ(bi.GetLinearVelocity(b.body)));
        JPH::RVec3 bp = bi.GetPosition(b.body);
        Vec3 bpos((float)bp.GetX(), (float)bp.GetY(), (float)bp.GetZ());
        if (!b.whooshVoice) b.whooshVoice = audio_->loop(SND_BALL_WHOOSH, bpos, 0.0f, true, SndCat::Effects, 8.0f);
        audio_->setVoice(b.whooshVoice, bpos, std::clamp((speed - 4.0f) / 15.0f, 0.0f, 1.0f), 0.7f + speed * 0.03f);
    }
}

void Game::clearBalls() {
    if (!sim_ || balls_.empty() || state_ == GameState::Loading) return;
    auto& sys = sim_->physics().system();
    auto& bi = sim_->physics().bi();
    for (Ball& b : balls_) {
        if (b.rope) sys.RemoveConstraint(b.rope);
        b.rope = nullptr;
        bi.RemoveBody(b.body);
        bi.DestroyBody(b.body);
        bi.RemoveBody(b.anchor);
        bi.DestroyBody(b.anchor);
        if (b.whooshVoice && audio_) audio_->stopVoice(b.whooshVoice);
    }
    balls_.clear();
}

void Game::debugFire(const Vec3& from, const Vec3& dir) {
    // used by the headless tests: aim from an arbitrary point
    Vec3 savedPos = camPos_, savedFwd = camFwd_;
    camFwd_ = normalize(dir);
    player_.teleport(from - Vec3(0, 1.62f, 0));
    cooldown_ = 0;
    reload_ = 0;
    useTool(true, false, 0.016f);
    if (tool_ == Tool::Explosives) detonate();
    camPos_ = savedPos;
    camFwd_ = savedFwd;
}


// -------------------------------------------------------------- water hose --

void Game::sprayHose(float dt) {
    if (!sim_ || dt <= 0.0f) return;
    Vec3 fwd = normalize(camFwd_);
    Vec3 rawRight = cross(fwd, Vec3(0, 1, 0));
    Vec3 right = (length(rawRight) > 1e-4f) ? normalize(rawRight) : Vec3(1, 0, 0);
    Vec3 up = cross(right, fwd);
    Vec3 nozzle = player_.eye() + right * 0.24f - up * 0.16f + fwd * 0.45f;

    const float speed = hoseHighPressure_ ? 24.0f : 15.0f;
    const float flowRateM3s = hoseHighPressure_ ? 2.4f : 0.95f;
    const float stepDt = 0.045f;
    Vec3 pos = nozzle;
    Vec3 vel = fwd * speed;
    Vec3 hitPoint = nozzle + fwd * 12.0f;
    bool hitAny = false;

    // March parabolic water jet against VoxelWorld & TerrainSystem
    for (int i = 0; i < 36; ++i) {
        Vec3 nextVel = vel + Vec3(0.0f, -9.81f * stepDt, 0.0f);
        Vec3 seg = (vel + nextVel) * (0.5f * stepDt);
        float segLen = length(seg);
        if (segLen < 1e-4f) break;
        Vec3 segDir = seg / segLen;

        // Visible water stream mist/droplets along the parabolic arc
        if ((i % 2) == 0) {
            particles_.dust(pos, hoseHighPressure_ ? 0.18f : 0.12f, rgba(0.42f, 0.80f, 0.96f, 0.75f), 1);
        }

        VoxelHit vh = sim_->voxels().raycast(pos, segDir, segLen);
        if (vh.hit) {
            hitPoint = pos + segDir * vh.t + Vec3((float)vh.nx, (float)vh.ny, (float)vh.nz) * 0.12f;
            hitAny = true;
            break;
        }
        Vec3 nextPos = pos + seg;
        float th = sim_->terrain().height(nextPos.x, nextPos.z);
        if (nextPos.y <= th + 0.05f) {
            hitPoint = Vec3(nextPos.x, th + 0.12f, nextPos.z);
            hitAny = true;
            break;
        }
        pos = nextPos;
        vel = nextVel;
    }

    if (hitAny) {
        sim_->waterSim().injectHoseWater(hitPoint, flowRateM3s * dt, sim_->voxels(), sim_->terrain());
        if (sand_ && hitPoint.y - sim_->terrain().height(hitPoint.x, hitPoint.z) < 0.65f) {
            sand_->erodeAt(hitPoint.x, hitPoint.z, hoseHighPressure_ ? 1.3f : 0.8f,
                           (hoseHighPressure_ ? 0.36f : 0.14f) * dt);
        }
        particles_.splash(hitPoint, hoseHighPressure_ ? 0.9f : 0.55f);
    }
}


// -------------------------------------------------------- fire extinguisher --

void Game::sprayExtinguisher(float dt) {
    if (!sim_ || dt <= 0.0f) return;
    Vec3 fwd = normalize(camFwd_);
    Vec3 rawRight = cross(fwd, Vec3(0, 1, 0));
    Vec3 right = (length(rawRight) > 1e-4f) ? normalize(rawRight) : Vec3(1, 0, 0);
    Vec3 up = cross(right, fwd);
    Vec3 nozzle = player_.eye() + right * 0.24f - up * 0.16f + fwd * 0.45f;

    const float rangeM = 10.5f;
    particles_.applyExtinguisherToParticles(nozzle, fwd, rangeM, dt);
    particles_.extinguisherSpray(nozzle, fwd, rangeM, dt);

    // Extinguish burning voxels & interior furniture along the spray cone
    VoxelHit vh = sim_->voxels().raycast(nozzle, fwd, rangeM);
    float maxT = vh.hit ? vh.t : rangeM;
    for (float t = 1.0f; t <= maxT + 0.5f; t += 1.6f) {
        Vec3 pt = nozzle + fwd * std::min(t, maxT);
        sim_->destruction().extinguish(pt, 2.8f);
        interiors_.extinguish(pt, 2.4f);
    }
}

}  // namespace ag
