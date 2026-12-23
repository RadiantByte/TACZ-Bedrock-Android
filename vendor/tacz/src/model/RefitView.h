#pragma once

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <optional>

// Shared state of the refit screen's 3D view, the port of Java's RefitTransform.
// The screen writes it (open/close, which slot's view to show); the first-person gun renderer reads it
// and blends the gun toward the gun model's refit_view / refit_<type>_view positioning nodes.
// Neither side includes the other: this header is the whole interface.
namespace tacz::model::refitview {

inline constexpr int None = -1;       // the whole gun (refit_view); otherwise an index into gun::AttachmentTypes (0..5)
inline constexpr int SlotCount = 6;
inline constexpr float TransitionSeconds = 0.25f; // Java REFIT_SCREEN_TRANSFORM_TIMES
inline constexpr int64_t MaxStepMs = 100;         // a stalled frame must not skip an animation

// Java Easing.easeOutCubic.
inline float easeOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    float u = 1 - t;
    return 1 - u * u * u;
}

struct Snapshot {
    bool open = false;
    float opening = 0;     // 0 = normal first-person gun, 1 = fully in the refit view
    float transition = 1;  // progress of the from -> to view change
    int from = None, to = None;
    bool active() const { return open || opening > 0; }
};

class Controller {
    mutable std::mutex mutex;
    Snapshot state;
    std::optional<int64_t> last;

public:
    // Called when the screen opens or closes. Opening from fully closed starts at the whole-gun view.
    void setOpen(bool open) {
        std::lock_guard lock(mutex);
        if (open && !state.open && state.opening <= 0) { state.from = state.to = None; state.transition = 1; }
        state.open = open;
    }

    // Java RefitTransform.changeRefitScreenView: only once fully open and not already changing view.
    bool changeView(int type) {
        std::lock_guard lock(mutex);
        if (type < None || type >= SlotCount) return false;
        if (state.transition != 1 || state.opening != 1) return false;
        state.from = state.to;
        state.to = type;
        state.transition = 0;
        return true;
    }

    // Advances both progresses by wall-clock time; safe to call from any number of places per frame.
    Snapshot advance(int64_t nowMs) {
        std::lock_guard lock(mutex);
        if (last && nowMs > *last) {
            float step = static_cast<float>(std::min(nowMs - *last, MaxStepMs)) / (TransitionSeconds * 1000.f);
            state.opening = std::clamp(state.opening + (state.open ? step : -step), 0.f, 1.f);
            state.transition = std::min(1.f, state.transition + step);
        }
        if (!last || nowMs > *last) last = nowMs;
        if (!state.open && state.opening <= 0) {
            state.from = state.to = None;
            state.transition = 1;
            last.reset(); // the next use starts from a zero step, not from a long idle gap
        }
        return state;
    }

    Snapshot snapshot() const {
        std::lock_guard lock(mutex);
        return state;
    }

    void reset() {
        std::lock_guard lock(mutex);
        state = {};
        last.reset();
    }
};

inline Controller& controller() {
    static Controller instance;
    return instance;
}

} // namespace tacz::model::refitview
