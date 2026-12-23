#pragma once

#include <atomic>

namespace tacz::gun::taskpump {

// Process-local A/B switch; all task kinds share the same pump cadence.
inline std::atomic<int> mode{2};
constexpr bool secondPump(int value) { return value == 2; }
inline int current() { return mode.load(std::memory_order_relaxed); }
inline bool setMode(int value) {
    if (value != 1 && value != 2) return false;
    mode.store(value, std::memory_order_relaxed);
    return true;
}

} // namespace tacz::gun::taskpump
