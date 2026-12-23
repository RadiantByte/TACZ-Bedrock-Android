#pragma once

#include <algorithm>
#include <vector>

namespace tacz::gun {
// Merge overlapping native query sources without testing/hurting an actor twice.
// Pointer identity is sufficient within this synchronous tick; no ownership retained.
template <class Actor>
bool appendHitCandidate(std::vector<Actor*>& candidates, Actor* candidate) {
    if (!candidate || std::find(candidates.begin(), candidates.end(), candidate) != candidates.end()) return false;
    candidates.push_back(candidate);
    return true;
}
} // namespace tacz::gun
