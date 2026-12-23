#pragma once

namespace tacz::gun {

// A mouse release is swallowed only when its press was swallowed. A release whose
// press reached vanilla (for example a press made with empty hands before switching
// to a gun) must reach vanilla too, otherwise vanilla keeps the button logically
// held and repeats use/attack.
struct SwallowDecision {
    bool cancel;        // cancel this event
    bool pressSwallowed; // new state for the caller's per-button latch
};

inline SwallowDecision swallowDecision(bool down, bool swallowPress, bool pressWasSwallowed) {
    if (down) return {swallowPress, swallowPress};
    return {pressWasSwallowed, false};
}

} // namespace tacz::gun
