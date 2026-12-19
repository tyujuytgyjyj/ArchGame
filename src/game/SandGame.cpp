// Game-side sand glue: shells / pebbles / seaweed that react to feet and blasts, and saving the
// persistent world state (sand tracks + moved scatter) to world_save/.
#include <cmath>
#include <filesystem>
#include <fstream>

#include "core/Log.h"
#include "game/Game.h"

namespace ag {

void Game::pressScatter(float x, float z, float dirX, float dirZ, float radius, bool kick) {
    if (!sim_) return;
    const auto& sc = sim_->data().scatter;
    int c0x = (int)std::floor((x - radius) / 64.0f), c1x = (int)std::floor((x + radius) / 64.0f);
    int c0z = (int)std::floor((z - radius) / 64.0f), c1z = (int)std::floor((z + radius) / 64.0f);
    for (int cz = c0z; cz <= c1z; ++cz)
        for (int cx = c0x; cx <= c1x; ++cx) {
            auto it = scatterGrid_.find(packVoxel(cx, 0, cz));
            if (it == scatterGrid_.end()) continue;
            for (uint32_t idx : it->second) {
                const auto& s = sc[idx];
                if (s.type > 3) continue;   // flowers, grass and rocks do not move
                ScatterState& st = scatterState_[idx];
                float px = s.x + st.dx, pz = s.z + st.dz;
                float d = std::hypot(px - x, pz - z);
                if (d > radius) {
                    if (st.dx == 0 && st.dz == 0 && st.tilt == 0 && st.sink == 0) scatterState_.erase(idx);
                    continue;
                }
                float k = 1.0f - d / radius;
                if (kick) {
                    // kicked along the walking direction (or away from a blast centre)
                    float ax = dirX, az = dirZ;
                    if (ax == 0 && az == 0) { ax = px - x; az = pz - z; float l = std::hypot(ax, az); if (l > 1e-3f) { ax /= l; az /= l; } }
                    float push = (0.05f + 0.12f * k) * (s.type == 3 ? 0.3f : 1.0f);
                    st.dx += ax * push + rng_.range(-0.03f, 0.03f);
                    st.dz += az * push + rng_.range(-0.03f, 0.03f);
                    st.dyaw += rng_.range(-1.2f, 1.2f) * k;
                    st.tilt = rng_.range(-0.6f, 0.6f) * k;
                    st.sink = std::max(0.0f, st.sink - 0.01f);
                } else {
                    // stepped on: pressed into the sand and tipped a little
                    st.sink = std::min(0.03f, st.sink + 0.012f * k);
                    st.tilt = std::clamp(st.tilt + rng_.range(-0.25f, 0.25f) * k, -0.5f, 0.5f);
                }
                scatterDirty_ = true;
            }
        }
}

void Game::loadScatterState() {
    scatterState_.clear();
    std::string sp = (activeMap_.saveDir.empty() ? "world_save" : activeMap_.saveDir) + "/scatter.bin";
    std::ifstream f(sp, std::ios::binary);
    if (!f) return;
    char magic[4];
    uint32_t n = 0;
    f.read(magic, 4);
    f.read((char*)&n, 4);
    if (!f || std::string(magic, 4) != "AGSC") return;
    size_t total = sim_ ? sim_->data().scatter.size() : 0;
    for (uint32_t i = 0; i < n && f; ++i) {
        uint32_t idx;
        ScatterState s;
        f.read((char*)&idx, 4);
        f.read((char*)&s, sizeof(s));
        if (f && idx < total) scatterState_[idx] = s;
    }
    logf("sand: %zu moved beach objects restored", scatterState_.size());
}

void Game::saveScatterState() {
    scatterSaved_ = time_;
    if (!scatterDirty_) return;
    std::error_code ec;
    std::string sd = activeMap_.saveDir.empty() ? "world_save" : activeMap_.saveDir;
    std::filesystem::create_directories(sd, ec);
    std::ofstream f(sd + "/scatter.bin", std::ios::binary | std::ios::trunc);
    if (!f) { logf("sand: cannot write %s/scatter.bin", sd.c_str()); return; }
    uint32_t n = (uint32_t)scatterState_.size();
    f.write("AGSC", 4);
    f.write((const char*)&n, 4);
    for (const auto& kv : scatterState_) {
        f.write((const char*)&kv.first, 4);
        f.write((const char*)&kv.second, sizeof(ScatterState));
    }
    scatterDirty_ = false;
}

void Game::saveWaterState() {
    waterSaved_ = time_;
    if (!sim_) return;
    std::string mapSaveDir = activeMap_.saveDir.empty() ? (saveRoot_ + "/" + (activeMap_.id.empty() ? "coastal_city" : activeMap_.id)) : activeMap_.saveDir;
    std::string wp = mapSaveDir + "/water_state.bin";
    if (sim_->waterSim().hasRenderableWater()) {
        sim_->waterSim().saveState(wp);
    }
}

void Game::loadWaterState() {
    if (!sim_) return;
    std::string mapSaveDir = activeMap_.saveDir.empty() ? (saveRoot_ + "/" + (activeMap_.id.empty() ? "coastal_city" : activeMap_.id)) : activeMap_.saveDir;
    sim_->waterSim().loadState(mapSaveDir + "/water_state.bin", sim_->voxels(), sim_->terrain());
}

void Game::saveWorldState() {
    if (!sim_ || state_ == GameState::Loading || trailerCamOn_) return;
    if (sand_) sand_->saveAll();
    saveScatterState();
    saveWaterState();
    {
        std::string mapSaveDir = activeMap_.saveDir.empty() ? (saveRoot_ + "/" + (activeMap_.id.empty() ? "coastal_city" : activeMap_.id)) : activeMap_.saveDir;
        interiors_.saveDeltas(mapSaveDir + "/interiors.bin");
    }
}

}  // namespace ag
