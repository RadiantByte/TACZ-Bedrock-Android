#pragma once
#include "model/GunModelRules.h"
#include "pack/AttachmentAssets.h"

namespace tacz::model {
inline void applyAttachmentRenderState(GunRenderState& state,pack::GunPackRegistry const& packs,pack::RenderAttachments const& attachments) {
    state.attachments={}; state.adapterNodes={}; state.showMount=true; state.showMuzzle=false; state.extendedMagLevel=0;
    for (size_t i=0;i<attachments.size();++i) if (attachments[i]) {
        auto entry=packs.attachment(*attachments[i]);
        if (!entry) continue;
        state.attachments[i]=true;
        auto display=entry->index.display ? packs.attachmentDisplay(*entry->index.display) : nullptr;
        if (display && display->adapter && !display->adapter->empty()) state.adapterNodes[i]=*display->adapter;
        if (i==0 && display) state.showMount=display->showMount;
        if (i==1 && display) state.showMuzzle=display->showMuzzle;
        if (i==5) {
            auto level=entry->data.extendedMagLevel;
            state.extendedMagLevel=level>=0 && level<=3 ? level : 0;
        }
    }
}
}
