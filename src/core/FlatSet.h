// Open-addressing hash set / map for 64-bit keys (packed voxel coordinates).
// Much faster than std::unordered_set for the millions of lookups done by the
// structural-integrity search.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace ag {

// Pack signed voxel coordinates (each within +-2^20) into one 64-bit key.
inline uint64_t packVoxel(int x, int y, int z) {
    return ((uint64_t)(uint32_t)(x + (1 << 20)) & 0x1FFFFF) | (((uint64_t)(uint32_t)(y + (1 << 20)) & 0x1FFFFF) << 21) |
           (((uint64_t)(uint32_t)(z + (1 << 20)) & 0x1FFFFF) << 42);
}
inline void unpackVoxel(uint64_t k, int& x, int& y, int& z) {
    x = (int)(k & 0x1FFFFF) - (1 << 20);
    y = (int)((k >> 21) & 0x1FFFFF) - (1 << 20);
    z = (int)((k >> 42) & 0x1FFFFF) - (1 << 20);
}

inline uint64_t mixHash(uint64_t k) {
    k ^= k >> 33; k *= 0xff51afd7ed558ccdull; k ^= k >> 33; k *= 0xc4ceb9fe1a85ec53ull; k ^= k >> 33;
    return k;
}

template <class V>
class FlatMap {
public:
    static constexpr uint64_t kEmpty = ~0ull;
    explicit FlatMap(size_t cap = 1024) { reset(cap); }
    void reset(size_t cap) {
        size_t c = 16;
        while (c < cap * 2) c <<= 1;
        keys_.assign(c, kEmpty);
        vals_.assign(c, V{});
        size_ = 0;
        mask_ = c - 1;
    }
    void clear() { std::fill(keys_.begin(), keys_.end(), kEmpty); size_ = 0; }
    size_t size() const { return size_; }
    V* find(uint64_t k) {
        size_t i = mixHash(k) & mask_;
        for (;;) {
            if (keys_[i] == k) return &vals_[i];
            if (keys_[i] == kEmpty) return nullptr;
            i = (i + 1) & mask_;
        }
    }
    // Returns (value ref, inserted?)
    V& insert(uint64_t k, const V& v, bool* inserted = nullptr) {
        if ((size_ + 1) * 2 > keys_.size()) grow();
        size_t i = mixHash(k) & mask_;
        for (;;) {
            if (keys_[i] == k) { if (inserted) *inserted = false; return vals_[i]; }
            if (keys_[i] == kEmpty) {
                keys_[i] = k; vals_[i] = v; ++size_;
                if (inserted) *inserted = true;
                return vals_[i];
            }
            i = (i + 1) & mask_;
        }
    }
    template <class F> void forEach(F f) {
        for (size_t i = 0; i < keys_.size(); ++i)
            if (keys_[i] != kEmpty) f(keys_[i], vals_[i]);
    }

private:
    void grow() {
        std::vector<uint64_t> ok = std::move(keys_);
        std::vector<V> ov = std::move(vals_);
        reset(ok.size());
        for (size_t i = 0; i < ok.size(); ++i)
            if (ok[i] != kEmpty) insert(ok[i], ov[i]);
    }
    std::vector<uint64_t> keys_;
    std::vector<V> vals_;
    size_t size_ = 0, mask_ = 0;
};

}  // namespace ag
