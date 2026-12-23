#pragma once

#include <charconv>
#include <optional>
#include <string_view>
#include <system_error>

#include "pack/ResourceId.h"

namespace tacz::pack {

enum class GiveAmmoError { None, MissingId, InvalidId, InvalidQuotes, InvalidCount, ExtraArguments };

struct GiveAmmoArguments {
    std::optional<ResourceId> id;
    int count = 1;
    GiveAmmoError error = GiveAmmoError::None;
};

inline GiveAmmoArguments parseGiveAmmoArguments(std::string_view text) {
    GiveAmmoArguments result;
    auto fail = [&](GiveAmmoError error) { result.error = error; return result; };
    auto spaceSize = [](std::string_view value) -> size_t {
        if (value.empty()) return 0;
        if (value.starts_with("\xe3\x80\x80")) return 3;
        return value.front() == ' ' || value.front() == '\t' || value.front() == '\r'
            || value.front() == '\n' || value.front() == '\f' || value.front() == '\v' ? 1 : 0;
    };
    auto skipSpace = [&] { while (auto size = spaceSize(text)) text.remove_prefix(size); };
    skipSpace();
    if (text.empty()) return fail(GiveAmmoError::MissingId);
    std::string_view id;
    if (text.front() == '"') {
        text.remove_prefix(1);
        auto end = text.find('"');
        if (end == std::string_view::npos) return fail(GiveAmmoError::InvalidQuotes);
        id = text.substr(0, end);
        text.remove_prefix(end + 1);
        if (!text.empty() && !spaceSize(text)) return fail(GiveAmmoError::InvalidQuotes);
    } else {
        size_t end = 0;
        while (end < text.size() && !spaceSize(text.substr(end))) ++end;
        id = text.substr(0, end);
        text.remove_prefix(end);
        if (id.find('"') != std::string_view::npos) return fail(GiveAmmoError::InvalidQuotes);
    }
    result.id = ResourceId::parse(id);
    if (!result.id) return fail(GiveAmmoError::InvalidId);
    skipSpace();
    if (text.empty()) return result;
    size_t end = 0;
    while (end < text.size() && !spaceSize(text.substr(end))) ++end;
    auto count = text.substr(0, end);
    text.remove_prefix(end);
    skipSpace();
    if (!text.empty()) return fail(GiveAmmoError::ExtraArguments);
    if (count.starts_with('+')) count.remove_prefix(1);
    if (count.empty()) return fail(GiveAmmoError::InvalidCount);
    auto [ptr, error] = std::from_chars(count.data(), count.data() + count.size(), result.count);
    if (error != std::errc{} || ptr != count.data() + count.size() || result.count < 1 || result.count > 2304)
        return fail(GiveAmmoError::InvalidCount);
    return result;
}

} // namespace tacz::pack
