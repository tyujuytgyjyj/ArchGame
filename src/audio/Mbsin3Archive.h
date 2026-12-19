// SINK MBSIN3 Encrypted External Audio Archive Loader
// Loads encrypted .mbsin3 audio packs (e.g. data/audio/f16_avionics.mbsin3)
// at runtime without embedding large audio assets into archgame.exe.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace ag {

class Mbsin3Archive {
public:
    // Loads and decrypts all tracks from an .mbsin3 file, resampling each to targetRate (Hz) mono float.
    bool load(const std::string& path, int targetRate);

    // Retrieves a decoded track by name (returns nullptr if missing).
    const std::vector<float>* find(const std::string& name) const;

    size_t count() const { return tracks_.size(); }

private:
    std::unordered_map<std::string, std::vector<float>> tracks_;
};

}  // namespace ag
