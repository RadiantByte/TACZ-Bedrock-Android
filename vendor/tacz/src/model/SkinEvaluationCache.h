#pragma once

#include <cstdint>
#include <type_traits>

namespace tacz::model {

struct SkinEvaluationKey {
    uint64_t world = 0, revision = 0;
    uintptr_t client = 0, player = 0, skinRef = 0, owner = 0, control = 0;
    bool operator==(SkinEvaluationKey const&) const = default;
};

enum class SkinEvaluationWork { Refresh, RevalidateNative, CachedFallback };

// Scalar render-thread state. Never stores an engine object or a GPU handle.
struct SkinEvaluationCache {
    static constexpr uint64_t retryMilliseconds = 500;
    SkinEvaluationKey key;
    uint64_t evaluatedAt = 0;
    bool present = false, native = false, ownedPixels = false;

    constexpr SkinEvaluationWork work(SkinEvaluationKey const& current, uint64_t now) const {
        if (!present || key != current || now < evaluatedAt
            || ((!native || !ownedPixels) && now - evaluatedAt >= retryMilliseconds))
            return SkinEvaluationWork::Refresh;
        return native ? SkinEvaluationWork::RevalidateNative : SkinEvaluationWork::CachedFallback;
    }
    constexpr void publish(SkinEvaluationKey current, uint64_t now, bool isNative, bool ownsPixels = false) {
        key = current; evaluatedAt = now; present = true; native = isNative; ownedPixels = ownsPixels;
    }
    constexpr void invalidate() { present = false; }
};

// The callback owns all expensive work. A stable failed result never invokes it.
template <class Evaluate> SkinEvaluationWork evaluateSkinWhenNeeded(SkinEvaluationCache const& cache,
    SkinEvaluationKey const& key, uint64_t now, Evaluate&& evaluate) {
    auto work = cache.work(key, now);
    if (work != SkinEvaluationWork::CachedFallback) evaluate(work);
    return work;
}

constexpr bool skinDiagnosticNeedsWork(uint64_t state, uint64_t loggedState,
    uint64_t request, uint64_t handledRequest) {
    return state != loggedState || request != handledRequest;
}

static_assert(std::is_trivially_copyable_v<SkinEvaluationCache>);
} // namespace tacz::model
