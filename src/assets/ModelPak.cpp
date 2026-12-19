#include "assets/ModelPak.h"

#include <cstring>
#include <fstream>

#include "core/Log.h"
#include "miniz.h"

namespace ag {

namespace {

void xorDeobfuscate(std::vector<uint8_t>& buf, uint64_t assetHash) {
    uint64_t st = assetHash ^ 0xA6C49E217F5B3D19ull;
    size_t n = buf.size();
    for (size_t i = 0; i < n; ) {
        st += 0x9E3779B97F4A7C15ull;
        uint64_t z = st;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        z = z ^ (z >> 31);
        uint8_t kb[8];
        std::memcpy(kb, &z, 8);
        size_t rem = (n - i < 8) ? (n - i) : 8;
        for (size_t k = 0; k < rem; ++k) buf[i + k] ^= kb[k];
        i += rem;
    }
}

struct Reader {
    const uint8_t* p = nullptr;
    size_t sz = 0, off = 0;
    template <typename T>
    bool read(T& out) {
        if (off + sizeof(T) > sz) return false;
        std::memcpy(&out, p + off, sizeof(T));
        off += sizeof(T);
        return true;
    }
    bool readBytes(void* dst, size_t n) {
        if (off + n > sz) return false;
        if (n > 0) std::memcpy(dst, p + off, n);
        off += n;
        return true;
    }
    size_t remaining() const { return off <= sz ? (sz - off) : 0; }
};

int readMeshIntoBank(Reader& r, MeshBank& bank, const char* tag) {
    uint32_t vc = 0, ic = 0;
    if (!r.read(vc) || !r.read(ic)) return -1;
    if (vc == 0 || ic == 0) return -1;
    SmoothMesh sm;
    sm.name = tag;
    sm.v.resize(vc);
    sm.idx.resize(ic);
    if (!r.readBytes(sm.v.data(), (size_t)vc * sizeof(SmoothVertex))) return -1;
    if (!r.readBytes(sm.idx.data(), (size_t)ic * sizeof(uint32_t))) return -1;
    return bank.add(std::move(sm));
}

}  // namespace

uint64_t ModelPak::hashRole(const char* role) {
    uint64_t h = 0xcbf29ce484222325ull;
    if (!role) return h;
    for (const unsigned char* s = (const unsigned char*)role; *s; ++s) {
        h ^= (uint64_t)(*s);
        h *= 0x100000001b3ull;
    }
    return h;
}

bool ModelPak::load(const std::string& path, MeshBank& bank) {
    loaded_ = false;
    assets_.clear();
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        logf("modelpak: %s not found (using procedural fallback meshes)", path.c_str());
        return false;
    }
    f.seekg(0, std::ios::end);
    size_t fileSize = (size_t)f.tellg();
    f.seekg(0, std::ios::beg);
    if (fileSize < 16) return false;

    std::vector<uint8_t> raw(fileSize);
    f.read((char*)raw.data(), (std::streamsize)fileSize);
    if (!f) return false;

    Reader hr{raw.data(), raw.size(), 0};
    char magic[8] = {};
    uint32_t version = 0, count = 0;
    if (!hr.readBytes(magic, 8) || std::memcmp(magic, "AGMP0001", 8) != 0) {
        logf("modelpak: %s invalid magic", path.c_str());
        return false;
    }
    if (!hr.read(version) || !hr.read(count) || (version < 1 || version > 3)) {
        logf("modelpak: %s unsupported version %u", path.c_str(), version);
        return false;
    }

    struct TocEntry {
        uint64_t roleHash = 0, opaqueId = 0, offset = 0;
        uint32_t compSize = 0, rawSize = 0, crc = 0;
    };
    std::vector<TocEntry> toc(count);
    for (uint32_t i = 0; i < count; ++i) {
        if (!hr.read(toc[i].roleHash) || !hr.read(toc[i].opaqueId) || !hr.read(toc[i].offset) ||
            !hr.read(toc[i].compSize) || !hr.read(toc[i].rawSize) || !hr.read(toc[i].crc)) {
            logf("modelpak: truncated TOC in %s", path.c_str());
            return false;
        }
    }

    int okCount = 0;
    for (const TocEntry& e : toc) {
        if (e.offset + e.compSize > raw.size() || e.rawSize == 0 || e.rawSize > 64u * 1024u * 1024u) continue;
        std::vector<uint8_t> comp(raw.begin() + (ptrdiff_t)e.offset, raw.begin() + (ptrdiff_t)(e.offset + e.compSize));
        xorDeobfuscate(comp, e.roleHash);

        std::vector<uint8_t> payload(e.rawSize);
        mz_ulong dstLen = e.rawSize;
        if (mz_uncompress(payload.data(), &dstLen, comp.data(), (mz_ulong)comp.size()) != MZ_OK || dstLen != e.rawSize) {
            logf("modelpak: zlib decompress failed for opaque asset %016llx", (unsigned long long)e.opaqueId);
            continue;
        }
        uint32_t calcCrc = (uint32_t)mz_crc32(MZ_CRC32_INIT, payload.data(), payload.size());
        if (calcCrc != e.crc) {
            logf("modelpak: CRC mismatch for opaque asset %016llx", (unsigned long long)e.opaqueId);
            continue;
        }

        Reader pr{payload.data(), payload.size(), 0};
        CookedAsset a;
        a.roleHash = e.roleHash;
        a.opaqueId = e.opaqueId;
        uint32_t flags = 0, animCount = 0, proxyCount = 0, partCount = 0;
        if (!pr.read(a.bMin) || !pr.read(a.bMax) || !pr.read(flags) || !pr.read(animCount) ||
            !pr.read(proxyCount) || !pr.read(partCount)) {
            continue;
        }
        a.hasSkin = (flags & 1u) != 0;
        a.animCount = animCount;

        a.proxies.resize(proxyCount);
        for (uint32_t i = 0; i < proxyCount; ++i) pr.read(a.proxies[i]);

        a.parts.resize(partCount);
        for (uint32_t i = 0; i < partCount; ++i) {
            uint32_t tag = 0;
            pr.read(tag);
            a.parts[i].tag = (PartTag)tag;
            pr.read(a.parts[i].center);
            pr.read(a.parts[i].half);
        }

        for (uint32_t li = 0; li < 3; ++li) {
            a.lodMesh[li] = readMeshIntoBank(pr, bank, "pak_lod");
        }
        a.glassMesh = readMeshIntoBank(pr, bank, "pak_glass");

        // Optional v2 articulated vehicle sub-mesh trailer
        if (version >= 2 && pr.remaining() >= 4) {
            uint32_t artFlag = 0;
            if (pr.read(artFlag) && artFlag == 1u) {
                a.hasArticulated = true;
                a.chassisMesh = readMeshIntoBank(pr, bank, "pak_chassis");
                uint32_t wc = 0;
                pr.read(wc);
                a.wheels.reserve(wc);
                for (uint32_t wi = 0; wi < wc; ++wi) {
                    CookedWheel cw;
                    uint32_t frontFlag = 0;
                    pr.read(cw.center);
                    pr.read(cw.radius);
                    pr.read(frontFlag);
                    cw.isFront = (frontFlag != 0);
                    cw.mesh = readMeshIntoBank(pr, bank, "pak_wheel");
                    if (cw.mesh >= 0) a.wheels.push_back(cw);
                }
                uint32_t hasTurret = 0, hasPod = 0;
                pr.read(hasTurret);
                if (hasTurret) {
                    pr.read(a.turretPivot);
                    a.turretBaseMesh = readMeshIntoBank(pr, bank, "pak_turret");
                }
                pr.read(hasPod);
                if (hasPod) {
                    pr.read(a.podPivot);
                    a.launcherPodMesh = readMeshIntoBank(pr, bank, "pak_pod");
                }
                if (version >= 3 && pr.remaining() >= 4) {
                    uint32_t hasTubes = 0;
                    if (pr.read(hasTubes) && hasTubes == 1u) {
                        a.hasExactTubes = true;
                        pr.read(a.restPitchRad);
                        for (int ti = 0; ti < 40; ++ti) {
                            pr.read(a.tubeFront[ti]);
                            pr.read(a.tubeRear[ti]);
                            pr.read(a.tubeDir[ti]);
                        }
                    }
                }
            }
        }

        assets_[a.roleHash] = std::move(a);
        ++okCount;
    }

    loaded_ = (okCount > 0);
    logf("modelpak: loaded %d cooked asset(s) (v%u) from %s", okCount, version, path.c_str());
    return loaded_;
}

const CookedAsset* ModelPak::find(const char* role) const {
    return findHash(hashRole(role));
}

const CookedAsset* ModelPak::findHash(uint64_t roleHash) const {
    auto it = assets_.find(roleHash);
    return it == assets_.end() ? nullptr : &it->second;
}

}  // namespace ag
