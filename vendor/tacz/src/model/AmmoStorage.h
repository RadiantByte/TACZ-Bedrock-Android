#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include <nlohmann/json.hpp>

namespace tacz::model::ammostorage {

inline constexpr int IronCapacityStacks    = 216;
inline constexpr int GoldCapacityStacks    = 432;
inline constexpr int DiamondCapacityStacks = 864;
inline constexpr int MaxAmmoTypes          = 27;
inline constexpr int MaxStackSizeDefault   = 64;

inline constexpr uint32_t FillGreenRgb = 0x65A85C;
inline constexpr uint32_t FillAmberRgb = 0xD7A744;
inline constexpr uint32_t FillRedRgb   = 0xC45A48;

enum class FillLevel : uint8_t {
    Normal  = 0, // < 75%
    Warning = 1, // 75% .. < 100%
    Full    = 2, // >= 100%
};

constexpr FillLevel classifyFillLevel(int64_t usedStacks, int capacityStacks) {
    if (capacityStacks <= 0) return FillLevel::Normal;
    if (usedStacks >= static_cast<int64_t>(capacityStacks)) return FillLevel::Full;
    // usedStacks / capacityStacks >= 0.75  <=>  usedStacks * 4 >= capacityStacks * 3
    if (usedStacks > 0 && usedStacks * 4 >= static_cast<int64_t>(capacityStacks) * 3) {
        return FillLevel::Warning;
    }
    return FillLevel::Normal;
}

constexpr uint32_t fillColorRgb(int64_t usedStacks, int capacityStacks) {
    switch (classifyFillLevel(usedStacks, capacityStacks)) {
    case FillLevel::Full:    return FillRedRgb;
    case FillLevel::Warning: return FillAmberRgb;
    case FillLevel::Normal:  return FillGreenRgb;
    }
    return FillGreenRgb;
}

struct AmmoVariantKey {
    std::string ammoId;
    std::string userDataJson;
    bool operator==(AmmoVariantKey const&) const = default;
};

struct AmmoStorageEntry {
    int            id        = 0;
    AmmoVariantKey key;
    int64_t        count     = 0;
    int            stackSize = MaxStackSizeDefault;
    int            sort      = std::numeric_limits<int>::max();
    bool operator==(AmmoStorageEntry const&) const = default;
};

struct ExtractedAmmo {
    int64_t     count = 0;
    std::string userDataJson;
    bool operator==(ExtractedAmmo const&) const = default;
};

namespace detail {

constexpr int64_t saturatedAdd(int64_t left, int64_t right) {
    if (right <= 0) return left;
    return left > std::numeric_limits<int64_t>::max() - right
             ? std::numeric_limits<int64_t>::max()
             : left + right;
}

constexpr int64_t saturatedMul(int64_t left, int64_t right) {
    if (left <= 0 || right <= 0) return 0;
    return left > std::numeric_limits<int64_t>::max() / right
             ? std::numeric_limits<int64_t>::max()
             : left * right;
}

inline bool entryLess(AmmoStorageEntry const& a, AmmoStorageEntry const& b) {
    return std::tie(a.sort, a.key.ammoId, a.key.userDataJson)
         < std::tie(b.sort, b.key.ammoId, b.key.userDataJson);
}

} // namespace detail

struct AmmoStorageState {
    int                           capacityStacks = IronCapacityStacks;
    std::vector<AmmoStorageEntry> entries;
    int                           nextEntryId = 1;

    static constexpr int64_t stacksFor(int64_t count, int stackSize) {
        if (count <= 0) return 0;
        int64_t const ss = static_cast<int64_t>(std::max(1, stackSize));
        return 1 + (count - 1) / ss;
    }

    [[nodiscard]] int64_t usedStacks() const {
        int64_t used = 0;
        for (auto const& entry : entries) {
            used = detail::saturatedAdd(used, stacksFor(entry.count, entry.stackSize));
        }
        return used;
    }

    [[nodiscard]] int usedTypes() const {
        return static_cast<int>(entries.size());
    }

    [[nodiscard]] int findIndexByKey(AmmoVariantKey const& key) const {
        for (size_t i = 0; i < entries.size(); ++i) {
            if (entries[i].key == key) return static_cast<int>(i);
        }
        return -1;
    }

    [[nodiscard]] int findIndexById(int entryId) const {
        for (size_t i = 0; i < entries.size(); ++i) {
            if (entries[i].id == entryId) return static_cast<int>(i);
        }
        return -1;
    }

    // Exact match to AmmoStorageInventory.getRemainingCapacity (lines 66-83).
    [[nodiscard]] int64_t remainingCapacity(AmmoVariantKey const& key, int stackSize) const {
        if (key.ammoId.empty()) return 0;
        int const idx = findIndexByKey(key);
        if (idx < 0 && static_cast<int>(entries.size()) >= MaxAmmoTypes) {
            return 0;
        }
        int64_t const used = usedStacks();
        int const     cap  = std::max(0, capacityStacks);
        if (used > static_cast<int64_t>(cap)) {
            return 0;
        }
        int64_t const count           = idx < 0 ? 0 : entries[static_cast<size_t>(idx)].count;
        int const     ss              = std::max(1, stackSize);
        int64_t const availableStacks = static_cast<int64_t>(cap) - used + stacksFor(count, ss);
        int64_t const totalItems      = detail::saturatedMul(availableStacks, static_cast<int64_t>(ss));
        return std::max<int64_t>(0, totalItems - count);
    }

    int64_t insert(
        AmmoVariantKey const& key,
        int64_t               amount,
        int                   stackSize = MaxStackSizeDefault,
        int                   sort      = std::numeric_limits<int>::max()
    ) {
        if (key.ammoId.empty() || amount <= 0) return 0;
        int const     ss       = std::max(1, stackSize);
        int64_t const rem      = remainingCapacity(key, ss);
        int64_t const inserted = std::min(amount, rem);
        if (inserted <= 0) return 0;

        int const idx = findIndexByKey(key);
        if (idx >= 0) {
            auto& entry     = entries[static_cast<size_t>(idx)];
            entry.count     = detail::saturatedAdd(entry.count, inserted);
            entry.stackSize = ss;
            entry.sort      = sort;
        } else {
            entries.push_back(AmmoStorageEntry{
                nextEntryId++,
                key,
                inserted,
                ss,
                sort,
            });
        }
        sortEntries();
        return inserted;
    }

    int64_t extractEntry(int entryId, int64_t maxAmount) {
        if (maxAmount <= 0) return 0;
        int const idx = findIndexById(entryId);
        if (idx < 0) return 0;
        auto&         entry     = entries[static_cast<size_t>(idx)];
        int64_t const extracted = std::min(maxAmount, entry.count);
        entry.count -= extracted;
        if (entry.count <= 0) {
            entries.erase(entries.begin() + idx);
        }
        return extracted;
    }

    ExtractedAmmo extractByAmmoId(std::string_view ammoId, int64_t maxAmount) {
        if (ammoId.empty() || maxAmount <= 0) return {};
        for (size_t i = 0; i < entries.size(); ++i) {
            if (entries[i].key.ammoId == ammoId) {
                int64_t const extracted = std::min(maxAmount, entries[i].count);
                std::string   userData  = entries[i].key.userDataJson;
                entries[i].count -= extracted;
                if (entries[i].count <= 0) {
                    entries.erase(entries.begin() + static_cast<ptrdiff_t>(i));
                }
                return {extracted, std::move(userData)};
            }
        }
        return {};
    }

    [[nodiscard]] int comparatorSignal() const {
        int64_t const used = usedStacks();
        int64_t const cap  = static_cast<int64_t>(std::max(1, capacityStacks));
        if (used <= 0) return 0;
        return std::clamp(static_cast<int>(14LL * std::min<int64_t>(used, cap) / cap + 1), 0, 15);
    }

    void sortEntries() {
        std::sort(entries.begin(), entries.end(), detail::entryLess);
    }

    // Exact match to AmmoStorageScreen.java:141-158.
    static std::string formatCompactCount(int64_t count) {
        if (count < 0) count = 0;
        auto fmt = [](int64_t c, int64_t unit, char suffix) {
            int64_t const whole   = c / unit;
            int64_t const decimal = (c % unit) / (unit / 10);
            if (decimal == 0 || whole >= 10) {
                return std::to_string(whole) + suffix;
            }
            return std::to_string(whole) + "." + std::to_string(decimal) + suffix;
        };
        if (count >= 1'000'000'000LL) return fmt(count, 1'000'000'000LL, 'b');
        if (count >= 1'000'000LL) return fmt(count, 1'000'000LL, 'm');
        if (count >= 1'000LL) return fmt(count, 1'000LL, 'k');
        return std::to_string(count);
    }
};

inline std::string encodeJson(AmmoStorageState const& state) {
    nlohmann::json root = nlohmann::json::object();
    root["cap"]         = state.capacityStacks;
    root["nextId"]      = state.nextEntryId;
    nlohmann::json arr  = nlohmann::json::array();
    for (auto const& e : state.entries) {
        if (e.key.ammoId.empty() || e.count <= 0) continue;
        nlohmann::json item = nlohmann::json::object();
        item["id"]          = e.id;
        item["ammo"]        = e.key.ammoId;
        if (!e.key.userDataJson.empty()) item["tag"] = e.key.userDataJson;
        item["count"]       = e.count;
        item["stack"]       = std::max(1, e.stackSize);
        if (e.sort != std::numeric_limits<int>::max()) item["sort"] = e.sort;
        arr.push_back(std::move(item));
    }
    root["entries"] = std::move(arr);
    return root.dump();
}

inline std::optional<AmmoStorageState> decodeJson(
    std::string_view jsonText,
    int              capacityStacksOverride = -1
) {
    auto parsed = nlohmann::json::parse(jsonText, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) return std::nullopt;

    AmmoStorageState state;
    if (capacityStacksOverride > 0) {
        state.capacityStacks = capacityStacksOverride;
    } else if (auto it = parsed.find("cap"); it != parsed.end() && it->is_number_integer()) {
        int const cap = it->get<int>();
        if (cap > 0) state.capacityStacks = cap;
    }

    int maxSeenId = 0;
    if (auto it = parsed.find("nextId"); it != parsed.end() && it->is_number_integer()) {
        state.nextEntryId = std::max(1, it->get<int>());
    }

    if (auto arrIt = parsed.find("entries"); arrIt != parsed.end() && arrIt->is_array()) {
        for (auto const& item : *arrIt) {
            if (!item.is_object()) continue;
            auto ammoIt  = item.find("ammo");
            auto countIt = item.find("count");
            if (ammoIt == item.end() || !ammoIt->is_string() || countIt == item.end() || !countIt->is_number_integer()) {
                continue;
            }
            std::string const& ammoId = ammoIt->get_ref<std::string const&>();
            int64_t const      count  = countIt->get<int64_t>();
            if (ammoId.empty() || count <= 0) continue;

            AmmoVariantKey key;
            key.ammoId = ammoId;
            if (auto tagIt = item.find("tag"); tagIt != item.end() && tagIt->is_string()) {
                key.userDataJson = tagIt->get<std::string>();
            }
            int stackSize = MaxStackSizeDefault;
            if (auto ssIt = item.find("stack"); ssIt != item.end() && ssIt->is_number_integer()) {
                stackSize = std::max(1, ssIt->get<int>());
            }
            int sort = std::numeric_limits<int>::max();
            if (auto sortIt = item.find("sort"); sortIt != item.end() && sortIt->is_number_integer()) {
                sort = sortIt->get<int>();
            }
            int id = 0;
            if (auto idIt = item.find("id"); idIt != item.end() && idIt->is_number_integer()) {
                id = idIt->get<int>();
            }

            // Preserve saved stock even if over capacity (Java AmmoStorageInventory.load parity).
            int const existing = state.findIndexByKey(key);
            if (existing >= 0) {
                state.entries[static_cast<size_t>(existing)].count =
                    detail::saturatedAdd(state.entries[static_cast<size_t>(existing)].count, count);
            } else if (static_cast<int>(state.entries.size()) < MaxAmmoTypes) {
                if (id <= 0) id = state.nextEntryId++;
                maxSeenId = std::max(maxSeenId, id);
                state.entries.push_back(AmmoStorageEntry{id, std::move(key), count, stackSize, sort});
            }
        }
    }

    state.nextEntryId = std::max(state.nextEntryId, maxSeenId + 1);
    state.sortEntries();
    return state;
}

} // namespace tacz::model::ammostorage
