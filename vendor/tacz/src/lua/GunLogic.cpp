#include "lua/GunLogic.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <type_traits>
#include <utility>

#define SOL_ALL_SAFETIES_ON 1
#include <sol/sol.hpp>
#include "lua/BooleanCoercion.h"
#include "lua/NumericCoercion.h"
#include "gun/UnloadEligibility.h"
#include "gun/TaskPump.h"
#include "debug/ScriptTaskDiagnostic.h"

namespace tacz::lua {

namespace {

template <class R, class... Args>
auto live(R (ScriptApi::*fn)(Args...)) {
    return [fn](ScriptApi& a, Args... args) -> R {
        a.refreshView();
        if constexpr (std::is_void_v<R>) { (a.*fn)(args...); a.commitView(); }
        else { auto result = (a.*fn)(args...); a.commitView(); return result; }
    };
}
template <class R, class... Args>
auto live(R (ScriptApi::*fn)(Args...) const) {
    return [fn](ScriptApi& a, Args... args) -> R {
        a.refreshView();
        auto result = (a.*fn)(args...);
        return result;
    };
}

// A runaway script (an endless loop in a pack) must not freeze the server tick.
constexpr int InstructionLimit = 10'000'000;
constexpr int HookInterval     = 100'000;

void countHook(lua_State* L, lua_Debug*) {
    auto& budget = **static_cast<int**>(lua_getextraspace(L));
    budget -= HookInterval;
    if (budget <= 0) luaL_error(L, "script exceeded %d instructions", InstructionLimit);
}
constexpr int SpreadHookInterval = 1000;
void spreadCountHook(lua_State* L, lua_Debug*) {
    auto& budget = **static_cast<int**>(lua_getextraspace(L));
    budget -= SpreadHookInterval;
    if (budget <= 0) luaL_error(L, "calcSpread exceeded its instruction budget");
}

// ScriptManager.getModuleName: "<namespace>_<path>".
std::string moduleName(pack::ResourceId const& id) { return id.ns + "_" + id.path; }

sol::object toLua(sol::state_view lua, nlohmann::json const& j) {
    switch (j.type()) {
    case nlohmann::json::value_t::boolean:
        return sol::make_object(lua, j.get<bool>());
    case nlohmann::json::value_t::number_integer:
    case nlohmann::json::value_t::number_unsigned:
        return sol::make_object(lua, j.get<int64_t>());
    case nlohmann::json::value_t::number_float:
        return sol::make_object(lua, j.get<double>());
    case nlohmann::json::value_t::string:
        return sol::make_object(lua, j.get<std::string>());
    case nlohmann::json::value_t::array: {
        auto table = lua.create_table();
        int  i     = 1;
        for (auto const& v : j) table[i++] = toLua(lua, v);
        return table;
    }
    case nlohmann::json::value_t::object: {
        auto table = lua.create_table();
        for (auto const& [k, v] : j.items()) table[k] = toLua(lua, v);
        return table;
    }
    default:
        return sol::lua_nil;
    }
}

} // namespace

struct GunLogic::Impl {
    pack::GunPackRegistry const& packs;
    LogFn                        warn;
    int                          instructionBudget = 0; // per VM, including independent test VMs
    sol::state                   lua;
    sol::protected_function      boltDispatch;
    sol::protected_function      voidDispatch;
    sol::protected_function      asyncDispatch;
    sol::protected_function      unloadDispatch;
    sol::protected_function      unloadCapability;
    sol::protected_function      spreadDispatch;
    bool                         spreading = false;

    std::unordered_map<std::string, std::optional<sol::table>> scripts;      // by module name
    std::map<pack::ResourceId, sol::table>                     scriptParams; // GunData.script_param
    std::unordered_map<int64_t, sol::object>                   scriptData;   // by shooter
    std::set<std::string>                                      warned;
    gun::CycleTasks::Clock clock;
    std::unordered_map<int64_t, std::unique_ptr<gun::CycleTasks>> tasks;

    // Numeric timing only; these objects never own actors or Lua callbacks.
    struct DiagnosticOwner { uint64_t pumps = 0; };
    struct DiagnosticChain {
        uint64_t id = 0, nextTask = 0, revision = 0;
        int64_t shootMs = 0, shooter = 0;
        unsigned lines = 0;
        std::weak_ptr<DiagnosticOwner> owner;
    };
    struct DiagnosticContext { std::shared_ptr<DiagnosticChain> chain; uint64_t task = 0; };
    struct DiagnosticScope {
        DiagnosticContext& current;
        DiagnosticContext previous;
        DiagnosticScope(DiagnosticContext& c, DiagnosticContext next) : current(c), previous(c) { current = std::move(next); }
        ~DiagnosticScope() { current = std::move(previous); }
    };
    LogFn diagnostic;
    DiagnosticContext diagnosticContext;
    std::unordered_map<int64_t, std::shared_ptr<DiagnosticOwner>> diagnosticOwners;
    uint64_t diagnosticTick = 0;
    uint64_t diagnosticRevision = 0;
    int64_t lastDiagnosticPump = -1;
    inline static uint64_t nextChain = 0; // all GunLogic access is on the existing server thread

    static int64_t monoMs() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    bool diagnosticLine(DiagnosticChain& chain) {
        if (chain.owner.expired()) return false;
        if (chain.lines < 64) { ++chain.lines; return true; }
        if (chain.lines == 64) { ++chain.lines; diagnostic("[taskdiag] budget exceeded chain=" + std::to_string(chain.id)); }
        return false;
    }
    DiagnosticContext beginDiagnostic(ScriptApi const& a, int64_t triggerTimestamp) {
        auto& owner = diagnosticOwners[a.shooterKey];
        if (!owner) owner = std::make_shared<DiagnosticOwner>();
        auto chain = std::make_shared<DiagnosticChain>();
        chain->id = ++nextChain;
        chain->revision = debug::scripttaskdiag::revision.load(std::memory_order_relaxed);
        chain->shootMs = monoMs();
        chain->shooter = a.shooterKey;
        chain->owner = owner;
        if (diagnosticLine(*chain)) {
            auto wall = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            diagnostic(std::format("[taskdiag] shoot shooter={} gun={} chain={} wall_ms={} mono_ms={} tick={} triggerTs={} pump_mode={}",
                a.shooterKey, a.gunId.toString(), chain->id, wall, chain->shootMs, diagnosticTick, triggerTimestamp, gun::taskpump::current()));
        }
        return {std::move(chain), 0};
    }
    gun::CycleTasks::Task diagnosticTask(ScriptApi const& a, gun::CycleTasks::Task body,
        int64_t delay, int64_t period, int cycles, gun::CycleTasks::Kind kind) {
        auto context = diagnosticContext;
        if (!context.chain || context.chain->shooter != a.shooterKey) return body;
        auto owner = context.chain->owner.lock();
        if (!owner) return body;
        auto created = monoMs();
        auto pump = owner->pumps;
        if (kind == gun::CycleTasks::Kind::Async) {
            auto parent = context.task;
            context.task = ++context.chain->nextTask;
            if (diagnosticLine(*context.chain)) diagnostic(std::format(
                "[taskdiag] task_create chain={} task={} parent={} delay_ms={} period_ms={} cycles={} mono_ms={} since_shoot_ms={}",
                context.chain->id, context.task, parent, delay, period, cycles, created, created-context.chain->shootMs));
        }
        return [this, context = std::move(context), body = std::move(body), created, pump, delay, kind]() mutable {
            if (!debug::scripttaskdiag::enabled.load(std::memory_order_relaxed)) return body();
            if (context.chain->revision != debug::scripttaskdiag::revision.load(std::memory_order_relaxed)) return body();
            if (auto owner = context.chain->owner.lock()) {
                DiagnosticScope scope(diagnosticContext, context);
                auto now = monoMs();
                if (kind == gun::CycleTasks::Kind::Async && diagnosticLine(*context.chain)) diagnostic(std::format(
                    "[taskdiag] task_fire chain={} task={} elapsed_ms={} req_delay_ms={} over_ms={} ticks={} since_shoot_ms={}",
                    context.chain->id, context.task, now-created, delay, now-created-delay, owner->pumps-pump, now-context.chain->shootMs));
                return body();
            }
            return body();
        };
    }
    void diagnosticShot(int64_t key) {
        auto const& context = diagnosticContext;
        if (!context.chain || context.chain->shooter != key || !diagnosticLine(*context.chain)) return;
        std::string spread;
        // Raw numeric cache read only: never invoke pack __index or calcSpread.
        auto found = scriptData.find(key);
        if (found != scriptData.end() && found->second.get_type() == sol::type::table) {
            auto value = found->second.as<sol::table>().raw_get<sol::object>("spread");
            if (value.get_type() == sol::type::number) spread = " spread_idx=" + std::to_string(value.as<double>());
        }
        diagnostic(std::format("[taskdiag] shoot_once chain={} task={} since_shoot_ms={}{}",
            context.chain->id, context.task, monoMs()-context.chain->shootMs, spread));
    }

    Impl(pack::GunPackRegistry const& p, LogFn w, gun::CycleTasks::Clock c, LogFn d)
    : packs(p), warn(std::move(w)), clock(std::move(c)), diagnostic(std::move(d)) {
        if (!clock) clock = [] { return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count(); };
        initGlobals();
    }

    void warnOnce(std::string const& key, std::string const& message) {
        if (warned.insert(key).second) warn(message);
    }

    // ScriptManager.secureStandardGlobals: base, package, table, string, math (LuaJ also had
    // bit32, which Lua 5.4 dropped; the default pack does not use it).
    void initGlobals() {
        *static_cast<int**>(lua_getextraspace(lua.lua_state())) = &instructionBudget;
        lua.open_libraries(sol::lib::base, sol::lib::package, sol::lib::table, sol::lib::string, sol::lib::math);
        lua["dofile"]       = sol::lua_nil;
        lua["loadfile"]     = sol::lua_nil;
        lua["string"]["dump"] = sol::lua_nil;
        // Text chunks only: no precompiled bytecode from packs.
        sol::function rawLoad = lua["load"];
        lua["load"] = [rawLoad](sol::object chunk, sol::optional<std::string> name, sol::variadic_args) {
            return rawLoad(chunk, name.value_or("=(load)"), "t");
        };
        sol::table package = lua["package"];
        package["path"]    = "";
        package["cpath"]   = "";
        package["loadlib"] = sol::lua_nil;
        sol::table searchers = package["searchers"];
        sol::object preloadSearcher = searchers[1];
        package["searchers"] = lua.create_table_with(1, preloadSearcher);

        // LuaGunLogicConstant: ReloadState.StateType and FireMode ordinals.
        for (int i = 0; i <= 4; ++i) lua[gun::reloadStateName(static_cast<gun::ReloadStateType>(i))] = i;
        lua["AUTO"]    = 0;
        lua["SEMI"]    = 1;
        lua["BURST"]   = 2;
        lua["UNKNOWN"] = 3;

        registerApi();

        unloadCapability = lua.safe_script(R"(
            local type = type
            return function(module) return type(module.unload_ammo) == 'function' end
        )", sol::script_pass_on_error).get<sol::protected_function>();
        // Keep lookup, metatable indexing and numeric conversion inside pcall and
        // the instruction hook. LuaJ checkdouble accepts numeric strings too.
        spreadDispatch = lua.safe_script(R"(
            local type, error, tonumber, huge = type, error, tonumber, math.huge
            return function(api, module, pellet, inaccuracy)
                local fn = module.calcSpread
                if fn == nil then return nil end
                if type(fn) ~= 'function' then error('calcSpread: function or nil expected') end
                local result = fn(api, pellet, inaccuracy)
                if type(result) ~= 'table' then return nil end
                local x, y = tonumber(result[1]), tonumber(result[2])
                if x == nil or y == nil then error('calcSpread: two numeric table entries expected') end
                if x ~= x or y ~= y or x == huge or x == -huge or y == huge or y == -huge then
                    error('calcSpread: finite offsets expected')
                end
                return x, y
            end
        )", sol::script_pass_on_error).get<sol::protected_function>();
        unloadDispatch = lua.safe_script(R"(
            local type, error = type, error
            return function(api, module)
                local fn = module.unload_ammo
                if fn == nil then return false end
                if type(fn) ~= 'function' then error('unload_ammo: function or nil expected') end
                fn(api)
                return true
            end
        )", sol::script_pass_on_error).get<sol::protected_function>();

        // Strict boolean-hook dispatch, shared by bolt and reload start.
        // Protect lookup too: __index may execute Lua or throw. Nil alone means
        // absent; checkFunction/checkboolean reject all other invalid types.
        boltDispatch = lua.safe_script(R"(
            local type, error = type, error
            return function(api, module, name)
                local fn = module[name]
                if fn == nil then return nil end
                if type(fn) ~= 'function' then error(name .. ': function or nil expected') end
                local value = fn(api)
                if type(value) ~= 'boolean' then error(name .. ': boolean result expected') end
                return value
            end
        )", sol::script_pass_on_error).get<sol::protected_function>();

        voidDispatch = lua.safe_script(R"(
            local type, error = type, error
            return function(api, module, name, timestamp)
                local fn = module[name]
                if fn == nil then return false end
                if type(fn) ~= 'function' then error(name .. ': function or nil expected') end
                if name == 'tick_heat' then fn(api, timestamp) else fn(api) end
                return true
            end
        )", sol::script_pass_on_error).get<sol::protected_function>();
        asyncDispatch = lua.safe_script(R"(
            local type, error = type, error
            return function(fn)
                local result = fn()
                if type(result) ~= 'boolean' then error('safeAsyncTask: boolean result expected') end
                return result
            end
        )", sol::script_pass_on_error).get<sol::protected_function>();

        sol::table preload = package["preload"];
        for (auto const& [id, source] : packs.dataScripts()) {
            std::string name = moduleName(id);
            preload[name]    = [this, name, source = source](sol::variadic_args) -> sol::object {
                auto result = lua.safe_script(source, sol::script_pass_on_error, "@" + name, sol::load_mode::text);
                if (!result.valid()) {
                    sol::error err = result;
                    warnOnce("load:" + name, "Failed to load script " + name + ": " + err.what());
                    return sol::lua_nil;
                }
                return result.get<sol::object>();
            };
        }
        lua_sethook(lua.lua_state(), countHook, LUA_MASKCOUNT, HookInterval);
    }

    void registerApi() {
        lua.new_usertype<ScriptApi>(
            "GunScriptApi",
            sol::no_constructor,
            "getReloadTime",
            [](ScriptApi& a) { a.refreshView(); return std::max<int64_t>(a.reloadTimeMs, 0); },
            "getReloadStateType",
            [](ScriptApi& a) { a.refreshView(); return static_cast<int>(a.reloadState); },
            "getNeededAmmoAmount",
            live(&ScriptApi::getNeededAmmoAmount),
            "getAmmoAmount",
            live(&ScriptApi::getAmmoAmount),
            "getAmmoCountInMagazine",
            live(&ScriptApi::getAmmoAmount),
            "getMaxAmmoCount",
            live(&ScriptApi::getMaxAmmoCount),
            "getMagExtentLevel",
            live(&ScriptApi::getMagExtentLevel),
            "getBoltByInt", live(&ScriptApi::getBoltByInt),
            "unloadAmmo",
            [](ScriptApi& a, sol::object barrel, sol::object amount) {
                a.refreshView();
                int result = a.unloadAmmo(luaJInt(barrel), luaJInt(amount));
                a.commitView();
                return result;
            },
            "hasAmmoInBarrel",
            live(&ScriptApi::hasAmmoInBarrel),
            "setAmmoInBarrel",
            [](ScriptApi& a, sol::object value) { a.refreshView(); a.setAmmoInBarrel(luaJBoolean(value)); a.commitView(); },
            "putAmmoInMagazine",
            live(&ScriptApi::putAmmoInMagazine),
            "removeAmmoFromMagazine",
            live(&ScriptApi::removeAmmoFromMagazine),
            "consumeAmmoFromPlayer",
            live(&ScriptApi::consumeAmmoFromPlayer),
            "hasAmmoToConsume",
            live(&ScriptApi::hasAmmoToConsume),
            "isReloadingNeedConsumeAmmo",
            live(&ScriptApi::isReloadingNeedConsumeAmmo),
            "isShootingNeedConsumeAmmo",
            [](ScriptApi& a) { a.refreshView(); return a.consumesAmmo; },
            "useInventoryAmmo",
            live(&ScriptApi::useInventoryAmmo),
            "reduceAmmoOnce",
            live(&ScriptApi::reduceAmmoOnce),
            "useDummyAmmo",
            live(&ScriptApi::useDummyAmmo),
            "getDummyAmmoAmount",
            live(&ScriptApi::getDummyAmmoAmount),
            "getFireMode",
            live(&ScriptApi::getFireMode),
            "hasChargeData", live(&ScriptApi::hasChargeData),
            "getChargeProgress", live(&ScriptApi::getChargeProgress),
            "getMaxCharge", live(&ScriptApi::getMaxCharge),
            "getFireThreshold", live(&ScriptApi::getFireThreshold),
            "getChargeRatio", live(&ScriptApi::getChargeRatio),
            "getAimingProgress",
            [](ScriptApi& a) { a.refreshView(); return a.aimingProgress; },
            "getCurrentTimestamp",
            &ScriptApi::getCurrentTimestamp,
            "getShootInterval",
            live(&ScriptApi::getShootInterval),
            "getLastShootTimestamp",
            &ScriptApi::getLastShootTimestamp,
            "adjustShootInterval",
            [](ScriptApi& a, sol::object alpha) { a.adjustShootInterval(luaJLong(alpha)); },
            "shootOnce",
            [this](ScriptApi& a, sol::object consume) { shootOnce(a, luaJBoolean(consume)); },
            "safeAsyncTask",
            [this](ScriptApi& a, sol::object fn, sol::object delay, sol::object period, sol::object cycles) {
                if (spreading) throw sol::error("calcSpread: scheduling tasks is not permitted");
                if (fn.get_type() != sol::type::function) throw sol::error("safeAsyncTask: function expected");
                auto callback = fn.as<sol::protected_function>();
                auto owned = std::make_shared<ScriptApi>(a);
                schedule(a, [this, owned, callback] {
                    if (owned->alive && !owned->alive()) return false;
                    owned->refreshView();
                    instructionBudget = InstructionLimit;
                    auto result = asyncDispatch(callback);
                    if (!result.valid()) { report(*owned, "safe_async_task", sol::error(result).what()); return false; }
                    return result.get<bool>();
                }, luaJLong(delay), luaJLong(period), luaJInt(cycles), gun::CycleTasks::Kind::Async);
            },
            "getBoltTime",
            live(&ScriptApi::getBoltTime),
            "adjustBoltTime",
            live(&ScriptApi::adjustBoltTime),
            "getAttachment",
            live(&ScriptApi::getAttachment),
            "hasHeatData", live(&ScriptApi::hasHeatData),
            "getHeatAmount", live(&ScriptApi::getHeatAmount),
            "setHeatAmount", live(&ScriptApi::setHeatAmount),
            "isOverheatLocked", live(&ScriptApi::isOverheatLocked),
            "setOverheatLocked",
            [](ScriptApi& a, sol::object value) { a.refreshView(); a.setOverheatLocked(luaJBoolean(value)); a.commitView(); },
            "getHeatMax", live(&ScriptApi::getHeatMax),
            "getHeatPerShot", live(&ScriptApi::getHeatPerShot),
            "getHeatMinRpm", live(&ScriptApi::getHeatMinRpm),
            "getHeatMaxRpm", live(&ScriptApi::getHeatMaxRpm),
            "getHeatMinInaccuracy", live(&ScriptApi::getHeatMinInaccuracy),
            "getHeatMaxInaccuracy", live(&ScriptApi::getHeatMaxInaccuracy),
            "getOverheatTime", live(&ScriptApi::getOverheatTime),
            "getCoolingDelay", live(&ScriptApi::getCoolingDelay),
            "calcHeatReduction",
            [](ScriptApi& a, sol::object timestamp) { a.refreshView(); return a.calcHeatReduction(luaJLong(timestamp)); },
            "handleShootHeat", live(&ScriptApi::handleShootHeat),
            "getScriptParams",
            [this](ScriptApi& a, sol::this_state) -> sol::table { return paramsFor(a); },
            "cacheScriptData",
            [this](ScriptApi& a, sol::object value) { scriptData[a.shooterKey] = value; },
            "getCachedScriptData",
            [this](ScriptApi& a, sol::this_state s) -> sol::object {
                auto it = scriptData.find(a.shooterKey);
                return it == scriptData.end() ? sol::make_object(s, sol::lua_nil) : it->second;
            }
        );
    }

    sol::table paramsFor(ScriptApi const& a) {
        auto it = scriptParams.find(a.gunId);
        if (it != scriptParams.end()) return it->second;
        sol::object value = a.data->scriptParam.is_object() ? toLua(lua, a.data->scriptParam) : sol::make_object(lua, lua.create_table());
        sol::table  table = value.as<sol::table>();
        scriptParams.emplace(a.gunId, table);
        return table;
    }

    std::optional<sol::table> script(pack::ResourceId const& id) {
        std::string name = moduleName(id);
        if (auto it = scripts.find(name); it != scripts.end()) return it->second;
        std::optional<sol::table> table;
        if (packs.dataScripts().contains(id)) {
            instructionBudget = InstructionLimit;
            sol::protected_function require = lua["require"];
            auto                    result  = require(name);
            if (!result.valid()) {
                sol::error err = result;
                warnOnce("require:" + name, "Failed to load script " + name + ": " + err.what());
            } else if (result.get_type() == sol::type::table) {
                table = result.get<sol::table>();
            } else {
                warnOnce("require:" + name, "Script " + name + " does not return a table");
            }
        }
        scripts.emplace(name, table);
        return table;
    }

    // The gun's script function, or nothing if the gun has no script or the script lacks it.
    std::optional<sol::protected_function> function(ScriptApi const& a, char const* name) {
        if (!a.data->script) return std::nullopt;
        auto table = script(*a.data->script);
        if (!table) return std::nullopt;
        sol::object fn = (*table)[name];
        if (fn.get_type() != sol::type::function) return std::nullopt;
        return fn.as<sol::protected_function>();
    }

    template <class... Args>
    sol::protected_function_result call(ScriptApi& a, sol::protected_function const& fn, char const* name, Args&&... args) {
        instructionBudget = InstructionLimit;
        auto owned = std::make_shared<ScriptApi>(a);
        auto result = fn(owned, std::forward<Args>(args)...);
        a = *owned;
        if (!result.valid()) {
            sol::error err = result;
            warnOnce(
                std::string(name) + ":" + a.gunId.toString(),
                "Script " + a.data->script->toString() + " " + name + " failed for " + a.gunId.toString() + ": " + err.what()
            );
        }
        return result;
    }

    bool bolt(ScriptApi& a, char const* name, bool start) {
        auto table = a.data->script ? script(*a.data->script) : std::nullopt;
        if (!table) return start || defaultTickBolt(a);
        auto result = call(a, boltDispatch, name, *table, name);
        if (!result.valid()) return false;
        if (result.get_type() == sol::type::nil) return start || defaultTickBolt(a);
        return result.get<bool>();
    }

    void report(ScriptApi const& a, char const* name, std::string const& error) {
        warnOnce(std::string(name) + ":" + a.gunId.toString(), "Script " +
            (a.data->script ? a.data->script->toString() : "<default>") + " " + name + " failed for " + a.gunId.toString() + ": " + error);
    }
    gun::CycleTasks& scheduler(int64_t key) {
        auto& ptr = tasks[key];
        if (!ptr) ptr = std::make_unique<gun::CycleTasks>(clock);
        return *ptr;
    }
    void schedule(ScriptApi& a, gun::CycleTasks::Task task, int64_t delay, int64_t period, int cycles, gun::CycleTasks::Kind kind) {
        if (debug::scripttaskdiag::enabled.load(std::memory_order_relaxed) && diagnostic)
            task = diagnosticTask(a, std::move(task), delay, period, cycles, kind);
        if (!scheduler(a.shooterKey).add(std::move(task), delay, period, cycles, kind))
            report(a, "task_limit", "256 scheduled tasks per player exceeded");
    }
    void shootOnce(ScriptApi& a, bool consume) {
        if (spreading) throw sol::error("calcSpread: recursive shots are not permitted");
        a.refreshView();
        // Java checks life/hold inside the immediate first cycle, not here.
        auto mode = a.fireMode;
        auto cycles = mode == pack::FireMode::Burst ? a.data->burst.count : 1;
        auto period = mode == pack::FireMode::Burst ? gun::burstShootIntervalMs(*a.data) : 1;
        auto body = a.prepareRound ? a.prepareRound(a, consume) : gun::CycleTasks::Task{};
        if (!body) return;
        schedule(a, std::move(body), 0, period, cycles, gun::CycleTasks::Kind::Shot);
        a.refreshView(); // immediate cycle's ammo is visible to the next script statement
    }
    void dispatchVoid(ScriptApi& a, char const* name, int64_t timestamp, bool shoot) {
        auto table = a.data->script ? script(*a.data->script) : std::nullopt;
        if (!table) { if (shoot) shootOnce(a, a.consumesAmmo); return; }
        auto result = call(a, voidDispatch, name, *table, name, timestamp);
        if (result.valid() && !result.get<bool>() && shoot) shootOnce(a, a.consumesAmmo);
    }
    bool dispatchHeat(ScriptApi& a, char const* name, int64_t timestamp, bool shot) {
        auto fallback = [&] {
            a.refreshView();
            if (shot) a.handleShootHeat(); else a.defaultTickHeat(timestamp);
            a.commitView();
        };
        auto table = a.data->script ? script(*a.data->script) : std::nullopt;
        if (!table) { fallback(); return true; }
        auto result = call(a, voidDispatch, name, *table, name, timestamp);
        if (result.valid() && !result.get<bool>()) fallback();
        return result.valid();
    }
};

GunLogic::GunLogic(pack::GunPackRegistry const& packs, LogFn warn, gun::CycleTasks::Clock clock, LogFn diagnostic)
: mImpl(std::make_unique<Impl>(packs, std::move(warn), std::move(clock), std::move(diagnostic))) {}

GunLogic::~GunLogic() = default;

ReloadStartResult GunLogic::startReload(ScriptApi& api) {
    api.logic = this;
    auto table = api.data->script ? mImpl->script(*api.data->script) : std::nullopt;
    if (!table) return ReloadStartResult::Started;
    auto result = mImpl->call(api, mImpl->boltDispatch, "start_reload", *table, "start_reload");
    // LivingEntityReload.java:72-83: a thrown checkboolean/runtime/lookup error
    // skips the explicit-false reset. Preserve that state, not Lua truthiness.
    if (!result.valid()) return ReloadStartResult::Error;
    if (result.get_type() == sol::type::nil) return ReloadStartResult::Started; // absent hook defaults true
    return result.get<bool>() ? ReloadStartResult::Started : ReloadStartResult::Refused;
}

gun::ReloadState GunLogic::tickReload(ScriptApi& api) {
    api.logic = this;
    auto fn   = mImpl->function(api, "tick_reload");
    if (!fn) return defaultTickReload(api);
    auto result = mImpl->call(api, *fn, "tick_reload");
    if (!result.valid() || result.return_count() < 2) return {};
    // LuaJ checkint / checklong truncate numbers.
    sol::object typeValue  = result[0];
    sol::object countValue = result[1];
    if (typeValue.get_type() != sol::type::number || countValue.get_type() != sol::type::number) return {};
    auto type = gun::reloadStateFromOrdinal(static_cast<int>(std::trunc(typeValue.as<double>())));
    if (!type) return {};
    return {*type, static_cast<int64_t>(std::trunc(countValue.as<double>()))};
}

void GunLogic::interruptReload(ScriptApi& api) {
    api.logic = this;
    if (auto fn = mImpl->function(api, "interrupt_reload")) mImpl->call(api, *fn, "interrupt_reload");
}

void GunLogic::clearScriptData(int64_t shooterKey) { mImpl->scriptData.erase(shooterKey); }

bool GunLogic::loadScript(pack::ResourceId const& id) { return mImpl->script(id).has_value(); }

bool GunLogic::startBolt(ScriptApi& api) {
    api.logic = this;
    return mImpl->bolt(api, "start_bolt", true);
}

bool GunLogic::tickBolt(ScriptApi& api) {
    api.logic = this;
    return mImpl->bolt(api, "tick_bolt", false);
}

void GunLogic::shoot(ScriptApi& api, int64_t triggerTimestamp, uint64_t serverTick) {
    api.logic = this;
    if (debug::scripttaskdiag::enabled.load(std::memory_order_relaxed) && mImpl->diagnostic) {
        if (serverTick) mImpl->diagnosticTick = serverTick;
        Impl::DiagnosticScope scope(mImpl->diagnosticContext, mImpl->beginDiagnostic(api, triggerTimestamp));
        mImpl->dispatchVoid(api, "shoot", 0, true);
    } else mImpl->dispatchVoid(api, "shoot", 0, true);
}
void GunLogic::diagnosticPump(uint64_t tick) {
    if (!debug::scripttaskdiag::enabled.load(std::memory_order_relaxed)) return;
    auto& m = *mImpl;
    auto revision = debug::scripttaskdiag::revision.load(std::memory_order_relaxed);
    if (m.diagnosticRevision != revision) { m.lastDiagnosticPump = -1; m.diagnosticRevision = revision; }
    m.diagnosticTick = tick;
    auto now = Impl::monoMs();
    if (m.diagnostic && m.lastDiagnosticPump >= 0 && now-m.lastDiagnosticPump > 75)
        m.diagnostic(std::format("[taskdiag] tick_gap gap_ms={}", now-m.lastDiagnosticPump));
    m.lastDiagnosticPump = now;
}
void GunLogic::diagnosticShot(int64_t key) {
    if (debug::scripttaskdiag::enabled.load(std::memory_order_relaxed) && mImpl->diagnostic) mImpl->diagnosticShot(key);
}
gun::SpreadResult GunLogic::calcSpread(ScriptApi& api, int pellet, float inaccuracy, gun::SpreadBudget& budget) {
    using gun::SpreadStatus;
    auto& m = *mImpl;
    api.logic = this;
    if (!api.data || !api.data->script) return {};
    if ((api.alive && !api.alive()) || (api.sameHold && !api.sameHold())) return {SpreadStatus::Error};
    if (m.spreading || pellet < 0 || !std::isfinite(inaccuracy) || budget.remaining <= 0 || ++budget.calls > gun::SpreadBudget::MaxCalls) {
        m.report(api, "calcSpread", "cycle spread budget or lifecycle rejected");
        return {SpreadStatus::Error};
    }
    auto table = m.script(*api.data->script);
    if (!table) return {};
    int previous = m.instructionBudget;
    // Nested in shoot/tick_heat/async: charge consumed instructions to the outer
    // callback as well; never reset its remaining budget for each pellet.
    int initial = std::min(budget.remaining, gun::SpreadBudget::PerPellet);
    m.instructionBudget = initial;
    m.spreading = true;
    auto state = m.lua.lua_state();
    auto hook = lua_gethook(state);
    int hookMask = lua_gethookmask(state), hookCount = lua_gethookcount(state);
    lua_sethook(state, spreadCountHook, LUA_MASKCOUNT, SpreadHookInterval);
    auto owned = std::make_shared<ScriptApi>(api);
    auto result = m.spreadDispatch(owned, *table, pellet, inaccuracy);
    lua_sethook(state, hook, hookMask, hookCount);
    m.spreading = false;
    int used = std::max(SpreadHookInterval, initial - m.instructionBudget);
    budget.remaining = std::max(0, budget.remaining - used);
    m.instructionBudget = std::max(0, previous - used);
    api = *owned;
    if (!result.valid()) {
        m.report(api, "calcSpread", sol::error(result).what());
        return {SpreadStatus::Error};
    }
    if (result.get_type() == sol::type::nil) return {};
    glm::dvec2 offset{result.get<double>(0), result.get<double>(1)};
    if (!gun::validSpreadOffset(offset)) { m.report(api, "calcSpread", "non-finite offsets"); return {SpreadStatus::Error}; }
    return {SpreadStatus::Override, offset};
}
bool GunLogic::hasUnloadAmmoScript(pack::GunData const& data) {
    auto table = data.script ? mImpl->script(*data.script) : std::nullopt;
    if (!table) return false;
    mImpl->instructionBudget = InstructionLimit;
    auto result = mImpl->unloadCapability(*table);
    if (!result.valid()) {
        sol::error error = result;
        mImpl->warnOnce("unload-capability:" + data.script->toString(), error.what());
        return false;
    }
    return result.get<bool>();
}
bool GunLogic::canUnloadAmmo(pack::GunData const& data) {
    return gun::canUnloadAmmo(data, hasUnloadAmmoScript(data));
}
bool GunLogic::unloadAmmo(ScriptApi& api) {
    api.logic = this;
    if (!canUnloadAmmo(*api.data)) return false;
    auto fallback = [&] { api.refreshView(); api.unloadAmmo(1, -1); api.commitView(); };
    auto table = api.data->script ? mImpl->script(*api.data->script) : std::nullopt;
    if (!table) { fallback(); return true; }
    auto result = mImpl->call(api, mImpl->unloadDispatch, "unload_ammo", *table);
    if (!result.valid()) return false;
    if (!result.get<bool>()) fallback();
    return true;
}
void GunLogic::tickHeat(ScriptApi& api, int64_t timestamp) { api.logic = this; mImpl->dispatchHeat(api, "tick_heat", timestamp, false); }
bool GunLogic::handleShootHeat(ScriptApi& api) { api.logic = this; return mImpl->dispatchHeat(api, "handle_shoot_heat", 0, true); }
void GunLogic::tickTasks(int64_t key) {
    if (debug::scripttaskdiag::enabled.load(std::memory_order_relaxed)) {
        auto owner = mImpl->diagnosticOwners.find(key);
        if (owner != mImpl->diagnosticOwners.end()) ++owner->second->pumps;
    }
    auto found = mImpl->tasks.find(key);
    if (found != mImpl->tasks.end()) found->second->tick();
}
void GunLogic::clearTasks(int64_t key) {
    mImpl->diagnosticOwners.erase(key);
    auto found = mImpl->tasks.find(key);
    if (found != mImpl->tasks.end()) found->second->clear();
}
void GunLogic::removeShooter(int64_t key) {
    mImpl->diagnosticOwners.erase(key);
    mImpl->tasks.erase(key);
    mImpl->scriptData.erase(key);
}
void GunLogic::cancelShots(int64_t key) {
    auto found = mImpl->tasks.find(key);
    if (found != mImpl->tasks.end()) found->second->cancelShots();
}
bool GunLogic::pendingShots(int64_t key) const {
    auto found = mImpl->tasks.find(key);
    return found != mImpl->tasks.end() && found->second->pendingShots();
}

} // namespace tacz::lua
