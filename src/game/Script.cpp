#include "game/Script.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

extern "C" {
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

#include "ScriptsBuiltin.h"   // generated at configure time from scripts/*.lua (CMakeLists.txt)
#include "core/Log.h"

namespace ag {

namespace {
ScriptHost* hostOf(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, "ag_host");
    ScriptHost* h = static_cast<ScriptHost*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return h;
}
int l_log(lua_State* L) {
    ScriptHost* h = hostOf(L);
    const char* s = luaL_checkstring(L, 1);
    if (h && h->onLog) h->onLog(s);
    return 0;
}
int l_time(lua_State* L) {
    ScriptHost* h = hostOf(L);
    lua_pushnumber(L, h ? h->now : 0.0);
    return 1;
}
int l_sound(lua_State* L) {
    ScriptHost* h = hostOf(L);
    const char* s = luaL_checkstring(L, 1);
    const float x = (float)luaL_optnumber(L, 2, 0), y = (float)luaL_optnumber(L, 3, 0), z = (float)luaL_optnumber(L, 4, 0);
    if (h && h->onSound) h->onSound(s, x, y, z);
    return 0;
}
void push(lua_State* L, const ScriptHost::Val& v) {
    switch (v.t) {
        case ScriptHost::Val::Num: lua_pushnumber(L, v.n); break;
        case ScriptHost::Val::Str: lua_pushlstring(L, v.s.data(), v.s.size()); break;
        case ScriptHost::Val::Bool: lua_pushboolean(L, v.b ? 1 : 0); break;
        default: lua_pushnil(L); break;
    }
}
ScriptHost::Val pull(lua_State* L, int idx) {
    switch (lua_type(L, idx)) {
        case LUA_TNUMBER: return ScriptHost::Val::num(lua_tonumber(L, idx));
        case LUA_TSTRING: { size_t n = 0; const char* s = lua_tolstring(L, idx, &n); return ScriptHost::Val::str(std::string(s, n)); }
        case LUA_TBOOLEAN: return ScriptHost::Val::boolean(lua_toboolean(L, idx) != 0);
        default: return ScriptHost::Val();
    }
}
}  // namespace

void* ScriptHost::alloc(void* ud, void* ptr, size_t osize, size_t nsize) {
    ScriptHost* h = static_cast<ScriptHost*>(ud);
    if (nsize == 0) {
        std::free(ptr);
        h->stats_.memBytes -= std::min(h->stats_.memBytes, osize);
        return nullptr;
    }
    if (nsize > osize && h->stats_.memBytes + (nsize - osize) > kMemCap) return nullptr;   // Lua raises a memory error
    void* p = std::realloc(ptr, nsize);
    if (!p) return nullptr;
    h->stats_.memBytes = h->stats_.memBytes - std::min(h->stats_.memBytes, ptr ? osize : 0) + nsize;
    h->stats_.memPeak = std::max(h->stats_.memPeak, h->stats_.memBytes);
    return p;
}

void ScriptHost::hook(lua_State* L, lua_Debug*) {
    ScriptHost* h = hostOf(L);
    if (!h) return;
    if (h->instr_ > kInstrBudget) {
        // already over: every further instruction fails, so a script cannot catch the error with pcall and carry on
        luaL_error(L, "instruction budget exceeded (%d)", kInstrBudget);
    }
    h->instr_ += 1000;
    if (h->instr_ > kInstrBudget) {
        h->stats_.budgetAborts++;
        lua_sethook(L, &ScriptHost::hook, LUA_MASKCOUNT, 1);
        luaL_error(L, "instruction budget exceeded (%d)", kInstrBudget);
    }
}

void ScriptHost::armBudget() {
    instr_ = 0;
    if (L_) lua_sethook(L_, &ScriptHost::hook, LUA_MASKCOUNT, 1000);
}

void ScriptHost::recoverMemory() {
    if (!L_) return;
    lua_gc(L_, LUA_GCCOLLECT, 0);
    if (stats_.memBytes > kMemCap * 3 / 4 && !inInit_) {
        // a script keeps its garbage reachable (a global table filled to the cap): start the scripts again
        logf("script: the scripts' memory stays full after a collection (%zu KB) - restarting them", stats_.memBytes / 1024);
        const std::string d = dir_;
        const Stats keep = stats_;
        init(d);
        stats_.errors = keep.errors;
        stats_.budgetAborts = keep.budgetAborts;
        stats_.restarts = keep.restarts + 1;
    }
}

ScriptHost::ScriptHost() = default;
ScriptHost::~ScriptHost() {
    if (L_) lua_close(L_);
}

namespace {
bool isBytecode(const std::string& src) { return !src.empty() && src[0] == LUA_SIGNATURE[0]; }   // "\033Lua": precompiled chunks are refused
}

bool ScriptHost::loadChunk(const std::string& name, const std::string& src) {
    armBudget();
    if (isBytecode(src)) {
        stats_.lastError = "precompiled (bytecode) chunks are not accepted";
        stats_.errors++;
        logf("script: %s refused: %s", name.c_str(), stats_.lastError.c_str());
        return false;
    }
    if (luaL_loadbuffer(L_, src.data(), src.size(), name.c_str()) != 0 || lua_pcall(L_, 0, 0, 0) != 0) {
        stats_.lastError = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "unknown error";
        stats_.errors++;
        logf("script: %s failed to load: %s", name.c_str(), stats_.lastError.c_str());
        lua_pop(L_, 1);
        return false;
    }
    return true;
}

int ScriptHost::runChunk(const std::string& src, const std::string& name) {
    if (!L_) return -1;
    if (isBytecode(src)) { stats_.lastError = "precompiled (bytecode) chunks are not accepted"; stats_.errors++; return -1; }
    armBudget();
    const int top = lua_gettop(L_);
    if (luaL_loadbuffer(L_, src.data(), src.size(), name.c_str()) != 0 || lua_pcall(L_, 0, 1, 0) != 0) {
        stats_.lastError = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "unknown error";
        stats_.errors++;
        lua_settop(L_, top);
        if (stats_.lastError.find("memory") != std::string::npos) recoverMemory();
        return -1;
    }
    const int r = lua_toboolean(L_, -1) ? 1 : 0;
    lua_settop(L_, top);
    return r;
}

bool ScriptHost::init(const std::string& dir) {
    if (L_) { lua_close(L_); L_ = nullptr; }
    dir_ = dir;
    inInit_ = true;
    struct Done { bool& f; ~Done() { f = false; } } done{inInit_};
    loaded_ = 0;
    stats_ = Stats();
    L_ = lua_newstate(&ScriptHost::alloc, this);
    if (!L_) { logf("script: could not create a Lua state"); return false; }
    lua_pushlightuserdata(L_, this);
    lua_setfield(L_, LUA_REGISTRYINDEX, "ag_host");
    // the safe libraries only
    const luaL_Reg libs[] = {{"", luaopen_base}, {LUA_TABLIBNAME, luaopen_table}, {LUA_STRLIBNAME, luaopen_string}, {LUA_MATHLIBNAME, luaopen_math}, {nullptr, nullptr}};
    for (const luaL_Reg* l = libs; l->func; ++l) {
        lua_pushcfunction(L_, l->func);
        lua_pushstring(L_, l->name);
        lua_call(L_, 1, 0);
    }
    // no file access, no loading of code at run time (that is how bytecode would get in), no environments, no coroutines
    // (each would need its own budget hook), no garbage-collector control
    for (const char* bad : {"dofile", "loadfile", "load", "loadstring", "require", "module", "newproxy", "collectgarbage", "gcinfo", "getfenv", "setfenv",
                            "coroutine"}) {
        lua_pushnil(L_);
        lua_setglobal(L_, bad);
    }
    lua_getglobal(L_, "string");
    lua_pushnil(L_);
    lua_setfield(L_, -2, "dump");
    lua_pop(L_, 1);
    // engine API
    lua_newtable(L_);
    lua_pushcfunction(L_, l_log); lua_setfield(L_, -2, "log");
    lua_pushcfunction(L_, l_time); lua_setfield(L_, -2, "time");
    lua_pushcfunction(L_, l_sound); lua_setfield(L_, -2, "sound");
    lua_setglobal(L_, "engine");
    lua_pushcfunction(L_, l_log);
    lua_setglobal(L_, "print");
    armBudget();

    // Recursively find <name>.lua inside dir (supports organized AAA subfolders like core/, doors/, vehicles/, cranes/)
    auto findScriptPath = [&](const std::string& name) -> std::string {
        if (dir.empty()) return {};
        const std::string target = name + ".lua";
        std::error_code ec;
        std::filesystem::path root(dir);
        if (!std::filesystem::exists(root, ec)) return {};
        std::filesystem::path flat = root / target;
        if (std::filesystem::is_regular_file(flat, ec)) return flat.string();
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root, std::filesystem::directory_options::skip_permission_denied, ec)) {
            if (entry.is_regular_file(ec) && entry.path().filename().string() == target) {
                return entry.path().string();
            }
        }
        return {};
    };

    for (const BuiltinScript* b = kBuiltinScripts; b->name; ++b) {
        std::string src = b->src;
        std::string from = "built-in";
        std::string path = findScriptPath(b->name);
        if (!path.empty()) {
            std::ifstream f(path, std::ios::binary);
            if (f) {
                std::stringstream ss;
                ss << f.rdbuf();
                src = ss.str();
                from = path;
            }
        }
        bool ok = loadChunk(std::string("@") + b->name + ".lua", src);
        if (!ok && from != "built-in") {   // a broken copy on disk: fall back to the shipped one
            logf("script: %s from %s failed - using the built-in copy", b->name, from.c_str());
            ok = loadChunk(std::string("@") + b->name + ".lua (built-in)", b->src);
            from = "built-in";
        }
        if (ok) { ++loaded_; logf("script: %s loaded (%s)", b->name, from.c_str()); }
    }
    // external modular gameplay scripts loaded recursively from scripts/ subfolders
    for (const char* name : {"mechanism_controller", "port_truck_controller", "port_crane_controller"}) {
        std::string path = findScriptPath(name);
        if (path.empty()) continue;
        std::ifstream f(path, std::ios::binary);
        if (!f) continue;
        std::stringstream ss;
        ss << f.rdbuf();
        if (loadChunk(std::string("@") + name + ".lua", ss.str())) {
            ++loaded_;
            logf("script: %s loaded (%s)", name, path.c_str());
        }
    }
    stats_.scripts = loaded_;
    return loaded_ > 0;
}

// Everything a call does on the Lua stack - looking the function up, building the argument table, the call, reading the
// results - runs inside lua_cpcall, so a failed allocation (a script that filled the memory cap) is a caught error and not a
// Lua panic, which would end the process.
struct ScriptCallCtx {
    const char* module;
    const char* fn;
    const ScriptHost::Table* arg;
    std::vector<ScriptHost::Val>* out;
    int nret;
    bool found = false;
    static int run(lua_State* L) {
        ScriptCallCtx* c = static_cast<ScriptCallCtx*>(lua_touserdata(L, 1));
        lua_settop(L, 0);
        lua_getglobal(L, c->module);
        if (!lua_istable(L, -1)) return 0;
        lua_getfield(L, -1, c->fn);
        if (!lua_isfunction(L, -1)) return 0;
        c->found = true;
        lua_createtable(L, 0, (int)c->arg->size());
        for (const auto& kv : *c->arg) {
            push(L, kv.second);
            lua_setfield(L, -2, kv.first.c_str());
        }
        lua_call(L, 1, c->nret);
        for (int i = 0; i < c->nret; ++i) c->out->push_back(pull(L, 2 + i));
        return 0;
    }
};

bool ScriptHost::call(const char* module, const char* fn, const Table& arg, std::vector<Val>& out, int nret) {
    out.clear();
    if (!L_) return false;
    stats_.calls++;
    const int top = lua_gettop(L_);
    ScriptCallCtx ctx{module, fn, &arg, &out, nret};
    armBudget();
    if (lua_cpcall(L_, &ScriptCallCtx::run, &ctx) != 0) {
        stats_.errors++;
        stats_.lastError = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "unknown error";
        if (stats_.errors < 20) logf("script: %s.%s: %s", module, fn, stats_.lastError.c_str());
        lua_settop(L_, top);
        out.clear();
        if (stats_.lastError.find("memory") != std::string::npos) recoverMemory();
        return false;
    }
    lua_settop(L_, top);
    return ctx.found;
}

std::string ScriptHost::callStr(const char* module, const char* fn, const Table& arg) {
    std::vector<Val> r;
    if (!call(module, fn, arg, r, 1) || r.empty() || r[0].t != Val::Str) return std::string();
    return r[0].s;
}

}  // namespace ag
