// Water effects routed from the simulations to particles, sound and the camera:
// tsunami / flood fronts breaking on buildings (spray, foam, mist, a crash that shakes the
// camera when it is close and big) and waterfalls pouring out of breached tanks and walls.
#include <algorithm>
#include <cmath>

#include "audio/Audio.h"
#include "game/Game.h"
#include "game/WaterSim.h"

namespace ag {

void Game::updateWaterFx(float dt) {
    if (!sim_) return;
    WaterSim& ws = sim_->waterSim();
    waterCrashCooldown_ = std::max(0.0f, waterCrashCooldown_ - dt);
    for (const WaterImpact& im : ws.impacts()) {
        float spd = std::sqrt(im.flow.x * im.flow.x + im.flow.y * im.flow.y);
        Vec3 dir = spd > 0.1f ? Vec3(im.flow.x / spd, 0, im.flow.y / spd) : Vec3(1, 0, 0);
        float strength = std::clamp(im.pressureKPa / 25.0f, 0.3f, 3.0f);
        if (settings_.effects.effectiveDust() > 0) particles_.waveSpray(im.pos, dir, strength);
        float d = length(im.pos - camPos_);
        if (waterCrashCooldown_ <= 0.0f && d < 220.0f) {
            audio_->play(SND_WAVE_CRASH, im.pos, std::clamp(0.35f + strength * 0.25f, 0.3f, 1.0f), 0.85f + 0.3f / strength, SndCat::Effects, 14.0f);
            waterCrashCooldown_ = 0.35f;
        }
        // a big front close by is felt
        if (d < 45.0f) trauma_ = std::min(1.0f, trauma_ + 0.12f * strength * (1.0f - d / 45.0f) * settings_.gameplay.cameraShake / 100.0f);
    }
    ws.impacts().clear();
    // waterfalls from the 3D hose water
    const auto& falls = ws.voxelFluid().falls();
    float total = 0;
    Vec3 loud;
    float loudest = 0;
    for (size_t i = 0; i < falls.size(); ++i) {
        const FluidFall& f = falls[i];
        total += f.flow;
        if (settings_.effects.effectiveDust() > 0 && (i % 2 == (size_t)(frameNo_ & 1))) particles_.waterStream(f.top, f.land, f.flow);
        float l = f.flow / (1.0f + length(f.top - camPos_) * 0.1f);
        if (l > loudest) { loudest = l; loud = (f.top + f.land) * 0.5f; }
    }
    if (total > 0.05f) {
        if (!waterfallVoice_) waterfallVoice_ = audio_->loop(SND_WATERFALL_LOOP, loud, 0.0f, true, SndCat::Ambience, 6.0f);
        if (waterfallVoice_) audio_->setVoice(waterfallVoice_, loud, std::clamp(0.25f + total * 0.08f, 0.0f, 1.0f), 1.0f);
    } else if (waterfallVoice_) {
        audio_->stopVoice(waterfallVoice_, 1.0f);
        waterfallVoice_ = 0;
    }
    ++frameNo_;
}

}  // namespace ag
