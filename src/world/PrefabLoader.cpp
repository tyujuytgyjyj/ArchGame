#include "world/PrefabLoader.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace world {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr uint64_t kMaxPrefabVoxels = 512ull * 1024ull * 1024ull; // 512M voxels safety cap (giant cranes/barges)

template <typename T>
T readLE(const uint8_t* p) {
    T v{};
    std::memcpy(&v, p, sizeof(T));
    return v;
}

bool readFileBytes(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    auto sz = f.tellg();
    if (sz < 0) return false;
    out.resize((size_t)sz);
    f.seekg(0, std::ios::beg);
    if (sz > 0 && !f.read(reinterpret_cast<char*>(out.data()), sz)) return false;
    return true;
}

bool hasParentTraversal(const std::string& rel) {
    std::filesystem::path p(rel);
    for (const auto& part : p) {
        if (part == "..") return true;
    }
    return false;
}

// ---------------------------------------------------------------- minimal JSON
struct JVal {
    enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
    bool b = false;
    double n = 0.0;
    std::string s;
    std::vector<JVal> arr;
    std::vector<std::pair<std::string, JVal>> obj;

    const JVal* get(const char* key) const {
        if (type != Obj) return nullptr;
        for (const auto& kv : obj) {
            if (kv.first == key) return &kv.second;
        }
        return nullptr;
    }
};

class JParser {
public:
    explicit JParser(const std::string& src) : s_(src) {}
    bool parse(JVal& out, std::string& err) {
        skipWs();
        if (!parseVal(out, err, 0)) return false;
        skipWs();
        if (i_ != s_.size()) {
            err = "trailing characters after JSON root";
            return false;
        }
        return true;
    }
private:
    const std::string& s_;
    size_t i_ = 0;

    void skipWs() {
        while (i_ < s_.size() && (unsigned char)s_[i_] <= ' ') ++i_;
    }

    bool parseStr(std::string& out, std::string& err) {
        if (i_ >= s_.size() || s_[i_] != '"') { err = "expected string"; return false; }
        ++i_;
        out.clear();
        while (i_ < s_.size()) {
            char c = s_[i_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (i_ >= s_.size()) { err = "unterminated escape"; return false; }
                char e = s_[i_++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u':
                        if (i_ + 4 > s_.size()) { err = "bad unicode escape"; return false; }
                        i_ += 4;
                        out.push_back('?');
                        break;
                    default: err = "invalid escape"; return false;
                }
            } else {
                out.push_back(c);
            }
        }
        err = "unterminated string";
        return false;
    }

    bool parseNum(double& out, std::string& err) {
        const char* start = s_.c_str() + i_;
        char* end = nullptr;
        out = std::strtod(start, &end);
        if (end == start || !std::isfinite(out)) { err = "invalid number"; return false; }
        i_ = (size_t)(end - s_.c_str());
        return true;
    }

    bool parseVal(JVal& out, std::string& err, int depth) {
        if (depth > 32) { err = "JSON nesting too deep"; return false; }
        skipWs();
        if (i_ >= s_.size()) { err = "unexpected EOF"; return false; }
        char c = s_[i_];
        if (c == '{') {
            ++i_;
            out.type = JVal::Obj;
            skipWs();
            if (i_ < s_.size() && s_[i_] == '}') { ++i_; return true; }
            while (true) {
                skipWs();
                std::string k;
                if (!parseStr(k, err)) return false;
                skipWs();
                if (i_ >= s_.size() || s_[i_] != ':') { err = "expected ':'"; return false; }
                ++i_;
                JVal v;
                if (!parseVal(v, err, depth + 1)) return false;
                out.obj.emplace_back(std::move(k), std::move(v));
                skipWs();
                if (i_ >= s_.size()) { err = "unterminated object"; return false; }
                if (s_[i_] == '}') { ++i_; return true; }
                if (s_[i_] != ',') { err = "expected ',' in object"; return false; }
                ++i_;
            }
        }
        if (c == '[') {
            ++i_;
            out.type = JVal::Arr;
            skipWs();
            if (i_ < s_.size() && s_[i_] == ']') { ++i_; return true; }
            while (true) {
                JVal v;
                if (!parseVal(v, err, depth + 1)) return false;
                out.arr.push_back(std::move(v));
                skipWs();
                if (i_ >= s_.size()) { err = "unterminated array"; return false; }
                if (s_[i_] == ']') { ++i_; return true; }
                if (s_[i_] != ',') { err = "expected ',' in array"; return false; }
                ++i_;
            }
        }
        if (c == '"') {
            out.type = JVal::Str;
            return parseStr(out.s, err);
        }
        if (s_.compare(i_, 4, "true") == 0) { out.type = JVal::Bool; out.b = true; i_ += 4; return true; }
        if (s_.compare(i_, 5, "false") == 0) { out.type = JVal::Bool; out.b = false; i_ += 5; return true; }
        if (s_.compare(i_, 4, "null") == 0) { out.type = JVal::Null; i_ += 4; return true; }
        if (c == '-' || std::isdigit((unsigned char)c)) {
            out.type = JVal::Num;
            return parseNum(out.n, err);
        }
        err = "unexpected token in JSON";
        return false;
    }
};

}  // namespace

bool loadAgvoxFile(const std::string& filePath,
                   const std::string& assetId,
                   PropTemplate& outTmpl,
                   float& outPivotY,
                   std::string& err) {
    std::vector<uint8_t> buf;
    if (!readFileBytes(filePath, buf)) {
        err = "cannot open .agvox file: " + filePath;
        return false;
    }
    constexpr size_t kHdr = 38;
    if (buf.size() < kHdr) {
        err = "truncated .agvox header: " + filePath;
        return false;
    }
    if (std::memcmp(buf.data(), "AGVX", 4) != 0) {
        err = "invalid .agvox magic (expected AGVX): " + filePath;
        return false;
    }
    uint32_t version = readLE<uint32_t>(buf.data() + 4);
    if (version != 1) {
        err = "unsupported .agvox version: " + std::to_string(version);
        return false;
    }
    float voxelSize = readLE<float>(buf.data() + 8);
    uint16_t sx = readLE<uint16_t>(buf.data() + 12);
    uint16_t sy = readLE<uint16_t>(buf.data() + 14);
    uint16_t sz = readLE<uint16_t>(buf.data() + 16);
    float pivotX = readLE<float>(buf.data() + 18);
    float pivotY = readLE<float>(buf.data() + 22);
    float pivotZ = readLE<float>(buf.data() + 26);
    uint32_t solidCount = readLE<uint32_t>(buf.data() + 30);
    uint32_t rleLen = readLE<uint32_t>(buf.data() + 34);

    if (!(voxelSize >= 0.02f && voxelSize <= 1.00f)) {
        err = "agvox voxel_size out of range [0.02..1.00]";
        return false;
    }
    if (sx == 0 || sy == 0 || sz == 0) {
        err = "agvox zero dimension";
        return false;
    }
    uint64_t total = (uint64_t)sx * (uint64_t)sy * (uint64_t)sz;
    if (total > kMaxPrefabVoxels) {
        err = "agvox exceeds voxel safety limit (" + std::to_string(sx) + "x" +
              std::to_string(sy) + "x" + std::to_string(sz) + " = " + std::to_string(total) + " vox)";
        return false;
    }

    std::vector<uint8_t> voxels;
    voxels.assign((size_t)total, 0);
    const uint8_t* payload = buf.data() + kHdr;
    const size_t avail = buf.size() - kHdr;

    if (rleLen == 0) {
        if (avail < (size_t)total) {
            err = "agvox raw payload truncated";
            return false;
        }
        std::memcpy(voxels.data(), payload, (size_t)total);
    } else {
        if (avail < rleLen) {
            err = "agvox RLE payload truncated";
            return false;
        }
        // Verified AGVX v1 RLE: <BH triples (uint8_t material, uint16_t LE run length).
        // Also guards against length/solid mismatches so corrupt files never render as noise.
        if (rleLen % 3 != 0) {
            err = "agvox RLE length is not a multiple of 3 (<BH triples): " + std::to_string(rleLen);
            return false;
        }
        size_t pos = 0;
        size_t dst = 0;
        while (pos + 2 < rleLen) {
            uint8_t val = payload[pos];
            uint16_t run16 = readLE<uint16_t>(payload + pos + 1);
            pos += 3;
            if (run16 == 0) {
                err = "agvox RLE contains zero-length run";
                return false;
            }
            if (dst + (size_t)run16 > (size_t)total) {
                err = "agvox RLE overflows grid dimensions";
                return false;
            }
            if (val != 0) {
                std::memset(voxels.data() + dst, val, (size_t)run16);
            }
            dst += (size_t)run16;
        }
        if (dst != (size_t)total) {
            err = "agvox RLE decoded length mismatch: got " + std::to_string(dst) +
                  ", expected " + std::to_string(total);
            return false;
        }
    }

    uint32_t actualSolid = 0;
    for (uint8_t v : voxels) {
        if (v != 0) ++actualSolid;
    }
    if (solidCount != 0 && actualSolid != solidCount) {
        err = "agvox solid count mismatch: got " + std::to_string(actualSolid) +
              ", header=" + std::to_string(solidCount);
        return false;
    }

    outTmpl = PropTemplate{};
    outTmpl.name = assetId;
    outTmpl.voxelSize = voxelSize;
    outTmpl.sx = sx;
    outTmpl.sy = sy;
    outTmpl.sz = sz;
    outTmpl.flags = PROP_STATIC;
    outTmpl.pivotX = pivotX;
    outTmpl.pivotZ = pivotZ;
    outTmpl.solid = actualSolid ? actualSolid : solidCount;
    outTmpl.voxels = std::move(voxels);
    outPivotY = pivotY;
    return true;
}

bool loadMapPrefabs(const std::string& worldDir,
                    World& w,
                    bool clearExistingProps,
                    PrefabLoadStats& stats,
                    std::string& err) {
    stats = PrefabLoadStats{};
    const std::filesystem::path manifestPath = std::filesystem::path(worldDir) / "prefabs.json";
    std::error_code ec;
    if (!std::filesystem::exists(manifestPath, ec)) {
        return true;  // optional manifest; nothing to do
    }
    stats.manifestFound = true;

    std::vector<uint8_t> raw;
    if (!readFileBytes(manifestPath.string(), raw)) {
        err = "failed reading prefabs.json";
        return false;
    }
    std::string text(reinterpret_cast<const char*>(raw.data()), raw.size());
    JVal root;
    JParser parser(text);
    if (!parser.parse(root, err) || root.type != JVal::Obj) {
        if (err.empty()) err = "prefabs.json root must be an object";
        return false;
    }

    const JVal* instArr = root.get("instances");
    if (!instArr || instArr->type != JVal::Arr) {
        err = "prefabs.json missing 'instances' array";
        return false;
    }

    if (clearExistingProps) {
        w.propTemplates.clear();
        w.props.clear();
    }

    std::unordered_map<std::string, std::pair<uint16_t, float>> cache;  // path -> (templateId, pivotY)
    cache.reserve(instArr->arr.size());

    for (size_t idx = 0; idx < instArr->arr.size(); ++idx) {
        const JVal& item = instArr->arr[idx];
        if (item.type != JVal::Obj) {
            ++stats.instancesSkipped;
            continue;
        }
        const JVal* jId = item.get("asset_id");
        const JVal* jPath = item.get("path");
        const JVal* jPos = item.get("pos");
        if (!jId || jId->type != JVal::Str || !jPath || jPath->type != JVal::Str ||
            !jPos || jPos->type != JVal::Arr || jPos->arr.size() != 3) {
            ++stats.instancesSkipped;
            continue;
        }
        const std::string& assetId = jId->s;
        const std::string& relPath = jPath->s;
        if (relPath.empty() || hasParentTraversal(relPath)) {
            ++stats.instancesSkipped;
            continue;
        }

        uint16_t tid = 0;
        float pivotY = 0.0f;
        auto it = cache.find(relPath);
        if (it != cache.end()) {
            tid = it->second.first;
            pivotY = it->second.second;
        } else {
            // Resolve relative to current working directory (game root) first, then worldDir.
            std::filesystem::path p1(relPath);
            std::filesystem::path resolved = p1;
            if (!std::filesystem::exists(resolved, ec)) {
                resolved = std::filesystem::path(worldDir) / relPath;
            }
            PropTemplate tmpl;
            std::string loadErr;
            if (!loadAgvoxFile(resolved.string(), assetId, tmpl, pivotY, loadErr)) {
                if (stats.warnings.size() < 20) {
                    stats.warnings.push_back(assetId + " (" + resolved.string() + "): " + loadErr);
                }
                ++stats.instancesSkipped;
                continue;
            }
            if (const JVal* jVs = item.get("voxel_size")) {
                if (jVs->type == JVal::Num && jVs->n >= 0.02 && jVs->n <= 1.00) {
                    tmpl.voxelSize = (float)jVs->n;
                }
            }
            if (const JVal* jWl = item.get("waterline_aligned")) {
                if (jWl->type == JVal::Bool && jWl->b) tmpl.flags |= PROP_FLOATING;
            }
            if (w.propTemplates.size() >= 65535u) {
                ++stats.instancesSkipped;
                continue;
            }
            tid = (uint16_t)w.propTemplates.size();
            w.propTemplates.push_back(std::move(tmpl));
            cache.emplace(relPath, std::make_pair(tid, pivotY));
            ++stats.templatesLoaded;
        }

        float px = (float)jPos->arr[0].n;
        float py = (float)jPos->arr[1].n;
        float pz = (float)jPos->arr[2].n;
        float yawDeg = 0.0f;
        if (const JVal* jYaw = item.get("yaw_deg")) {
            if (jYaw->type == JVal::Num) yawDeg = (float)jYaw->n;
        }
        const float vs = w.propTemplates[tid].voxelSize;
        PropInstance pi{};
        pi.templateId = tid;
        pi.flags = w.propTemplates[tid].flags;
        pi.x = px;
        pi.y = py - pivotY * vs;  // align exact waterline or wheel contact plane
        pi.z = pz;
        pi.yaw = yawDeg * (kPi / 180.0f);
        pi.seed = (uint32_t)(idx + 1);
        w.props.push_back(pi);
        ++stats.instancesAdded;
    }

    return true;
}

}  // namespace world
