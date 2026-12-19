// Sandboxed Lua 5.1 for the gameplay logic of interactive objects (doors, the elevator's dispatcher and buttons, prompts).
//
// What scripts may do: compute. They are called with plain values (numbers, strings, booleans, flat tables) describing an
// object and return plain values (an action, a prompt, the next floor). They never get a pointer into the engine and cannot
// move anything: physics, constraints and safety systems stay native and only *act on* what a script decided. The engine
// API a script sees is engine.log, engine.time and engine.sound (a request the engine may ignore).
//
// Sandbox: only the base, table, string and math libraries (no io, os, package, debug; dofile / loadfile / require removed),
// a memory cap (an allocator that refuses past it) and an instruction budget per call (a count hook that aborts the call).
// A script error is logged and the caller falls back to its native default, so a broken mod cannot break a door.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct lua_State;
struct lua_Debug;

namespace ag {

class ScriptHost {
public:
    struct Val {
        enum T : uint8_t { Nil, Num, Str, Bool } t = Nil;
        double n = 0;
        std::string s;
        bool b = false;
        static Val num(double v) { Val x; x.t = Num; x.n = v; return x; }
        static Val str(std::string v) { Val x; x.t = Str; x.s = std::move(v); return x; }
        static Val boolean(bool v) { Val x; x.t = Bool; x.b = v; return x; }
    };
    // A flat table argument: string keys -> values.
    using Table = std::vector<std::pair<std::string, Val>>;

    ScriptHost();
    ~ScriptHost();
    ScriptHost(const ScriptHost&) = delete;
    ScriptHost& operator=(const ScriptHost&) = delete;

    // Loads the built-in scripts, then every same-named file found in `dir` (a modder's copy replaces the built-in one).
    // Returns false if nothing could be loaded at all (the callers then use their native defaults).
    bool init(const std::string& dir);
    bool ok() const { return L_ != nullptr && loaded_ > 0; }

    // Calls Module.fn(table) and returns up to nret results. false = no such function, an error, or the budget ran out.
    bool call(const char* module, const char* fn, const Table& arg, std::vector<Val>& out, int nret = 1);
    // Convenience: one string result (empty on failure or nil).
    std::string callStr(const char* module, const char* fn, const Table& arg);
    // Runs a chunk of Lua in the scripts' environment (developer console, tests): -1 error / budget / memory, 0 returned
    // nil or false, 1 returned a true value.
    int runChunk(const std::string& src, const std::string& name);

    std::function<void(const std::string&)> onLog;
    std::function<void(const std::string& name, float x, float y, float z)> onSound;
    double now = 0.0;   // engine.time()

    struct Stats { uint64_t calls = 0, errors = 0, budgetAborts = 0; size_t memBytes = 0, memPeak = 0; int scripts = 0, restarts = 0; std::string lastError; };
    const Stats& stats() const { return stats_; }
    static constexpr size_t kMemCap = 8u << 20;          // 8 MB for all scripts together
    static constexpr int kInstrBudget = 200000;          // VM instructions per call

private:
    lua_State* L_ = nullptr;
    int loaded_ = 0;
    std::string dir_;            // where init() loaded the scripts from (a state wrecked by a memory bomb is rebuilt from it)
    bool inInit_ = false;
    void armBudget();            // a fresh instruction budget for one call from the host
    void recoverMemory();        // after a memory error: collect, and rebuild the state if it is still full
    friend struct ScriptCallCtx;
    Stats stats_;
    int instr_ = 0;
    bool loadChunk(const std::string& name, const std::string& src);
    static void* alloc(void* ud, void* ptr, size_t osize, size_t nsize);
    static void hook(lua_State* L, ::lua_Debug* ar);
};

}  // namespace ag
