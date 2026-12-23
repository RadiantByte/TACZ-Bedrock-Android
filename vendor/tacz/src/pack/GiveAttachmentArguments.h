#pragma once

#include "pack/GiveAmmoArguments.h"

namespace tacz::pack {
// RawText keeps unquoted namespaced IDs intact; exactly one ID, no count.
inline GiveAmmoArguments parseGiveAttachmentArguments(std::string_view text) {
    GiveAmmoArguments result;
    auto fail=[&](GiveAmmoError error) { result.error=error; return result; };
    auto spaceSize=[](std::string_view value) -> size_t {
        if (value.empty()) return 0;
        if (value.starts_with("\xe3\x80\x80")) return 3;
        return std::string_view(" \t\r\n\f\v").find(value.front())!=std::string_view::npos ? 1 : 0;
    };
    auto skipSpace=[&] { while (auto n=spaceSize(text)) text.remove_prefix(n); };
    skipSpace(); if (text.empty()) return fail(GiveAmmoError::MissingId);
    std::string_view id;
    if (text.front()=='"') {
        text.remove_prefix(1); auto end=text.find('"');
        if (end==std::string_view::npos) return fail(GiveAmmoError::InvalidQuotes);
        id=text.substr(0,end); text.remove_prefix(end+1);
        if (!text.empty() && !spaceSize(text)) return fail(GiveAmmoError::InvalidQuotes);
    } else {
        size_t end=0; while (end<text.size() && !spaceSize(text.substr(end))) ++end;
        id=text.substr(0,end); text.remove_prefix(end);
        if (id.find('"')!=std::string_view::npos) return fail(GiveAmmoError::InvalidQuotes);
    }
    result.id=ResourceId::parse(id);
    if (!result.id) return fail(GiveAmmoError::InvalidId);
    skipSpace(); if (!text.empty()) return fail(GiveAmmoError::ExtraArguments);
    return result;
}
} // namespace tacz::pack
