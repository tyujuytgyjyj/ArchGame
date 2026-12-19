#include "audio/Mbsin3Archive.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

#include "core/Log.h"

namespace ag {

namespace {

constexpr uint32_t kKeyA = 0xA5C39E37u;
constexpr uint32_t kKeyB = 0x7F4A7C15u;

#pragma pack(push, 1)
struct Mbsin3Header {
    char magic[8];
    uint32_t version;
    uint32_t flags;
    uint32_t entryCount;
    uint32_t masterSeed;
};

struct Mbsin3Entry {
    char name[32];
    uint32_t dataOffset;
    uint32_t dataSize;
    uint32_t sampleRate;
    uint32_t sampleCount;
    uint32_t entryNonce;
    uint32_t checksum;
    uint32_t reserved[2];
};
#pragma pack(pop)

static_assert(sizeof(Mbsin3Header) == 24, "Mbsin3Header size mismatch");
static_assert(sizeof(Mbsin3Entry) == 64, "Mbsin3Entry size mismatch");

uint32_t fnv1a32(const uint8_t* data, size_t n) {
    uint32_t h = 0x811C9DC5u;
    for (size_t i = 0; i < n; ++i) {
        h ^= data[i];
        h *= 0x01000193u;
    }
    return h;
}

void mbsin3Decrypt(std::vector<uint8_t>& buf, uint32_t masterSeed, uint32_t nonce, uint32_t idx) {
    uint64_t lo = (uint64_t)(masterSeed ^ kKeyA);
    uint64_t hi = (uint64_t)(nonce ^ kKeyB ^ (idx * 0x9E3779B9u));
    uint64_t state = lo | (hi << 32);
    size_t i = 0;
    const size_t n = buf.size();
    while (i < n) {
        state += 0x9E3779B97F4A7C15ull;
        uint64_t z = state;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        z = z ^ (z >> 31);
        for (int b = 0; b < 8 && i < n; ++b, ++i) {
            buf[i] ^= (uint8_t)((z >> (b * 8)) & 0xFFu);
        }
    }
}

std::vector<float> pcm16ToResampledFloat(const uint8_t* pcm, uint32_t sampleCount, uint32_t srcRate, int dstRate) {
    if (sampleCount == 0 || srcRate == 0 || dstRate <= 0) return {};
    const auto* s16 = reinterpret_cast<const int16_t*>(pcm);
    if ((int)srcRate == dstRate) {
        std::vector<float> out(sampleCount);
        for (uint32_t i = 0; i < sampleCount; ++i) out[i] = s16[i] * (1.0f / 32768.0f);
        return out;
    }
    double ratio = (double)srcRate / (double)dstRate;
    size_t dstCount = std::max<size_t>(1, (size_t)((double)sampleCount / ratio));
    std::vector<float> out(dstCount);
    for (size_t i = 0; i < dstCount; ++i) {
        double pos = (double)i * ratio;
        size_t i0 = (size_t)pos;
        if (i0 >= sampleCount) i0 = sampleCount - 1;
        size_t i1 = std::min<size_t>(i0 + 1, sampleCount - 1);
        float frac = (float)(pos - (double)i0);
        float a = s16[i0] * (1.0f / 32768.0f);
        float b = s16[i1] * (1.0f / 32768.0f);
        out[i] = a + (b - a) * frac;
    }
    return out;
}

}  // namespace

bool Mbsin3Archive::load(const std::string& path, int targetRate) {
    tracks_.clear();
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    std::streamsize sz = f.tellg();
    if (sz < (std::streamsize)sizeof(Mbsin3Header)) return false;
    f.seekg(0, std::ios::beg);

    Mbsin3Header hdr{};
    if (!f.read(reinterpret_cast<char*>(&hdr), sizeof(hdr))) return false;
    if (std::memcmp(hdr.magic, "MBSIN3\0\0", 8) != 0 || hdr.version != 1) {
        logf("mbsin3: invalid header in %s", path.c_str());
        return false;
    }
    if (hdr.entryCount == 0 || hdr.entryCount > 4096) return false;

    std::vector<Mbsin3Entry> entries(hdr.entryCount);
    if (!f.read(reinterpret_cast<char*>(entries.data()), (std::streamsize)(entries.size() * sizeof(Mbsin3Entry)))) {
        return false;
    }

    int loaded = 0;
    for (uint32_t i = 0; i < hdr.entryCount; ++i) {
        const Mbsin3Entry& e = entries[i];
        if ((uint64_t)e.dataOffset + (uint64_t)e.dataSize > (uint64_t)sz) continue;
        if (e.dataSize < e.sampleCount * 2u) continue;

        std::vector<uint8_t> raw(e.dataSize);
        f.seekg((std::streamoff)e.dataOffset, std::ios::beg);
        if (!f.read(reinterpret_cast<char*>(raw.data()), (std::streamsize)e.dataSize)) continue;

        if (hdr.flags & 1u) {
            mbsin3Decrypt(raw, hdr.masterSeed, e.entryNonce, i);
        }
        if (fnv1a32(raw.data(), raw.size()) != e.checksum) {
            logf("mbsin3: checksum mismatch on track '%.*s'", 32, e.name);
            continue;
        }

        std::string key(e.name, strnlen(e.name, 32));
        tracks_[key] = pcm16ToResampledFloat(raw.data(), e.sampleCount, e.sampleRate, targetRate);
        ++loaded;
    }
    logf("mbsin3: loaded %d/%u encrypted tracks from %s", loaded, hdr.entryCount, path.c_str());
    return loaded > 0;
}

const std::vector<float>* Mbsin3Archive::find(const std::string& name) const {
    auto it = tracks_.find(name);
    return it != tracks_.end() ? &it->second : nullptr;
}

}  // namespace ag
