#pragma once

#include <atomic>
#include <cstdint>

namespace tacz::debug::scripttaskdiag {
// Process-local, server command only. Never changes scheduler inputs or pumps.
inline std::atomic_bool enabled{false};
inline std::atomic_uint64_t revision{0};
inline void setEnabled(bool value) {
    if (value) revision.fetch_add(1, std::memory_order_relaxed);
    enabled.store(value, std::memory_order_relaxed);
}
}
