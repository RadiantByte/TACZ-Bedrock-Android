#pragma once

namespace tacz::gun::melee {
inline constexpr unsigned DiagnosticLines = 32;
inline constexpr unsigned DiagnosticTargets = 8;
inline constexpr unsigned DiagnosticPrefixLines = DiagnosticLines - DiagnosticTargets - 2;
enum class TargetTrace { Silent, Target, Budget };
struct DiagnosticBudget {
    unsigned lines = 0, targets = 0;
    bool truncated = false;
    TargetTrace nextTarget() {
        if (truncated) return TargetTrace::Silent;
        if (targets < DiagnosticTargets && lines < DiagnosticLines - 2) {
            ++targets; ++lines; return TargetTrace::Target;
        }
        truncated = true;
        if (lines < DiagnosticLines - 1) { ++lines; return TargetTrace::Budget; }
        return TargetTrace::Silent;
    }
    bool summary() {
        if (lines >= DiagnosticLines) return false;
        ++lines; return true;
    }
};
} // namespace tacz::gun::melee
