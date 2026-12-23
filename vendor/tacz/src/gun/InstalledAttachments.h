#pragma once
#include "gun/AttachmentRules.h"

namespace tacz::gun {
inline constexpr size_t RenderAttachmentSlots=6;
using InstalledAttachments=std::array<std::string,RenderAttachmentSlots>;

// Read complete serialized stacks, not just a surviving AttachmentId in an empty slot.
inline InstalledAttachments readInstalledAttachments(AllowedAttachmentTypes const* allowed,NbtReader const& read) {
    InstalledAttachments result{};
    if (!read) return result;
    for (size_t i=0;i<result.size();++i) {
        auto type=AttachmentTypes[i].constant;
        std::vector<std::string> path{"Attachment"+std::string(type)};
        auto count=read(path,"Count",1);
        auto item=read(path,"id",1);
        if (read(path,"Count",0)!=1 || !count.is_number_integer() || count.get<int>()<=0
            || read(path,"id",0)!=8 || !item.is_string() || item.get_ref<std::string const&>().empty()
            || item=="minecraft:air") continue;
        auto id=getAttachment(allowed,read,type);
        if (id!=EmptyAttachment) result[i]=std::move(id);
    }
    return result;
}
}
