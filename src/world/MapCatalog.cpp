#include "world/MapCatalog.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace fs = std::filesystem;

namespace world {

namespace {

// ---- Minimal self-contained strict JSON DOM parser (zero external deps) ----
struct JVal {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool b = false;
    double num = 0.0;
    std::string str;
    std::vector<JVal> arr;
    std::map<std::string, JVal> obj;

    const JVal* get(const std::string& k) const {
        if (type != Object) return nullptr;
        auto it = obj.find(k);
        return it == obj.end() ? nullptr : &it->second;
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& s) : s_(s) {}

    bool parse(JVal& out, std::string& err) {
        skipWs();
        if (!parseValue(out, err)) return false;
        skipWs();
        if (pos_ != s_.size()) {
            err = "unexpected trailing characters at byte " + std::to_string(pos_);
            return false;
        }
        return true;
    }

private:
    void skipWs() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\r' || s_[pos_] == '\n')) ++pos_;
    }

    bool parseValue(JVal& out, std::string& err) {
        skipWs();
        if (pos_ >= s_.size()) { err = "unexpected end of JSON"; return false; }
        char c = s_[pos_];
        if (c == '{') return parseObject(out, err);
        if (c == '[') return parseArray(out, err);
        if (c == '"') { out.type = JVal::String; return parseString(out.str, err); }
        if (c == 't' && s_.compare(pos_, 4, "true") == 0) { pos_ += 4; out.type = JVal::Bool; out.b = true; return true; }
        if (c == 'f' && s_.compare(pos_, 5, "false") == 0) { pos_ += 5; out.type = JVal::Bool; out.b = false; return true; }
        if (c == 'n' && s_.compare(pos_, 4, "null") == 0) { pos_ += 4; out.type = JVal::Null; return true; }
        if (c == '-' || std::isdigit((unsigned char)c)) return parseNumber(out, err);
        err = std::string("unexpected token '") + c + "' at byte " + std::to_string(pos_);
        return false;
    }

    bool parseString(std::string& out, std::string& err) {
        if (pos_ >= s_.size() || s_[pos_] != '"') { err = "expected '\"' at byte " + std::to_string(pos_); return false; }
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= s_.size()) { err = "unterminated escape in string"; return false; }
                char e = s_[pos_++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        err = "unterminated string literal";
        return false;
    }

    bool parseNumber(JVal& out, std::string& err) {
        size_t start = pos_;
        if (s_[pos_] == '-') ++pos_;
        if (pos_ >= s_.size() || !std::isdigit((unsigned char)s_[pos_])) {
            err = "invalid number at byte " + std::to_string(start);
            return false;
        }
        while (pos_ < s_.size() && std::isdigit((unsigned char)s_[pos_])) ++pos_;
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            if (pos_ >= s_.size() || !std::isdigit((unsigned char)s_[pos_])) {
                err = "invalid decimal number at byte " + std::to_string(start);
                return false;
            }
            while (pos_ < s_.size() && std::isdigit((unsigned char)s_[pos_])) ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            while (pos_ < s_.size() && std::isdigit((unsigned char)s_[pos_])) ++pos_;
        }
        out.type = JVal::Number;
        out.num = std::strtod(s_.c_str() + start, nullptr);
        if (!std::isfinite(out.num)) { err = "non-finite number at byte " + std::to_string(start); return false; }
        return true;
    }

    bool parseArray(JVal& out, std::string& err) {
        ++pos_;  // '['
        out.type = JVal::Array;
        out.arr.clear();
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; return true; }
        while (true) {
            JVal elem;
            if (!parseValue(elem, err)) return false;
            out.arr.push_back(std::move(elem));
            skipWs();
            if (pos_ >= s_.size()) { err = "unterminated array"; return false; }
            if (s_[pos_] == ']') { ++pos_; return true; }
            if (s_[pos_] != ',') { err = "expected ',' or ']' in array at byte " + std::to_string(pos_); return false; }
            ++pos_;
        }
    }

    bool parseObject(JVal& out, std::string& err) {
        ++pos_;  // '{'
        out.type = JVal::Object;
        out.obj.clear();
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; return true; }
        while (true) {
            skipWs();
            std::string key;
            if (!parseString(key, err)) return false;
            skipWs();
            if (pos_ >= s_.size() || s_[pos_] != ':') {
                err = "expected ':' after key '" + key + "' at byte " + std::to_string(pos_);
                return false;
            }
            ++pos_;
            JVal val;
            if (!parseValue(val, err)) return false;
            out.obj[std::move(key)] = std::move(val);
            skipWs();
            if (pos_ >= s_.size()) { err = "unterminated object"; return false; }
            if (s_[pos_] == '}') { ++pos_; return true; }
            if (s_[pos_] != ',') { err = "expected ',' or '}' in object at byte " + std::to_string(pos_); return false; }
            ++pos_;
        }
    }

    const std::string& s_;
    size_t pos_ = 0;
};

bool readVec3(const JVal* v, ag::Vec3& out) {
    if (!v || v->type != JVal::Array || v->arr.size() != 3) return false;
    for (int i = 0; i < 3; ++i)
        if (v->arr[i].type != JVal::Number) return false;
    out = ag::Vec3((float)v->arr[0].num, (float)v->arr[1].num, (float)v->arr[2].num);
    return true;
}

bool parseObjType(const std::string& s, ObjectiveType& out) {
    if (s == "destroy_target") { out = ObjectiveType::DestroyTarget; return true; }
    if (s == "destroy_tonnage") { out = ObjectiveType::DestroyTonnage; return true; }
    if (s == "steal_extract") { out = ObjectiveType::StealExtract; return true; }
    if (s == "reach_point") { out = ObjectiveType::ReachPoint; return true; }
    if (s == "protect_asset") { out = ObjectiveType::ProtectAsset; return true; }
    if (s == "survive_timer") { out = ObjectiveType::SurviveTimer; return true; }
    if (s == "clear_enemies") { out = ObjectiveType::ClearEnemies; return true; }
    return false;
}

uint64_t computeDirSize(const std::string& dir) {
    std::error_code ec;
    uint64_t total = 0;
    if (!fs::exists(dir, ec)) return 0;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (entry.is_regular_file(ec)) total += entry.file_size(ec);
    }
    return total;
}

}  // namespace

const char* objectiveTypeName(ObjectiveType t) {
    switch (t) {
        case ObjectiveType::DestroyTarget: return "Destroy Target";
        case ObjectiveType::DestroyTonnage: return "Demolish Tonnage";
        case ObjectiveType::StealExtract: return "Steal & Extract";
        case ObjectiveType::ReachPoint: return "Reach Point";
        case ObjectiveType::ProtectAsset: return "Protect Asset";
        case ObjectiveType::SurviveTimer: return "Survive Timer";
        case ObjectiveType::ClearEnemies: return "Clear Enemies";
        default: return "Objective";
    }
}

const char* medalName(int medal) {
    switch (medal) {
        case 3: return "GOLD";
        case 2: return "SILVER";
        case 1: return "BRONZE";
        default: return "NONE";
    }
}

bool MapInfo::allowsVehicle(const std::string& name) const {
    if (allowedVehicles.empty()) return true;
    return std::find(allowedVehicles.begin(), allowedVehicles.end(), name) != allowedVehicles.end();
}

bool MapInfo::allowsAircraft(const std::string& name) const {
    return std::find(allowedAircraft.begin(), allowedAircraft.end(), name) != allowedAircraft.end();
}

int MapInfo::primaryObjectiveCount() const {
    int c = 0;
    for (const auto& o : objectives) if (!o.optional) ++c;
    return c;
}

int MapInfo::bonusObjectiveCount() const {
    int c = 0;
    for (const auto& o : objectives) if (o.optional) ++c;
    return c;
}

// --------------------------------------------------------------- progress --
bool MapProgress::load(const std::string& path) {
    std::ifstream f(path);
    if (!f) return false;
    bestMedal = 0; bestTimeSec = 0.0f; completions = 0;
    completedObjectives.clear();
    std::string line;
    while (std::getline(f, line)) {
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq);
        std::string v = line.substr(eq + 1);
        if (k == "best_medal") bestMedal = std::clamp(std::atoi(v.c_str()), 0, 3);
        else if (k == "best_time_sec") bestTimeSec = std::max(0.0f, (float)std::atof(v.c_str()));
        else if (k == "completions") completions = std::max(0, std::atoi(v.c_str()));
        else if (k == "completed_obj" && !v.empty()) completedObjectives.push_back(v);
    }
    return true;
}

bool MapProgress::save(const std::string& path) const {
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    std::ofstream f(path, std::ios::trunc);
    if (!f) return false;
    f << "version=1\n";
    f << "best_medal=" << bestMedal << "\n";
    f << "best_time_sec=" << bestTimeSec << "\n";
    f << "completions=" << completions << "\n";
    for (const auto& oid : completedObjectives) f << "completed_obj=" << oid << "\n";
    return f.good();
}

// ---------------------------------------------------------------- preview --
bool MapPreview::loadPpm(const std::string& path, int targetGrid) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::string magic;
    int w = 0, h = 0, maxv = 0;
    f >> magic >> w >> h >> maxv;
    if (magic != "P6" || w <= 0 || h <= 0 || w > 4096 || h > 4096 || maxv <= 0) return false;
    f.get();  // single whitespace byte after header
    std::vector<uint8_t> raw((size_t)w * (size_t)h * 3);
    f.read((char*)raw.data(), (std::streamsize)raw.size());
    if (!f) return false;
    grid = std::clamp(targetGrid, 8, 64);
    colors.assign((size_t)grid * (size_t)grid, 0xFF202020u);
    for (int gy = 0; gy < grid; ++gy) {
        int sy = std::min(h - 1, (gy * h + h / 2) / grid);
        for (int gx = 0; gx < grid; ++gx) {
            int sx = std::min(w - 1, (gx * w + w / 2) / grid);
            size_t idx = ((size_t)sy * (size_t)w + (size_t)sx) * 3;
            uint32_t r = raw[idx], g = raw[idx + 1], b = raw[idx + 2];
            colors[(size_t)gy * (size_t)grid + (size_t)gx] = (255u << 24) | (b << 16) | (g << 8) | r;
        }
    }
    return true;
}

// --------------------------------------------------------------- map.json --
bool parseMapJsonString(const std::string& jsonText, MapInfo& out, std::string& err) {
    JVal root;
    JsonParser parser(jsonText);
    if (!parser.parse(root, err)) {
        err = "map.json parse error: " + err;
        return false;
    }
    if (root.type != JVal::Object) {
        err = "map.json root must be a JSON object";
        return false;
    }

    auto reqStr = [&](const char* key, std::string& dst) -> bool {
        const JVal* v = root.get(key);
        if (!v || v->type != JVal::String || v->str.empty()) {
            err = std::string("map.json: missing or empty required string '") + key + "'";
            return false;
        }
        dst = v->str;
        return true;
    };

    out = MapInfo{};
    if (!reqStr("id", out.id)) return false;
    for (char c : out.id) {
        if (!std::isalnum((unsigned char)c) && c != '_' && c != '-') {
            err = "map.json: 'id' must be ASCII alphanumeric/underscore/dash, got '" + out.id + "'";
            return false;
        }
    }
    if (!reqStr("display_name", out.displayName)) return false;
    if (!reqStr("description", out.description)) return false;

    if (const JVal* sv = root.get("schema_version")) {
        if (sv->type != JVal::Number || sv->num < 1) { err = "map.json: invalid 'schema_version'"; return false; }
        out.schemaVersion = (int)sv->num;
    }
    if (const JVal* sz = root.get("size_meters")) {
        if (sz->type != JVal::Number || sz->num < 128.0 || sz->num > 32768.0) {
            err = "map.json: 'size_meters' must be in [128, 32768]";
            return false;
        }
        out.sizeMeters = (float)sz->num;
    } else {
        err = "map.json: missing required number 'size_meters'";
        return false;
    }

    if (const JVal* v = root.get("difficulty"); v && v->type == JVal::String) out.difficulty = v->str;
    if (const JVal* v = root.get("generator"); v && v->type == JVal::String) out.generator = v->str;
    if (const JVal* v = root.get("seed"); v && v->type == JVal::Number) out.seed = (uint32_t)v->num;

    if (!readVec3(root.get("spawn_pos"), out.spawnPos)) {
        err = "map.json: missing or invalid 'spawn_pos' [x, y, z]";
        return false;
    }
    if (const JVal* v = root.get("spawn_heading"); v && v->type == JVal::Number) out.spawnHeadingDeg = (float)v->num;
    if (const JVal* v = root.get("time_of_day"); v && v->type == JVal::Number)
        out.timeOfDay = std::clamp((float)v->num, 0.0f, 24.0f);
    if (const JVal* v = root.get("weather"); v && v->type == JVal::String) out.weather = v->str;
    if (const JVal* v = root.get("sea_level"); v && v->type == JVal::Number) out.seaLevel = (float)v->num;
    if (const JVal* v = root.get("has_water"); v && v->type == JVal::Bool) out.hasWater = v->b;
    if (const JVal* v = root.get("hidden"); v && v->type == JVal::Bool) out.hidden = v->b;
    if (const JVal* v = root.get("dev_only"); v && v->type == JVal::Bool) out.devOnly = v->b;
    if (const JVal* v = root.get("desert_sand"); v && v->type == JVal::Bool) out.desertSand = v->b;
    if (const JVal* v = root.get("pure_voxel_terrain"); v && v->type == JVal::Bool) out.pureVoxelTerrain = v->b;
    if (const JVal* v = root.get("spawn_icbm"); v && v->type == JVal::Bool) out.spawnIcbm = v->b;
    if (const JVal* v = root.get("icbm_pos"); v && v->type == JVal::Array) {
        out.hasIcbmPos = readVec3(v, out.icbmPos);
    }
    if (const JVal* v = root.get("ambient_audio"); v && v->type == JVal::String) out.ambientAudio = v->str;
    if (const JVal* v = root.get("preview_image"); v && v->type == JVal::String) out.previewImage = v->str;

    auto readStrArray = [&](const char* key, std::vector<std::string>& dst) {
        if (const JVal* a = root.get(key); a && a->type == JVal::Array) {
            dst.clear();
            for (const auto& e : a->arr) if (e.type == JVal::String) dst.push_back(e.str);
        }
    };
    readStrArray("allowed_tools", out.allowedTools);
    readStrArray("allowed_vehicles", out.allowedVehicles);
    readStrArray("allowed_aircraft", out.allowedAircraft);
    readStrArray("tips", out.tips);

    if (const JVal* pois = root.get("pois"); pois && pois->type == JVal::Array) {
        for (const auto& p : pois->arr) {
            if (p.type != JVal::Object) continue;
            MapPoiDef mp;
            if (const JVal* n = p.get("name"); n && n->type == JVal::String) mp.name = n->str;
            if (!readVec3(p.get("pos"), mp.pos) || mp.name.empty()) continue;
            if (const JVal* y = p.get("yaw"); y && y->type == JVal::Number) mp.yaw = (float)y->num;
            out.pois.push_back(std::move(mp));
        }
    }

    if (const JVal* med = root.get("medals"); med && med->type == JVal::Object) {
        if (const JVal* g = med->get("gold_seconds"); g && g->type == JVal::Number) out.goldSeconds = (float)g->num;
        if (const JVal* s = med->get("silver_seconds"); s && s->type == JVal::Number) out.silverSeconds = (float)s->num;
        if (const JVal* b = med->get("bronze_seconds"); b && b->type == JVal::Number) out.bronzeSeconds = (float)b->num;
    }

    if (const JVal* objs = root.get("objectives")) {
        if (objs->type != JVal::Array) {
            err = "map.json: 'objectives' must be an array";
            return false;
        }
        for (size_t i = 0; i < objs->arr.size(); ++i) {
            const JVal& o = objs->arr[i];
            if (o.type != JVal::Object) {
                err = "map.json: objectives[" + std::to_string(i) + "] must be an object";
                return false;
            }
            ObjectiveDef od;
            const JVal* oid = o.get("id");
            const JVal* title = o.get("title");
            const JVal* type = o.get("type");
            if (!oid || oid->type != JVal::String || oid->str.empty()) {
                err = "map.json: objectives[" + std::to_string(i) + "] missing 'id'";
                return false;
            }
            if (!title || title->type != JVal::String || title->str.empty()) {
                err = "map.json: objectives[" + std::to_string(i) + "] missing 'title'";
                return false;
            }
            if (!type || type->type != JVal::String || !parseObjType(type->str, od.type)) {
                err = "map.json: objectives[" + std::to_string(i) + "] invalid or missing 'type'";
                return false;
            }
            od.id = oid->str;
            od.title = title->str;
            if (const JVal* d = o.get("description"); d && d->type == JVal::String) od.description = d->str;
            if (const JVal* opt = o.get("optional"); opt && opt->type == JVal::Bool) od.optional = opt->b;
            readVec3(o.get("target_pos"), od.targetPos);
            if (const JVal* v = o.get("target_radius"); v && v->type == JVal::Number) od.targetRadius = (float)v->num;
            if (const JVal* v = o.get("target_building_id"); v && v->type == JVal::Number) od.targetBuildingId = (int)v->num;
            if (const JVal* v = o.get("target_tons"); v && v->type == JVal::Number) od.targetTons = (float)v->num;
            if (const JVal* v = o.get("target_pct"); v && v->type == JVal::Number) od.targetPct = (float)v->num;
            if (const JVal* v = o.get("target_count"); v && v->type == JVal::Number) od.targetCount = (int)v->num;
            readVec3(o.get("exit_pos"), od.exitPos);
            if (const JVal* v = o.get("exit_radius"); v && v->type == JVal::Number) od.exitRadius = (float)v->num;
            if (const JVal* v = o.get("timer_seconds"); v && v->type == JVal::Number) od.timerSeconds = (float)v->num;
            if (const JVal* v = o.get("alarm_seconds"); v && v->type == JVal::Number) od.alarmSeconds = (float)v->num;
            if (const JVal* v = o.get("alarm_guards"); v && v->type == JVal::Number) od.alarmGuards = (int)v->num;
            if (const JVal* v = o.get("max_damage_tons"); v && v->type == JVal::Number) od.maxDamageTons = (float)v->num;
            if (const JVal* v = o.get("reward_money"); v && v->type == JVal::Number) od.rewardMoney = (int)v->num;
            if (const JVal* v = o.get("reward_xp"); v && v->type == JVal::Number) od.rewardXp = (int)v->num;
            out.objectives.push_back(std::move(od));
        }
    }
    return true;
}

bool parseMapJson(const std::string& path, MapInfo& out, std::string& err) {
    std::ifstream f(path);
    if (!f) {
        err = "cannot open " + path;
        return false;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    return parseMapJsonString(ss.str(), out, err);
}

// ------------------------------------------------------------- MapCatalog --
bool MapCatalog::migrateLegacySave(const std::string& saveRoot, const std::string& mapId, std::string& note) {
    std::error_code ec;
    fs::path root(saveRoot);
    fs::path dst = root / mapId;
    fs::path meta = dst / "save_meta.ini";
    if (fs::exists(meta, ec)) return false;  // already migrated / initialized

    bool migrated = false;
    if (mapId == "coastal_city") {
        fs::path oldSand = root / "sand";
        fs::path oldScatter = root / "scatter.bin";
        if (fs::exists(oldSand, ec) && fs::is_directory(oldSand, ec)) {
            fs::create_directories(dst / "sand", ec);
            for (const auto& e : fs::directory_iterator(oldSand, ec)) {
                if (e.is_regular_file(ec))
                    fs::copy_file(e.path(), dst / "sand" / e.path().filename(), fs::copy_options::skip_existing, ec);
            }
            migrated = true;
        }
        if (fs::exists(oldScatter, ec) && fs::is_regular_file(oldScatter, ec)) {
            fs::create_directories(dst, ec);
            fs::copy_file(oldScatter, dst / "scatter.bin", fs::copy_options::skip_existing, ec);
            migrated = true;
        }
    }
    if (migrated) {
        std::ofstream f(meta, std::ios::trunc);
        f << "version=1\nmigrated_from=legacy_world_save\n";
        note = "migrated legacy world_save/ sand & scatter data into " + dst.string();
    }
    return migrated;
}

MapInfo MapCatalog::makeLegacyFallback(const std::string& worldDir, const std::string& saveRoot) {
    MapInfo m;
    m.id = "coastal_city";
    m.displayName = "Coastal City";
    m.description = "8 km coastal metropolis (legacy world/ directory).";
    m.sizeMeters = 8192.0f;
    m.difficulty = "Medium";
    m.generator = "citygen 2.0";
    m.seed = 2026;
    m.spawnPos = ag::Vec3(-2198.0f, 8.0f, 1945.0f);
    m.timeOfDay = 17.4f;
    m.weather = "coastal_breeze";
    m.seaLevel = 0.0f;
    m.hasWater = true;
    m.ambientAudio = "coastal";
    m.allowedVehicles = {"humvee", "bm21", "yukon", "savana", "icbm"};
    m.allowedAircraft = {"p51d", "f16c", "b52h"};
    m.mapDir = worldDir;
    m.dataDir = worldDir;
    m.saveDir = (fs::path(saveRoot) / m.id).string();
    std::error_code ec;
    m.dataAvailable = fs::exists(fs::path(worldDir) / "world.manifest", ec);
    m.diskSizeBytes = computeDirSize(worldDir);
    m.progress.load((fs::path(m.saveDir) / "progress.ini").string());
    return m;
}

void MapCatalog::scan(const std::string& mapsRoot, const std::string& legacyWorldDir, const std::string& saveRoot,
                      const std::string& devMapsRoot) {
    maps_.clear();
    hidden_.clear();
    warnings_.clear();
    std::error_code ec;
    const bool devEdition = !devMapsRoot.empty();

    auto scanRoot = [&](const std::string& root, bool isDevRoot) {
        if (!(fs::exists(root, ec) && fs::is_directory(root, ec))) return;
        std::vector<fs::path> dirs;
        for (const auto& entry : fs::directory_iterator(root, ec)) {
            if (entry.is_directory(ec)) dirs.push_back(entry.path());
        }
        std::sort(dirs.begin(), dirs.end());
        for (const auto& d : dirs) {
            fs::path jsonPath = d / "map.json";
            if (!fs::exists(jsonPath, ec)) continue;
            MapInfo info;
            std::string err;
            if (!parseMapJson(jsonPath.string(), info, err)) {
                warnings_.push_back(jsonPath.string() + ": " + err);
                continue;
            }
            const bool promotedOfficial = (info.id == "djen_djen_port");
            // Promote djen_djen_port into the official build seamlessly while keeping other dev maps gated.
            if (!devEdition && isDevRoot && !promotedOfficial) continue;
            if (info.devOnly && !promotedOfficial && !(devEdition && isDevRoot)) {
                warnings_.push_back(jsonPath.string() + ": development-only map '" + info.id + "' not registered (not a development build)");
                continue;
            }
            if (isDevRoot && !info.devOnly && !promotedOfficial) {
                warnings_.push_back(jsonPath.string() + ": map in the development content root is not marked dev_only; ignored");
                continue;
            }
            if (promotedOfficial) {
                info.devOnly = false;
                info.hidden = false;
                if (find(info.id)) continue;  // avoid duplicate if present in both maps/ and dev_maps/
            }
            // Official, clean, minimal display names (no cheesy/verbose labels).
            if (info.id == "coastal_city") {
                info.displayName = "Coastal City";
                info.description = "Coastal metropolis with skyline, harbor, bridges, and airbase.";
            } else if (info.id == "djen_djen_port") {
                info.displayName = "Djen Djen Port";
                info.description = "Container port terminal with cranes, cargo ships, and heavy vehicles.";
            } else if (info.id == "desert_base") {
                info.displayName = "Desert Base";
                info.description = "Arid airbase with hangars, radar dome, fuel depot, and bunkers.";
            } else if (info.id == "oil_refinery") {
                info.displayName = "Oil Refinery";
                info.description = "Industrial refinery with fuel tanks, pipe racks, and distillation towers.";
            } else if (info.id == "proving_ground") {
                info.displayName = "Proving Ground";
                info.description = "Test range for movement, weapons, demolition, and vehicles.";
            } else if (info.id == "architect_lab") {
                info.displayName = "Oran Tower";
                info.description = "Nine-story tower with interior rooms and interactive doors.";
            } else if (info.id == "destruction_lab") {
                info.displayName = "Test Range";
                info.description = "Structural demolition range with a twenty-story concrete tower.";
            }
            info.mapDir = d.string();
            info.saveDir = (fs::path(saveRoot) / info.id).string();
            // Resolve world binary data directory: prefer mapDir, fall back to legacyWorldDir for coastal_city
            if (fs::exists(d / "world.manifest", ec)) {
                info.dataDir = d.string();
                info.dataAvailable = true;
            } else if (info.id == "coastal_city" && !legacyWorldDir.empty() &&
                       fs::exists(fs::path(legacyWorldDir) / "world.manifest", ec)) {
                info.dataDir = legacyWorldDir;
                info.dataAvailable = true;
            } else {
                info.dataDir = d.string();
                info.dataAvailable = false;
            }
            info.diskSizeBytes = computeDirSize(info.dataDir);
            info.progress.load((fs::path(info.saveDir) / "progress.ini").string());
            if (!info.previewImage.empty()) {
                fs::path pp = d / info.previewImage;
                if (fs::exists(pp, ec)) info.preview.loadPpm(pp.string(), 24);
            }
            // hidden maps (the tutorial's proving ground) are found by id, never listed
            (info.hidden ? hidden_ : maps_).push_back(std::move(info));
        }
    };
    scanRoot(mapsRoot, false);
    if (devEdition) scanRoot(devMapsRoot, true);
    else scanRoot("dev_maps", true);  // picks up promoted official maps (djen_djen_port) even in official build

    // Ensure coastal_city is present if legacy world/ exists even without maps/coastal_city/map.json
    if (!find("coastal_city") && !legacyWorldDir.empty() &&
        fs::exists(fs::path(legacyWorldDir) / "world.manifest", ec)) {
        maps_.insert(maps_.begin(), makeLegacyFallback(legacyWorldDir, saveRoot));
    }

    // Order: coastal_city first, then desert_base, then oil_refinery, then alphabetical
    auto rankOf = [](const std::string& id) {
        if (id == "coastal_city") return 0;
        if (id == "djen_djen_port") return 1;
        if (id == "desert_base") return 2;
        if (id == "oil_refinery") return 3;
        return 4;
    };
    // development content sorts last, behind every player-facing map
    auto devLast = [](const MapInfo& m) { return m.devOnly ? 1 : 0; };
    std::stable_sort(maps_.begin(), maps_.end(), [&](const MapInfo& a, const MapInfo& b) {
        if (devLast(a) != devLast(b)) return devLast(a) < devLast(b);
        int ra = rankOf(a.id), rb = rankOf(b.id);
        return ra != rb ? ra < rb : a.id < b.id;
    });
}

const MapInfo* MapCatalog::find(const std::string& id) const {
    for (const auto& m : maps_) if (m.id == id) return &m;
    for (const auto& m : hidden_) if (m.id == id) return &m;
    return nullptr;
}

MapInfo* MapCatalog::findMut(const std::string& id) {
    for (auto& m : maps_) if (m.id == id) return &m;
    for (auto& m : hidden_) if (m.id == id) return &m;
    return nullptr;
}

}  // namespace world
