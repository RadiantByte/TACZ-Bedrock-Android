#pragma once
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>

namespace tacz::model {
// Cursor resolution only: at most 16 distinct states per world. Values only;
// never retain a native object or reset on a texture rebind.
class CursorIconDiagnostics {
public:
    bool take(uint64_t generation,std::string const& key) {
        if (!generation) return false;
        if (world!=generation) { clear(); world=generation; }
        return seen.size()<16 && seen.insert(key).second;
    }
    void clear() { seen.clear(); world=0; }
private:
    uint64_t world=0;
    std::set<std::string> seen;
};
} // namespace tacz::model
