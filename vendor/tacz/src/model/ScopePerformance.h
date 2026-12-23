#pragma once

namespace tacz::model::scope {
// Guarded by the renderer's cache mutex. No persistence: each session starts safe.
class PerformanceMode {
    bool merged=false;
public:
    bool mergedRanges() const { return merged; }
    bool set(int value) {
        if (value!=0 && value!=1) return false;
        merged=value==1;
        return true;
    }
};
} // namespace tacz::model::scope
