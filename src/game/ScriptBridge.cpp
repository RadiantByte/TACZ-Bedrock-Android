#include "ScriptBridge.hpp"

#include <android/log.h>
#include <dlfcn.h>
#include <pl/memory/Hook.hpp>

#include <atomic>
#include <charconv>
#include <chrono>
#include <deque>
#include <mutex>
#include <string>

#include <nlohmann/json.hpp>

namespace tacz::android::scriptBridge {
namespace {

using Clock = std::chrono::steady_clock;
using Json = nlohmann::json;
using namespace std::chrono_literals;

constexpr std::string_view kEntryMarker = "const nativeBridge = globalThis.__taczAndroidBridge_81d2b953;";
constexpr char kBridgeGlobal[] = "__taczAndroidBridge_81d2b953";
constexpr size_t kMaxActions = 32;
constexpr auto kMaxActionAge = 500ms;
constexpr auto kPollTimeout = 2s;

struct JsContext;

struct JsValue {
    uintptr_t payload = 0;
    int64_t tag = 3;
};
constexpr int64_t kJsString = -7;
constexpr int64_t kJsException = 6;
constexpr int kJsPropConfigurable = 1;
constexpr JsValue jsBool(bool value) { return {value ? 1u : 0u, 1}; }

using JsFunction = JsValue (*)(JsContext*, JsValue, int, const JsValue*);
using Eval = JsValue (*)(JsContext*, const char*, size_t, const char*, int);

struct QuickJs {
    JsValue (*global)(JsContext*);
    JsValue (*function)(JsContext*, JsFunction, const char*, int, int, int);
    int (*define)(JsContext*, JsValue, const char*, JsValue, int);
    JsValue (*string)(JsContext*, const char*, size_t);
    const char* (*toString)(JsContext*, size_t*, JsValue, int);
    void (*freeString)(JsContext*, const char*);
    JsValue (*exception)(JsContext*);
    void (*freeValue)(JsContext*, JsValue);
};

struct PendingAction {
    Clock::time_point queued;
    Json data;
};

QuickJs gJs{};
Eval gOriginalEval = nullptr;
void* gEvalTarget = nullptr;
std::mutex gMutex;
JsContext* gContext = nullptr;
std::atomic<bool> gHasWorldScript{false};
SignalHandler gSignal = nullptr;
const void* gPlayer = nullptr;
std::optional<int64_t> gPlayerId;
Clock::time_point gLastPoll{};
std::deque<PendingAction> gPending;

void release(JsContext* ctx, JsValue value) {
    if (value.tag < -9 || value.tag >= 0) return;
    auto* count = reinterpret_cast<int32_t*>(value.payload) - 1;
    if (--*count <= 0) gJs.freeValue(ctx, value);
}

JsValue poll(JsContext* ctx) {
    std::deque<PendingAction> pending;
    int64_t playerId;
    const auto now = Clock::now();
    {
        std::lock_guard lock(gMutex);
        if (ctx != gContext) return {};
        gLastPoll = now;
        if (gPending.empty() || !gPlayerId) return {};
        playerId = *gPlayerId;
        pending.swap(gPending);
    }
    auto actions = Json::array();
    for (auto& entry : pending) {
        if (now - entry.queued <= kMaxActionAge) actions.push_back(std::move(entry.data));
    }
    if (actions.empty()) return {};
    const std::string batch = Json::array({std::to_string(playerId), std::move(actions)}).dump();
    return gJs.string(ctx, batch.data(), batch.size());
}

JsValue deliverSignal(JsContext* ctx, const JsValue* args) {
    if (args[0].tag != kJsString || args[1].tag != kJsString) return jsBool(false);
    size_t idLength = 0;
    const char* id = gJs.toString(ctx, &idLength, args[0], 0);
    if (!id) return {0, kJsException};
    size_t tokenLength = 0;
    const char* token = gJs.toString(ctx, &tokenLength, args[1], 0);
    if (!token) {
        gJs.freeString(ctx, id);
        return {0, kJsException};
    }
    int64_t signalPlayer = 0;
    const auto parsed = std::from_chars(id, id + idLength, signalPlayer);
    bool delivered = false;
    {
        std::lock_guard lock(gMutex);
        if (ctx == gContext && gSignal && gPlayerId && tokenLength <= 1024 &&
            parsed.ec == std::errc{} && parsed.ptr == id + idLength && signalPlayer == *gPlayerId) {
            delivered = gSignal(std::string_view(token, tokenLength));
        }
    }
    gJs.freeString(ctx, token);
    gJs.freeString(ctx, id);
    return jsBool(delivered);
}

JsValue exchange(JsContext* ctx, JsValue, int count, const JsValue* args) noexcept {
    try {
        if (count == 0) return poll(ctx);
        if (count == 2) return deliverSignal(ctx, args);
    } catch (...) {}
    return {};
}

JsValue eval(JsContext* ctx, const char* source, size_t len, const char* filename, int flags) {
    if (source && std::string_view(source, len).starts_with(kEntryMarker)) {
        auto global = gJs.global(ctx);
        auto bridge = gJs.function(ctx, exchange, kBridgeGlobal, 0, 0, 0);
        if (bridge.tag != kJsException && gJs.define(ctx, global, kBridgeGlobal, bridge, kJsPropConfigurable) > 0) {
            std::lock_guard lock(gMutex);
            gContext = ctx;
            gHasWorldScript.store(true, std::memory_order_release);
            gPending.clear();
            gLastPoll = {};
        } else {
            release(ctx, gJs.exception(ctx));
            __android_log_print(ANDROID_LOG_WARN, "TACZ", "Behavior bridge initialization failed");
        }
        release(ctx, global);
    }
    return gOriginalEval(ctx, source, len, filename, flags);
}

}

bool install(uintptr_t engineBase, void* evalTarget, SignalHandler handler) {
    if (gEvalTarget) return true;
    if (!evalTarget || !handler) return false;
    static void* const callbackLibrary = []() -> void* {
        Dl_info self{};
        if (!dladdr(reinterpret_cast<void*>(&exchange), &self)) return nullptr;
        return dlopen(self.dli_fname, RTLD_NOW | RTLD_NOLOAD);
    }();
    if (!callbackLibrary) return false;

    using Api = QuickJs;
    gJs = {
        reinterpret_cast<decltype(Api::global)>(engineBase + 0x7af23d8),
        reinterpret_cast<decltype(Api::function)>(engineBase + 0x7af049c),
        reinterpret_cast<decltype(Api::define)>(engineBase + 0x7afa31c),
        reinterpret_cast<decltype(Api::string)>(engineBase + 0x7aedaa4),
        reinterpret_cast<decltype(Api::toString)>(engineBase + 0x7aef970),
        reinterpret_cast<decltype(Api::freeString)>(engineBase + 0x7aefd64),
        reinterpret_cast<decltype(Api::exception)>(engineBase + 0x7af248c),
        reinterpret_cast<decltype(Api::freeValue)>(engineBase + 0x7af0e00),
    };
    {
        std::lock_guard lock(gMutex);
        gSignal = handler;
    }
    if (pl::memory::hook(evalTarget, reinterpret_cast<void*>(&eval),
                         reinterpret_cast<void**>(&gOriginalEval), pl::memory::HookPriority::Normal) != 0 ||
        !gOriginalEval) {
        std::lock_guard lock(gMutex);
        gSignal = nullptr;
        return false;
    }
    gEvalTarget = evalTarget;
    return true;
}

void remove() {
    if (gEvalTarget) {
        pl::memory::unhook(gEvalTarget, reinterpret_cast<void*>(&eval));
        gEvalTarget = nullptr;
    }
    std::lock_guard lock(gMutex);
    gContext = nullptr;
    gHasWorldScript.store(false, std::memory_order_release);
    gSignal = nullptr;
    gPlayer = nullptr;
    gPlayerId.reset();
    gLastPoll = {};
    gPending.clear();
}

bool hasWorldScript() {
    return gHasWorldScript.load(std::memory_order_acquire);
}

void setLocalPlayer(const void* player, std::optional<int64_t> uniqueId) {
    std::lock_guard lock(gMutex);
    if (gPlayer != player || gPlayerId != uniqueId) {
        gPlayer = player;
        gPlayerId = uniqueId;
        gPending.clear();
    }
}

bool queueAction(Json action) {
    const auto now = Clock::now();
    std::lock_guard lock(gMutex);
    if (!gPlayerId || !gContext || now - gLastPoll > kPollTimeout || gPending.size() >= kMaxActions) return false;
    gPending.push_back({now, std::move(action)});
    return true;
}

}
