#pragma once

namespace tacz::input {

struct HandoffDecision {
    bool releaseVanilla;
    bool takeOver;
};

// Only transfer an outstanding vanilla press when entering a gun selection.
constexpr HandoffDecision handoffDecision(
    bool physicalDown,
    bool swallowed,
    bool switchedToGun,
    bool gameplay,
    bool enabled,
    bool reentrant
) {
    bool const transfer = physicalDown && !swallowed && switchedToGun && gameplay && enabled && !reentrant;
    return {transfer, transfer};
}

} // namespace tacz::input
