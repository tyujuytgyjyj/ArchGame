#include "WorldData.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "miniz.h"

namespace world {

namespace {

bool readFile(const std::string& path, std::vector<uint8_t>& out, std::string& err) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { err = "cannot open " + path; return false; }
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (sz < 0) { std::fclose(f); err = "cannot size " + path; return false; }
    out.resize((size_t)sz);
    size_t got = sz ? std::fread(out.data(), 1, (size_t)sz, f) : 0;
    std::fclose(f);
    if (got != (size_t)sz) { err = "short read " + path; return false; }
    return true;
}

// Little-endian bounds-checked reader (all target platforms are little-endian).
struct Reader {
    const uint8_t* p; size_t n; size_t pos = 0; bool ok = true;
    Reader(const uint8_t* d, size_t s) : p(d), n(s) {}
    explicit Reader(const std::vector<uint8_t>& v) : p(v.data()), n(v.size()) {}
    template <class T> T get() {
        T v{};
        if (pos + sizeof(T) > n) { ok = false; return v; }
        std::memcpy(&v, p + pos, sizeof(T));
        pos += sizeof(T);
        return v;
    }
    void skip(size_t k) { if (pos + k > n) ok = false; else pos += k; }
    std::string str(size_t k) {
        if (pos + k > n) { ok = false; return {}; }
        const char* s = (const char*)p + pos;
        size_t len = 0;
        while (len < k && s[len]) ++len;
        pos += k;
        return std::string(s, len);
    }
    bool magic(const char* m) {
        if (pos + 4 > n || std::memcmp(p + pos, m, 4) != 0) { ok = false; return false; }
        pos += 4;
        return true;
    }
    const uint8_t* here() const { return p + pos; }
    size_t left() const { return n - pos; }
};

struct HashTable {
    uint64_t w[kChunkVoxels];
    HashTable() {
        for (uint64_t i = 0; i < (uint64_t)kChunkVoxels; ++i) w[i] = (i * 2654435761ull + 97531ull) & 0xFFFFFFFFull;
    }
};
const HashTable& hashTable() { static HashTable t; return t; }

bool fail(std::string& err, const std::string& what) { err = what; return false; }

}  // namespace

// ------------------------------------------------------------------ helpers --
uint64_t chunkHash(const uint8_t* v) {
    const uint64_t* w = hashTable().w;
    uint64_t h = 0;
    for (int i = 0; i < kChunkVoxels; ++i) h += (uint64_t)v[i] * w[i];
    return h;
}

uint64_t chunkKey(int cx, int cy, int cz) {
    return (uint64_t)((int64_t)cx * 73856093ll) ^ (uint64_t)((int64_t)cy * 19349663ll) ^ (uint64_t)((int64_t)cz * 83492791ll);
}

bool rleDecode(const uint8_t* src, size_t srcSize, uint8_t* dst, size_t dstCount) {
    if (srcSize % 3 != 0) return false;
    size_t o = 0;
    for (size_t i = 0; i < srcSize; i += 3) {
        uint8_t v = src[i];
        size_t len = (size_t)src[i + 1] | ((size_t)src[i + 2] << 8);
        if (len == 0 || o + len > dstCount) return false;
        std::memset(dst + o, v, len);
        o += len;
    }
    return o == dstCount;
}

bool inflateZlib(const uint8_t* src, size_t srcSize, std::vector<uint8_t>& dst, size_t expectedSize) {
    dst.resize(expectedSize);
    mz_ulong outLen = (mz_ulong)expectedSize;
    int rc = mz_uncompress(dst.data(), &outLen, src, (mz_ulong)srcSize);
    return rc == MZ_OK && outLen == (mz_ulong)expectedSize;
}

// ------------------------------------------------------------------ terrain --
float Terrain::sampleHeight(int ix, int iz) const {
    ix = std::clamp(ix, 0, n - 1);
    iz = std::clamp(iz, 0, n - 1);
    return heights[(size_t)iz * n + ix] * heightScale + heightOffset;
}

float Terrain::heightAt(float x, float z) const {
    if (n < 2) return 0.0f;
    float fx = (x - originX) / spacing, fz = (z - originZ) / spacing;
    int ix = (int)std::floor(fx), iz = (int)std::floor(fz);
    float tx = std::clamp(fx - ix, 0.0f, 1.0f), tz = std::clamp(fz - iz, 0.0f, 1.0f);
    float a = sampleHeight(ix, iz) * (1 - tx) + sampleHeight(ix + 1, iz) * tx;
    float b = sampleHeight(ix, iz + 1) * (1 - tx) + sampleHeight(ix + 1, iz + 1) * tx;
    return a * (1 - tz) + b * tz;
}

uint8_t Terrain::surfaceAt(float x, float z) const {
    if (n < 1) return 0;
    int ix = std::clamp((int)std::lround((x - originX) / spacing), 0, n - 1);
    int iz = std::clamp((int)std::lround((z - originZ) / spacing), 0, n - 1);
    return surface[(size_t)iz * n + ix];
}

// ------------------------------------------------------------------ pak --
VoxelPak::~VoxelPak() { if (f_) std::fclose(f_); }

static bool seek64(std::FILE* f, uint64_t off) {
#ifdef _WIN32
    return _fseeki64(f, (long long)off, SEEK_SET) == 0;
#else
    return fseeko(f, (off_t)off, SEEK_SET) == 0;
#endif
}

bool VoxelPak::open(const std::string& path, std::string& err) {
    f_ = std::fopen(path.c_str(), "rb");
    if (!f_) return fail(err, "cannot open " + path);
    uint8_t hdr[40];
    if (std::fread(hdr, 1, 40, f_) != 40) return fail(err, "pak header truncated");
    Reader r(hdr, 40);
    if (!r.magic("ACVP")) return fail(err, "not a voxel pak");
    uint32_t ver = r.get<uint32_t>();
    voxelSize = r.get<float>();
    uint32_t chunk = r.get<uint32_t>(), rc = r.get<uint32_t>(), count = r.get<uint32_t>();
    uint64_t idxOff = r.get<uint64_t>();
    uint32_t compression = r.get<uint32_t>();
    if (ver != 2 || chunk != (uint32_t)kChunkDim || rc != (uint32_t)kRegionChunks || compression != 1)
        return fail(err, "unsupported pak layout (version/chunk/region/compression)");
    if (!(voxelSize >= 0.02f && voxelSize <= 1.0f)) {
        char buf[160];
        std::snprintf(buf, sizeof(buf), "pak voxelSize out of range (got %.4f m, expected 0.02..1.00 m)", voxelSize);
        return fail(err, buf);
    }
    gVoxelSize = voxelSize;
    std::vector<uint8_t> idx((size_t)count * 32);
    if (!seek64(f_, idxOff) || (count && std::fread(idx.data(), 1, idx.size(), f_) != idx.size()))
        return fail(err, "pak index truncated");
    Reader ir(idx);
    regions_.resize(count);
    for (auto& e : regions_) {
        e.rx = ir.get<int32_t>(); e.rz = ir.get<int32_t>(); e.offset = ir.get<uint64_t>();
        e.compSize = ir.get<uint32_t>(); e.rawSize = ir.get<uint32_t>();
        e.chunkCount = ir.get<uint32_t>(); e.solid = ir.get<uint32_t>();
    }
    return ir.ok || fail(err, "pak index corrupt");
}

int VoxelPak::findRegion(int rx, int rz) const {
    // index is sorted by (rz, rx)
    auto it = std::lower_bound(regions_.begin(), regions_.end(), std::make_pair(rz, rx),
                               [](const RegionInfo& a, const std::pair<int, int>& k) {
                                   return a.rz < k.first || (a.rz == k.first && a.rx < k.second);
                               });
    if (it != regions_.end() && it->rx == rx && it->rz == rz) return (int)(it - regions_.begin());
    return -1;
}

bool VoxelPak::loadRegion(const RegionInfo& ri, DecodedRegion& out, std::string& err) const {
    std::vector<uint8_t> comp(ri.compSize);
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (!f_ || !seek64(f_, ri.offset) || std::fread(comp.data(), 1, comp.size(), f_) != comp.size())
            return fail(err, "region read failed");
    }
    std::vector<uint8_t> raw;
    if (!inflateZlib(comp.data(), comp.size(), raw, ri.rawSize)) return fail(err, "region inflate failed");
    Reader r(raw);
    if (!r.magic("RGN1")) return fail(err, "bad region magic");
    out.rx = r.get<int32_t>(); out.rz = r.get<int32_t>();
    uint32_t count = r.get<uint32_t>();
    out.solid = r.get<uint32_t>();
    out.storedChecksum = r.get<uint64_t>();
    if (!r.ok || out.rx != ri.rx || out.rz != ri.rz || count != ri.chunkCount)
        return fail(err, "region header mismatch");
    out.chunks.resize(count);
    uint64_t sum = 0;
    uint32_t solidSum = 0;
    for (uint32_t i = 0; i < count; ++i) {
        Chunk& c = out.chunks[i];
        c.cx = r.get<int16_t>(); c.cy = r.get<int16_t>(); c.cz = r.get<int16_t>();
        uint16_t flags = r.get<uint16_t>();
        uint32_t off = r.get<uint32_t>(), size = r.get<uint32_t>();
        c.solid = r.get<uint32_t>();
        if (!r.ok || (size_t)off + size > raw.size()) return fail(err, "chunk table corrupt");
        if (flags & 1) {
            if (size != 1) return fail(err, "uniform chunk size");
            std::memset(c.v.data(), raw[off], kChunkVoxels);
        } else if (!rleDecode(raw.data() + off, size, c.v.data(), kChunkVoxels)) {
            return fail(err, "chunk RLE corrupt");
        }
        uint32_t solid = (uint32_t)(kChunkVoxels - std::count(c.v.begin(), c.v.end(), (uint8_t)0));
        if (solid != c.solid) return fail(err, "chunk solid count mismatch");
        solidSum += solid;
        sum += chunkHash(c.v.data()) ^ chunkKey(c.cx, c.cy, c.cz);
    }
    out.computedChecksum = sum;
    if (solidSum != out.solid) return fail(err, "region solid count mismatch");
    if (sum != out.storedChecksum) return fail(err, "region checksum mismatch");
    return true;
}

// ------------------------------------------------------------------ world --
const Poi* World::findPoi(const std::string& name) const {
    for (const auto& p : pois)
        if (p.name == name) return &p;
    return nullptr;
}

static bool loadMaterials(const std::string& path, World& w, std::string& err) {
    std::vector<uint8_t> d;
    if (!readFile(path, d, err)) return false;
    Reader r(d);
    if (!r.magic("ACMT")) return fail(err, "materials.bin: bad magic");
    uint32_t ver = r.get<uint32_t>(), nm = r.get<uint32_t>(), np = r.get<uint32_t>();
    if ((ver != 1 && ver != 2) || np != 256) return fail(err, "materials.bin: unsupported version");
    w.materialsVersion = ver;
    w.rawMaterialCount = nm;
    w.materials.resize(nm);
    for (auto& m : w.materials) {
        m.id = r.get<uint8_t>();
        m.name = r.str(23);
        m.density = r.get<float>(); m.hardness = r.get<float>(); m.strength = r.get<float>(); m.flammability = r.get<float>();
        m.soundClass = r.get<uint8_t>(); m.debris = r.get<uint8_t>();
        r.skip(2);
    }
    for (auto& p : w.palette) {
        p.material = r.get<uint8_t>(); p.r = r.get<uint8_t>(); p.g = r.get<uint8_t>(); p.b = r.get<uint8_t>();
        p.emissive = r.get<uint8_t>(); p.roughness = r.get<uint8_t>(); p.flags = r.get<uint8_t>();
        p.name = r.str(23);
        if (p.material >= nm) return fail(err, "materials.bin: palette references unknown material");
    }
    if (!r.ok) return fail(err, "materials.bin truncated");
    w.hasExtendedFurnitureMaterials = (nm >= MAT_COUNT);
    if (!w.hasExtendedFurnitureMaterials) extendFurnitureMaterials(w);
    return true;
}

void extendFurnitureMaterials(World& w) {
    if (w.materials.size() < 23) {
        w.materials.resize(23);
        w.materials[20] = {20, "crude_oil", 850.0f, 0.05f, 0.05f, 0.95f, 5, 0};
        w.materials[21] = {21, "pipe_steel", 3200.0f, 0.92f, 0.90f, 0.0f, 3, 4};
        w.materials[22] = {22, "flammable_fuel", 800.0f, 0.04f, 0.04f, 1.0f, 5, 0};
    }
    if (w.materials.size() < MAT_COUNT) {
        w.materials.resize(MAT_COUNT);
        w.materials[23] = {23, "wood_panel", 120.0f, 0.25f, 0.3f, 0.8f, 4, 3};
        w.materials[24] = {24, "steel_tube", 260.0f, 0.8f, 0.9f, 0.0f, 3, 4};
        w.materials[25] = {25, "foam_cushion", 45.0f, 0.03f, 0.03f, 0.9f, 5, 5};
        w.materials[26] = {26, "leather", 80.0f, 0.05f, 0.05f, 0.5f, 5, 5};
        w.materials[27] = {27, "ceramic", 320.0f, 0.35f, 0.25f, 0.0f, 1, 2};
        w.materials[28] = {28, "plastic_casing", 130.0f, 0.3f, 0.25f, 0.6f, 5, 1};
        w.materials[29] = {29, "paper_books", 420.0f, 0.05f, 0.08f, 1.0f, 5, 5};
        w.materials[30] = {30, "laminate", 230.0f, 0.35f, 0.3f, 0.5f, 4, 3};
        w.materials[31] = {31, "cardboard", 50.0f, 0.03f, 0.05f, 1.0f, 5, 0};
        w.materials[32] = {32, "textile_thin", 15.0f, 0.02f, 0.02f, 1.0f, 5, 5};
        w.materials[33] = {33, "plastic_thin", 40.0f, 0.25f, 0.2f, 0.6f, 5, 1};
    }
    if (w.palette[221].name.empty() || w.palette[221].name == "unused" || w.palette[221].material == 0) w.palette[221] = {23, 196, 156, 106, 0, 165, 0, "fp_oak"};
    if (w.palette[222].name.empty() || w.palette[222].name == "unused" || w.palette[222].material == 0) w.palette[222] = {23, 104, 70, 46, 0, 165, 0, "fp_walnut"};
    if (w.palette[223].name.empty() || w.palette[223].name == "unused" || w.palette[223].material == 0) w.palette[223] = {23, 238, 236, 230, 0, 165, 0, "fp_white"};
    if (w.palette[224].name.empty() || w.palette[224].name == "unused" || w.palette[224].material == 0) w.palette[224] = {23, 44, 42, 42, 0, 165, 0, "fp_black"};
    if (w.palette[225].name.empty() || w.palette[225].name == "unused" || w.palette[225].material == 0) w.palette[225] = {23, 150, 150, 148, 0, 165, 0, "fp_grey"};
    if (w.palette[226].name.empty() || w.palette[226].name == "unused" || w.palette[226].material == 0) w.palette[226] = {30, 232, 232, 228, 0, 89, 0, "lam_white"};
    if (w.palette[227].name.empty() || w.palette[227].name == "unused" || w.palette[227].material == 0) w.palette[227] = {30, 118, 122, 126, 0, 89, 0, "lam_grey"};
    if (w.palette[228].name.empty() || w.palette[228].name == "unused" || w.palette[228].material == 0) w.palette[228] = {30, 40, 42, 46, 0, 89, 0, "lam_black"};
    if (w.palette[229].name.empty() || w.palette[229].name == "unused" || w.palette[229].material == 0) w.palette[229] = {25, 132, 134, 140, 0, 242, 0, "up_grey"};
    if (w.palette[230].name.empty() || w.palette[230].name == "unused" || w.palette[230].material == 0) w.palette[230] = {25, 208, 192, 160, 0, 242, 0, "up_beige"};
    if (w.palette[231].name.empty() || w.palette[231].name == "unused" || w.palette[231].material == 0) w.palette[231] = {25, 38, 52, 92, 0, 242, 0, "up_navy"};
    if (w.palette[232].name.empty() || w.palette[232].name == "unused" || w.palette[232].material == 0) w.palette[232] = {25, 62, 64, 68, 0, 242, 0, "up_charcoal"};
    if (w.palette[233].name.empty() || w.palette[233].name == "unused" || w.palette[233].material == 0) w.palette[233] = {25, 112, 38, 50, 0, 242, 0, "up_burgundy"};
    if (w.palette[234].name.empty() || w.palette[234].name == "unused" || w.palette[234].material == 0) w.palette[234] = {25, 46, 118, 120, 0, 242, 0, "up_teal"};
    if (w.palette[235].name.empty() || w.palette[235].name == "unused" || w.palette[235].material == 0) w.palette[235] = {26, 110, 64, 38, 0, 140, 0, "lea_brown"};
    if (w.palette[236].name.empty() || w.palette[236].name == "unused" || w.palette[236].material == 0) w.palette[236] = {26, 30, 28, 28, 0, 140, 0, "lea_black"};
    if (w.palette[237].name.empty() || w.palette[237].name == "unused" || w.palette[237].material == 0) w.palette[237] = {27, 240, 240, 238, 0, 30, 0, "cer_white"};
    if (w.palette[238].name.empty() || w.palette[238].name == "unused" || w.palette[238].material == 0) w.palette[238] = {28, 30, 32, 36, 0, 127, 0, "pc_black"};
    if (w.palette[239].name.empty() || w.palette[239].name == "unused" || w.palette[239].material == 0) w.palette[239] = {28, 226, 228, 230, 0, 127, 0, "pc_white"};
    if (w.palette[240].name.empty() || w.palette[240].name == "unused" || w.palette[240].material == 0) w.palette[240] = {28, 120, 124, 130, 0, 127, 0, "pc_grey"};
    if (w.palette[241].name.empty() || w.palette[241].name == "unused" || w.palette[241].material == 0) w.palette[241] = {29, 150, 40, 40, 0, 229, 0, "bk_red"};
    if (w.palette[242].name.empty() || w.palette[242].name == "unused" || w.palette[242].material == 0) w.palette[242] = {29, 40, 64, 120, 0, 229, 0, "bk_blue"};
    if (w.palette[243].name.empty() || w.palette[243].name == "unused" || w.palette[243].material == 0) w.palette[243] = {29, 44, 100, 60, 0, 229, 0, "bk_green"};
    if (w.palette[244].name.empty() || w.palette[244].name == "unused" || w.palette[244].material == 0) w.palette[244] = {29, 110, 80, 50, 0, 229, 0, "bk_brown"};
    if (w.palette[245].name.empty() || w.palette[245].name == "unused" || w.palette[245].material == 0) w.palette[245] = {29, 224, 214, 190, 0, 229, 0, "bk_cream"};
    if (w.palette[246].name.empty() || w.palette[246].name == "unused" || w.palette[246].material == 0) w.palette[246] = {24, 150, 154, 160, 0, 102, 0, "tube_grey"};
    if (w.palette[247].name.empty() || w.palette[247].name == "unused" || w.palette[247].material == 0) w.palette[247] = {24, 56, 58, 64, 0, 102, 0, "tube_dark"};
    if (w.palette[248].name.empty() || w.palette[248].name == "unused" || w.palette[248].material == 0) w.palette[248] = {24, 220, 170, 40, 0, 102, 0, "tube_yellow"};
    if (w.palette[249].name.empty() || w.palette[249].name == "unused" || w.palette[249].material == 0) w.palette[249] = {31, 176, 136, 92, 0, 242, 0, "cb_brown"};
    if (w.palette[250].name.empty() || w.palette[250].name == "unused" || w.palette[250].material == 0) w.palette[250] = {32, 176, 52, 48, 0, 242, 0, "tx_red"};
    if (w.palette[251].name.empty() || w.palette[251].name == "unused" || w.palette[251].material == 0) w.palette[251] = {32, 52, 84, 150, 0, 242, 0, "tx_blue"};
    if (w.palette[252].name.empty() || w.palette[252].name == "unused" || w.palette[252].material == 0) w.palette[252] = {32, 232, 224, 204, 0, 242, 0, "tx_cream"};
    if (w.palette[253].name.empty() || w.palette[253].name == "unused" || w.palette[253].material == 0) w.palette[253] = {33, 232, 232, 230, 0, 140, 0, "pt_white"};
    if (w.palette[254].name.empty() || w.palette[254].name == "unused" || w.palette[254].material == 0) w.palette[254] = {33, 34, 36, 40, 0, 140, 0, "pt_black"};
    if (w.palette[255].name.empty() || w.palette[255].name == "unused" || w.palette[255].material == 0) w.palette[255] = {4, 200, 214, 222, 0, 5, 0, "mirror"};
    w.hasExtendedFurnitureMaterials = true;
}

static bool loadTerrain(const std::string& path, Terrain& t, std::string& err) {
    std::vector<uint8_t> d;
    if (!readFile(path, d, err)) return false;
    Reader r(d);
    if (!r.magic("ACTR")) return fail(err, "terrain.bin: bad magic");
    uint32_t ver = r.get<uint32_t>();
    t.n = (int)r.get<uint32_t>();
    t.spacing = r.get<float>(); t.originX = r.get<float>(); t.originZ = r.get<float>();
    t.heightScale = r.get<float>(); t.heightOffset = r.get<float>();
    uint32_t comp = r.get<uint32_t>(), hz = r.get<uint32_t>(), sz = r.get<uint32_t>();
    t.seaLevel = r.get<float>();
    if (ver != 2 || comp != 1 || t.n < 2 || r.left() < (size_t)hz + sz) return fail(err, "terrain.bin: bad header");
    size_t cells = (size_t)t.n * t.n;
    std::vector<uint8_t> tmp;
    if (!inflateZlib(r.here(), hz, tmp, cells * 2)) return fail(err, "terrain.bin: heights inflate failed");
    t.heights.resize(cells);
    std::memcpy(t.heights.data(), tmp.data(), cells * 2);
    r.skip(hz);
    if (!inflateZlib(r.here(), sz, t.surface, cells)) return fail(err, "terrain.bin: surface inflate failed");
    return true;
}

static bool loadRoads(const std::string& path, World& w, std::string& err) {
    std::vector<uint8_t> d;
    if (!readFile(path, d, err)) return false;
    Reader r(d);
    if (!r.magic("ACRD")) return fail(err, "roads.bin: bad magic");
    uint32_t ver = r.get<uint32_t>(), nr = r.get<uint32_t>(), np = r.get<uint32_t>(), ni = r.get<uint32_t>(), npad = r.get<uint32_t>();
    if (ver != 1) return fail(err, "roads.bin: unsupported version");
    w.roads.resize(nr);
    for (auto& x : w.roads) {
        x.id = r.get<uint32_t>(); x.kind = r.get<uint8_t>(); x.axis = r.get<uint8_t>(); r.skip(2);
        x.width = r.get<float>(); x.sidewalk = r.get<float>(); x.firstPoint = r.get<uint32_t>(); x.pointCount = r.get<uint32_t>();
    }
    w.roadPoints.resize(np);
    for (auto& p : w.roadPoints) { p.x = r.get<float>(); p.y = r.get<float>(); p.z = r.get<float>(); p.flags = r.get<uint32_t>(); }
    w.intersections.resize(ni);
    for (auto& i : w.intersections) {
        i.x = r.get<float>(); i.y = r.get<float>(); i.z = r.get<float>(); i.sizeX = r.get<float>(); i.sizeZ = r.get<float>();
        i.roadA = r.get<uint32_t>(); i.roadB = r.get<uint32_t>();
    }
    w.pads.resize(npad);
    for (auto& p : w.pads) {
        p.kind = r.get<uint8_t>(); r.skip(3);
        p.x0 = r.get<float>(); p.z0 = r.get<float>(); p.x1 = r.get<float>(); p.z1 = r.get<float>(); p.y = r.get<float>();
    }
    for (const auto& x : w.roads)
        if ((size_t)x.firstPoint + x.pointCount > w.roadPoints.size()) return fail(err, "roads.bin: point range");
    return r.ok || fail(err, "roads.bin truncated");
}

static bool loadBuildings(const std::string& path, World& w, std::string& err) {
    std::vector<uint8_t> d;
    if (!readFile(path, d, err)) return false;
    Reader r(d);
    if (!r.magic("ACBL")) return fail(err, "buildings.bin: bad magic");
    uint32_t ver = r.get<uint32_t>(), nb = r.get<uint32_t>(), nl = r.get<uint32_t>();
    if (ver != 1) return fail(err, "buildings.bin: unsupported version");
    w.buildings.resize(nb);
    for (auto& b : w.buildings) {
        b.id = r.get<uint32_t>(); b.kind = r.get<uint8_t>(); b.zone = r.get<uint8_t>(); b.front = r.get<uint8_t>(); b.floors = r.get<uint8_t>();
        for (int k = 0; k < 3; ++k) b.origin[k] = r.get<int32_t>();
        for (int k = 0; k < 3; ++k) b.aabbMin[k] = r.get<int32_t>();
        for (int k = 0; k < 3; ++k) b.aabbMax[k] = r.get<int32_t>();
        b.x0 = r.get<float>(); b.z0 = r.get<float>(); b.x1 = r.get<float>(); b.z1 = r.get<float>();
        b.baseY = r.get<float>(); b.foundY = r.get<float>(); b.topY = r.get<float>();
        b.lodFirst = r.get<uint32_t>(); b.lodCount = r.get<uint16_t>(); b.flags = r.get<uint16_t>();
        if (b.kind >= BK_COUNT) return fail(err, "buildings.bin: unknown kind");
    }
    w.lodBoxes.resize(nl);
    for (auto& l : w.lodBoxes) {
        for (int k = 0; k < 3; ++k) l.min[k] = r.get<float>();
        for (int k = 0; k < 3; ++k) l.max[k] = r.get<float>();
        l.palette = r.get<uint8_t>(); l.glassPct = r.get<uint8_t>(); l.buildingLow16 = r.get<uint16_t>();
    }
    for (const auto& b : w.buildings)
        if ((size_t)b.lodFirst + b.lodCount > w.lodBoxes.size()) return fail(err, "buildings.bin: lod range");
    return r.ok || fail(err, "buildings.bin truncated");
}

static bool loadProps(const std::string& path, World& w, std::string& err) {
    std::vector<uint8_t> d;
    if (!readFile(path, d, err)) return false;
    Reader r(d);
    if (!r.magic("ACPR")) return fail(err, "props.bin: bad magic");
    uint32_t ver = r.get<uint32_t>(), nt = r.get<uint32_t>(), ni = r.get<uint32_t>();
    if (ver != 1) return fail(err, "props.bin: unsupported version");
    w.propTemplates.resize(nt);
    for (auto& t : w.propTemplates) {
        t.name = r.str(32);
        t.voxelSize = r.get<float>();
        t.sx = r.get<uint16_t>(); t.sy = r.get<uint16_t>(); t.sz = r.get<uint16_t>(); t.flags = r.get<uint16_t>();
        t.pivotX = r.get<float>(); t.pivotZ = r.get<float>();
        t.solid = r.get<uint32_t>();
        uint32_t rle = r.get<uint32_t>();
        if (!r.ok || r.left() < rle) return fail(err, "props.bin: template truncated");
        t.voxels.resize((size_t)t.sx * t.sy * t.sz);
        if (!rleDecode(r.here(), rle, t.voxels.data(), t.voxels.size())) return fail(err, "props.bin: template RLE: " + t.name);
        r.skip(rle);
        uint32_t solid = (uint32_t)(t.voxels.size() - std::count(t.voxels.begin(), t.voxels.end(), (uint8_t)0));
        if (solid != t.solid) return fail(err, "props.bin: template solid mismatch: " + t.name);
    }
    w.props.resize(ni);
    for (auto& p : w.props) {
        p.templateId = r.get<uint16_t>(); p.flags = r.get<uint16_t>();
        p.x = r.get<float>(); p.y = r.get<float>(); p.z = r.get<float>(); p.yaw = r.get<float>(); p.seed = r.get<uint32_t>();
        if (p.templateId >= nt) return fail(err, "props.bin: instance template out of range");
    }
    return r.ok || fail(err, "props.bin truncated");
}

bool loadPropTemplates(const std::string& path, std::vector<PropTemplate>& out, std::string& err) {
    World tmp;
    if (!loadProps(path, tmp, err)) return false;
    out = std::move(tmp.propTemplates);
    return true;
}

static bool loadScatter(const std::string& path, World& w, std::string& err) {
    std::vector<uint8_t> d;
    if (!readFile(path, d, err)) return false;
    Reader r(d);
    if (!r.magic("ACSC")) return fail(err, "scatter.bin: bad magic");
    uint32_t ver = r.get<uint32_t>(), n = r.get<uint32_t>();
    if (ver != 1) return fail(err, "scatter.bin: unsupported version");
    w.scatter.resize(n);
    for (auto& s : w.scatter) {
        s.type = r.get<uint8_t>(); r.skip(3);
        s.x = r.get<float>(); s.y = r.get<float>(); s.z = r.get<float>(); s.yaw = r.get<float>(); s.scale = r.get<float>();
    }
    return r.ok || fail(err, "scatter.bin truncated");
}

static bool loadPois(const std::string& path, World& w, std::string& err) {
    std::vector<uint8_t> d;
    if (!readFile(path, d, err)) return false;
    Reader r(d);
    if (!r.magic("ACPO")) return fail(err, "poi.bin: bad magic");
    uint32_t ver = r.get<uint32_t>(), np = r.get<uint32_t>(), ns = r.get<uint32_t>();
    if (ver != 1) return fail(err, "poi.bin: unsupported version");
    w.pois.resize(np);
    for (auto& p : w.pois) { p.name = r.str(32); p.x = r.get<float>(); p.y = r.get<float>(); p.z = r.get<float>(); p.yaw = r.get<float>(); }
    w.missionSites.resize(ns);
    for (auto& s : w.missionSites) {
        s.zone = r.get<uint8_t>(); r.skip(3); s.building = r.get<uint32_t>();
        s.x = r.get<float>(); s.y = r.get<float>(); s.z = r.get<float>();
    }
    return r.ok || fail(err, "poi.bin truncated");
}

static bool loadManifest(const std::string& path, Manifest& m, std::string& err) {
    std::vector<uint8_t> d;
    if (!readFile(path, d, err)) return false;
    Reader r(d);
    if (!r.magic("ACWM")) return fail(err, "world.manifest: bad magic");
    m.version = r.get<uint32_t>(); m.seed = r.get<uint32_t>(); m.voxelSize = r.get<float>();
    m.chunkDim = r.get<uint32_t>(); m.regionChunks = r.get<uint32_t>(); m.seaLevel = r.get<float>();
    m.buildings = r.get<uint32_t>(); m.regions = r.get<uint32_t>(); m.chunks = r.get<uint32_t>();
    m.solidVoxels = r.get<uint64_t>(); r.skip(8);
    m.propTemplates = r.get<uint32_t>(); m.propInstances = r.get<uint32_t>();
    m.generator = r.str(32);
    if (m.version != 1) return fail(err, "world.manifest: unsupported version");
    return r.ok || fail(err, "world.manifest truncated");
}

bool loadWorld(const std::string& dir, World& w, std::string& err) {
    w.dir = dir;
    auto p = [&](const char* f) { return dir + "/" + f; };
    if (!loadManifest(p("world.manifest"), w.manifest, err)) return false;
    if (!loadMaterials(p("materials.bin"), w, err)) return false;
    if (!loadTerrain(p("terrain.bin"), w.terrain, err)) return false;
    if (!loadRoads(p("roads.bin"), w, err)) return false;
    if (!loadBuildings(p("buildings.bin"), w, err)) return false;
    if (!loadProps(p("props.bin"), w, err)) return false;
    if (!loadScatter(p("scatter.bin"), w, err)) return false;
    if (!loadPois(p("poi.bin"), w, err)) return false;
    if (!w.pak.open(p("voxels.pak"), err)) return false;
    if (w.manifest.buildings != w.buildings.size() || w.manifest.regions != w.pak.regions().size() ||
        w.manifest.propInstances != w.props.size() || w.manifest.propTemplates != w.propTemplates.size())
        return fail(err, "world.manifest counts do not match the data files");
    return true;
}

}  // namespace world
