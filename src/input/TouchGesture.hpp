#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace tacz::android::touch {

inline constexpr int Down = 0;
inline constexpr int Up = 1;
inline constexpr int Move = 2;
inline constexpr int Cancel = 3;
inline constexpr int PointerDown = 5;
inline constexpr int PointerUp = 6;
inline constexpr int IndexShift = 8;
inline constexpr int MaxPointers = 32;

struct ForwardedEvent {
    std::array<int, MaxPointers> originalIndices{};
    int count = 0;
    int action = Move;
    int64_t downTime = 0;
    bool forward = false;
};

class Gesture {
public:
    ForwardedEvent route(int action, std::span<const int> ids, bool claim, int64_t downTime, int64_t eventTime) {
        const int masked = action & 0xFF;
        const int changed = action >> IndexShift;
        const bool press = masked == Down || masked == PointerDown;
        const bool release = masked == Up || masked == PointerUp;
        if (masked == Down) *this = {};
        if (press && claim) mClaimed |= bit(ids[changed]);

        ForwardedEvent out;
        int remapped = -1;
        for (int index = 0; index < static_cast<int>(ids.size()); ++index) {
            if (mClaimed & bit(ids[index])) continue;
            if (index == changed) remapped = out.count;
            out.originalIndices[out.count++] = index;
        }

        out.action = masked;
        out.forward = out.count > 0 && (!(press || release) || remapped >= 0);
        if (out.forward && (masked == PointerDown || masked == PointerUp)) {
            out.action = out.count == 1
                ? (masked == PointerDown ? Down : Up)
                : masked | (remapped << IndexShift);
        }
        if (out.forward && out.action == Down) mVanillaDownTime = masked == Down ? downTime : eventTime;
        out.downTime = mVanillaDownTime >= 0 ? mVanillaDownTime : downTime;

        if (release) mClaimed &= ~bit(ids[changed]);
        if (out.forward && out.action == Up) mVanillaDownTime = -1;
        if (masked == Cancel || masked == Up) *this = {};

        return out;
    }

private:
    static uint32_t bit(int pointerId) {
        return pointerId >= 0 && pointerId < MaxPointers ? uint32_t{1} << pointerId : 0;
    }

    uint32_t mClaimed = 0;
    int64_t mVanillaDownTime = -1;
};

}
