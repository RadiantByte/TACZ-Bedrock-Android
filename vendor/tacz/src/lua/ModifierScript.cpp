#include "lua/ModifierScript.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <mutex>
#include <optional>
#include <set>

#define SOL_ALL_SAFETIES_ON 1
#include <sol/sol.hpp>

namespace tacz::lua {
namespace {

// A runaway modifier (an endless loop in a pack) must not freeze a frame or a server tick.
constexpr int InstructionLimit = 1'000'000;
constexpr int HookInterval = 1000;

void countHook(lua_State* L, lua_Debug*) {
    auto& budget = **static_cast<int**>(lua_getextraspace(L));
    budget -= HookInterval;
    if (budget <= 0) luaL_error(L, "modifier function exceeded %d instructions", InstructionLimit);
}

struct Engine {
    std::mutex mutex; // Java synchronizes every eval on the shared globals
    sol::state state;
    int budget = 0;
    std::map<std::string, std::optional<sol::protected_function>> chunks;
    std::set<std::string> logged;
    ModifierScriptLog log;

    Engine() {
        *static_cast<int**>(lua_getextraspace(state.lua_state())) = &budget;
        // AttachmentScriptManager.secureStandardGlobals: base, table, string, math, minus the unsafe globals.
        state.open_libraries(sol::lib::base, sol::lib::table, sol::lib::string, sol::lib::math);
        for (auto name : {"collectgarbage", "dofile", "loadfile", "load", "print", "getmetatable"}) state[name] = sol::lua_nil;
        state["string"]["dump"] = sol::lua_nil;
        lua_sethook(state.lua_state(), countHook, LUA_MASKCOUNT, HookInterval);
    }

    void warnOnce(std::string const& message) {
        if (log && logged.insert(message).second) log(message);
    }
};

Engine& engine() {
    static Engine instance;
    return instance;
}

std::string lowered(std::string_view text) {
    std::string out(text);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

} // namespace

void setModifierScriptLog(ModifierScriptLog log) {
    auto& e = engine();
    std::lock_guard lock(e.mutex);
    e.log = std::move(log);
}

double evalModifierScript(std::string_view script, double value, double defaultValue) {
    if (script.empty()) return value;
    auto& e = engine();
    std::lock_guard lock(e.mutex);
    auto key = std::string(script);
    auto found = e.chunks.find(key);
    if (found == e.chunks.end()) {
        std::optional<sol::protected_function> compiled;
        auto loaded = e.state.load(lowered(script), "attachment_modifier", sol::load_mode::text);
        if (loaded.valid()) compiled = loaded.get<sol::protected_function>();
        else e.warnOnce("Failed to compile attachment modifier function: " + std::string(sol::error(loaded).what()));
        found = e.chunks.emplace(std::move(key), std::move(compiled)).first;
    }
    if (!found->second) return value;
    e.state["x"] = value;
    e.state["r"] = defaultValue;
    e.state["y"] = sol::lua_nil;
    e.budget = InstructionLimit;
    auto result = (*found->second)();
    if (!result.valid()) {
        sol::error error = result;
        e.warnOnce(std::string("Failed to execute attachment modifier function: ") + error.what());
        return value;
    }
    sol::object y = e.state["y"];
    return y.get_type() == sol::type::number ? y.as<double>() : value;
}

void clearModifierScripts() {
    auto& e = engine();
    std::lock_guard lock(e.mutex);
    e.chunks.clear();
    e.logged.clear();
}

} // namespace tacz::lua
