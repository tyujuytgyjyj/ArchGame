#include "game/Player.h"

#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/ShapeFilter.h>

#include <algorithm>
#include <cmath>

#include "voxel/TerrainSystem.h"

namespace ag {

static constexpr float kRadius = 0.3f, kHeight = 1.8f, kEye = 1.62f;

void Player::init(Physics& physics, const Vec3& feet, float yaw) {
    phys_ = &physics;
    pos_ = feet;
    yaw_ = yaw;
    JPH::CharacterVirtualSettings s;
    float half = (kHeight - 2 * kRadius) * 0.5f;
    s.mShape = JPH::RotatedTranslatedShapeSettings(JPH::Vec3(0, half + kRadius, 0), JPH::Quat::sIdentity(),
                                                   new JPH::CapsuleShape(half, kRadius))
                   .Create()
                   .Get();
    s.mMaxSlopeAngle = JPH::DegreesToRadians(50.0f);
    s.mMaxStrength = 500.0f;
    s.mMass = 80.0f;
    s.mCharacterPadding = 0.02f;
    s.mPenetrationRecoverySpeed = 1.0f;
    s.mPredictiveContactDistance = 0.1f;
    s.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -kRadius);
    ch_ = new JPH::CharacterVirtual(&s, toJR(feet), JPH::Quat::sIdentity(), 0, &physics.system());
    ch_->SetListener(this);
}

void Player::OnContactAdded(const JPH::CharacterVirtual*, const JPH::BodyID& body, const JPH::SubShapeID&, JPH::RVec3Arg pos,
                            JPH::Vec3Arg normal, JPH::CharacterContactSettings&) {
    if (!phys_) return;
    // a moving body hitting the player hurts (called during the character update; no-lock access)
    JPH::BodyLockRead lock(phys_->system().GetBodyLockInterfaceNoLock(), body);
    if (!lock.Succeeded()) return;
    const JPH::Body& b = lock.GetBody();
    if (!b.IsDynamic() || b.IsSensor()) return;
    float inv = b.GetMotionProperties()->GetInverseMass();
    if (inv <= 0) return;
    float mass = 1.0f / inv;
    JPH::Vec3 rel = b.GetPointVelocity(pos) - toJ(vel_);
    float closing = -rel.Dot(normal);   // normal points from the body towards the character
    float speed = std::max(closing, rel.Length() * 0.5f);
    if (speed < 6.0f || mass < 40.0f) return;
    float energy = 0.5f * std::min(mass, 4000.0f) * speed * speed;
    if (hits_.size() < 16) hits_.push_back({energy, Vec3((float)pos.GetX(), (float)pos.GetY(), (float)pos.GetZ())});
}

void Player::shutdown() { ch_ = nullptr; }

void Player::teleport(const Vec3& feet) {
    pos_ = feet;
    vel_ = Vec3();
    if (ch_) { ch_->SetPosition(toJR(feet)); ch_->SetLinearVelocity(JPH::Vec3::sZero()); }
}

void Player::setFly(bool f) {
    fly_ = f;
    if (!f && ch_) { ch_->SetPosition(toJR(pos_)); ch_->SetLinearVelocity(JPH::Vec3::sZero()); vel_ = Vec3(); }
}

void Player::look(float dYaw, float dPitch) {
    yaw_ += dYaw;
    pitch_ = std::clamp(pitch_ + dPitch, -1.55f, 1.55f);
    if (yaw_ > kPi) yaw_ -= 2 * kPi;
    if (yaw_ < -kPi) yaw_ += 2 * kPi;
}

Vec3 Player::forward() const {
    return Vec3(-std::sin(yaw_) * std::cos(pitch_), std::sin(pitch_), -std::cos(yaw_) * std::cos(pitch_));
}
Vec3 Player::flatForward() const { return Vec3(-std::sin(yaw_), 0, -std::cos(yaw_)); }
Vec3 Player::right() const { return Vec3(std::cos(yaw_), 0, -std::sin(yaw_)); }
Vec3 Player::eye() const { return pos_ + Vec3(0, kEye - crouch_ * 0.55f, 0); }

void Player::fixedUpdate(float dt, const PlayerInput& in, Physics& physics, const TerrainSystem& terrain, float sea) {
    Vec3 wish = flatForward() * in.forward + right() * in.right;
    if (length(wish) > 1.0f) wish = normalize(wish);
    crouch_ += ((in.crouch && !fly_ ? 1.0f : 0.0f) - crouch_) * std::min(1.0f, dt * 12.0f);
    if (fly_) {
        float speed = in.sprint ? 60.0f : 16.0f;
        Vec3 v = (forward() * in.forward + right() * in.right) * speed;
        if (in.jump) v.y += speed * 0.7f;
        if (in.crouch) v.y -= speed * 0.7f;
        vel_ = lerp(vel_, v, std::min(1.0f, dt * 8.0f)) + pendingImpulse_;
        pendingImpulse_ = Vec3();
        pos_ = pos_ + vel_ * dt;
        float g = terrain.height(pos_.x, pos_.z);
        if (pos_.y < g + 0.2f) pos_.y = g + 0.2f;
        if (ch_) ch_->SetPosition(toJR(pos_));
        onGround_ = false;
        swimming_ = false;
        return;
    }
    if (!ch_) return;
    const float eyeY = pos_.y + kEye;
    swimming_ = eyeY < sea + 0.2f && terrain.height(pos_.x, pos_.z) < sea - 0.5f;
    // flood water: deep enough to swim in, or a current strong enough to take the feet away
    // (people are knocked over at roughly depth x speed > 1 m2/s)
    const float fspd = std::sqrt(floodFlow_.x * floodFlow_.x + floodFlow_.y * floodFlow_.y);
    swept_ = floodDepth_ > 0.3f && floodDepth_ * fspd > 1.1f;
    if (floodDepth_ > 1.2f && eyeY < floodSurf_ + 0.2f) { swimming_ = true; sea = floodSurf_; }
    if (swept_) swimming_ = true;
    bool ground = ch_->GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
    JPH::Vec3 cur = ch_->GetLinearVelocity();
    float speed = in.sprint ? 8.5f : 4.6f;
    if (in.crouch) speed = 2.2f;
    JPH::Vec3 nv;
    if (swimming_) {
        speed = in.sprint ? 3.2f : 2.0f;
        Vec3 sw = (forward() * in.forward + right() * in.right) * speed;
        float up = in.jump ? 2.5f : (in.crouch ? -2.5f : 0.4f);   // slightly buoyant
        Vec3 target(sw.x, sw.y + up, sw.z);
        Vec3 c = fromJ(cur);
        c = lerp(c, target, std::min(1.0f, dt * 3.0f));
        nv = toJ(c);
    } else if (ground) {
        // standing on something that moves: move with it. Vertically only on a kinematic carrier (a lift car, a door), whose
        // motion is driven, not on tumbling debris (whose bounce would throw the player up)
        JPH::Vec3 gv = ch_->GetGroundVelocity();
        const JPH::BodyID gb = ch_->GetGroundBodyID();
        const bool carrier = !gb.IsInvalid() && physics.bi().GetMotionType(gb) == JPH::EMotionType::Kinematic;
        const float gy = carrier ? std::clamp(gv.GetY(), -4.0f, 4.0f) : 0.0f;
        nv = toJ(wish * speed) + JPH::Vec3(gv.GetX(), 0, gv.GetZ());
        if (in.jump) nv.SetY(gy + 5.8f);
        else nv.SetY(gy + std::min(0.0f, cur.GetY() - gy));
    } else {
        Vec3 c = fromJ(cur);
        Vec3 h(c.x, 0, c.z), target = wish * speed;
        h = lerp(h, target, std::min(1.0f, dt * 1.8f));
        nv = JPH::Vec3(h.x, c.y - 9.81f * dt, h.z);
    }
    // the current drags the player along (wading: partly; swimming / swept: with the water)
    if (floodDepth_ > 0.2f) {
        float k = swimming_ ? 2.4f : 1.4f * std::clamp(floodDepth_ / 1.2f, 0.0f, 1.0f);
        float a = std::min(1.0f, k * dt);
        nv.SetX(nv.GetX() + (floodFlow_.x - nv.GetX()) * a);
        nv.SetZ(nv.GetZ() + (floodFlow_.y - nv.GetZ()) * a);
        if (swimming_ && eyeY < floodSurf_ - 0.4f) nv.SetY(std::max(nv.GetY(), 1.2f));   // float back up
    }
    if (length2(pendingImpulse_) > 0) {
        nv += toJ(pendingImpulse_);
        pendingImpulse_ = Vec3();
    }
    ch_->SetLinearVelocity(nv);
    JPH::CharacterVirtual::ExtendedUpdateSettings eus;
    eus.mStickToFloorStepDown = JPH::Vec3(0, -0.5f, 0);
    eus.mWalkStairsStepUp = JPH::Vec3(0, 0.55f, 0);
    JPH::BodyFilter bf;
    JPH::ShapeFilter sf;
    auto& sys = physics.system();
    ch_->ExtendedUpdate(dt, swimming_ ? JPH::Vec3::sZero() : JPH::Vec3(0, -9.81f, 0), eus,
                        sys.GetDefaultBroadPhaseLayerFilter(Layers::MOVING), sys.GetDefaultLayerFilter(Layers::MOVING), bf, sf,
                        physics.temp());
    JPH::RVec3 p = ch_->GetPosition();
    pos_ = Vec3((float)p.GetX(), (float)p.GetY(), (float)p.GetZ());
    vel_ = fromJ(ch_->GetLinearVelocity());
    // safety net: never fall through the world (e.g. a terrain tile still loading)
    float g = terrain.height(pos_.x, pos_.z);
    if (pos_.y < g - 1.5f) teleport(Vec3(pos_.x, g + 0.5f, pos_.z));
    onGround_ = ch_->GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
    // landing / footsteps
    if (!onGround_) { airTime_ += dt; fallSpeed_ = std::max(fallSpeed_, -vel_.y); }
    if (onGround_ && !wasGround_ && airTime_ > 0.25f) landing_ = std::max(landing_, fallSpeed_);
    if (onGround_) { airTime_ = 0; fallSpeed_ = 0; }
    wasGround_ = onGround_;
    float hs = std::hypot(vel_.x, vel_.z);
    if (onGround_ && hs > 0.5f) {
        bob_ += hs * dt * 1.9f;
        stepDist_ += hs * dt;
        float stride = in.sprint ? 2.6f : 2.0f;
        if (stepDist_ > stride) { stepDist_ -= stride; ++steps_; }
    }
}

}  // namespace ag
