#include "CreativeTabsBridge.hpp"

#include "LeviCreativeTabsAPI.h"

#include <algorithm>
#include <android/log.h>
#include <cctype>
#include <string>
#include <vector>

namespace tacz::android {
namespace {

constexpr const char* kLogTag = "TaCZTabs";

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

std::string pickIconItem(const std::vector<std::string>& items, const char* preferred) {
    if (preferred && *preferred) {
        for (const auto& it : items) {
            if (it == preferred) return it;
        }
    }
    return items.empty() ? std::string{} : items.front();
}

void dedupSort(std::vector<std::string>& v) {
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
}

}

void CreativeTabsBridge::setEnabled(bool enabled) {
    std::lock_guard lock(mMutex);
    mEnabled = enabled;
    if (!enabled && mApi && mProvider != 0) {
        const auto* api = static_cast<const LCT_ApiV1*>(mApi);
        if (api->destroy_provider) api->destroy_provider(mProvider);
        mProvider = 0;
        mPublished.store(false, std::memory_order_release);
        mTabCount.store(0, std::memory_order_relaxed);
    }
}

void CreativeTabsBridge::setCatalog(CreativeTabCatalog catalog) {
    std::lock_guard lock(mMutex);
    mCatalog = std::move(catalog);
    mHasCatalog = true;
    mDirty = true;
}

bool CreativeTabsBridge::trySync() {
    std::lock_guard lock(mMutex);
    if (!mHasCatalog) return false;
    if (mPublished.load(std::memory_order_relaxed) && !mDirty) return true;

    if (!mEnabled) return false;
    if (!mApi) {
        const auto* api = LCT_LoadApi();
        if (!api || api->abi_version != LCT_ABI_VERSION) return false;
        mApi = api;
    }

    const auto* api = static_cast<const LCT_ApiV1*>(mApi);
    if (!api->create_provider || !api->upsert_tab) return false;

    if (mProvider == 0) {
        LCT_Provider tok = 0;
        const LCT_Status st = api->create_provider("TaCZ-Bedrock", &tok);
        if (st != LCT_OK || tok == 0) {
            if (st != LCT_UNAVAILABLE) {
                __android_log_print(ANDROID_LOG_WARN, kLogTag, "create_provider failed (status=%d)", st);
            }
            return false;
        }
        mProvider = tok;
    }

    if (api->remove_provider_tabs) {
        (void)api->remove_provider_tabs(mProvider);
    }

    std::vector<std::string> pistols;
    std::vector<std::string> smgs;
    std::vector<std::string> assaultRifles;
    std::vector<std::string> dmrs;
    std::vector<std::string> sniperRifles;
    std::vector<std::string> shotguns;
    std::vector<std::string> machineGuns;
    std::vector<std::string> heavyWeapons;

    for (const auto& [itemId, rawType] : mCatalog.guns) {
        const std::string t = toLowerAscii(rawType);
        if (t == "pistol" || t == "handgun" || t == "revolver") {
            pistols.push_back(itemId);
        } else if (t == "smg" || t == "submachine_gun") {
            smgs.push_back(itemId);
        } else if (t == "rifle" || t == "ar" || t == "assault_rifle") {
            assaultRifles.push_back(itemId);
        } else if (t == "dmr" || t == "marksman") {
            dmrs.push_back(itemId);
        } else if (t == "sniper" || t == "sniper_rifle") {
            sniperRifles.push_back(itemId);
        } else if (t == "shotgun") {
            shotguns.push_back(itemId);
        } else if (t == "mg" || t == "lmg" || t == "machine_gun") {
            machineGuns.push_back(itemId);
        } else {

            heavyWeapons.push_back(itemId);
        }
    }

    std::vector<std::string> attachments = mCatalog.attachments;
    std::vector<std::string> bullets = mCatalog.ammos;
    std::vector<std::string> other = mCatalog.other;

    dedupSort(pistols);
    dedupSort(smgs);
    dedupSort(assaultRifles);
    dedupSort(dmrs);
    dedupSort(sniperRifles);
    dedupSort(shotguns);
    dedupSort(machineGuns);
    dedupSort(heavyWeapons);
    dedupSort(attachments);
    dedupSort(bullets);
    dedupSort(other);

    struct TabSpec {
        const char* id;
        const char* titleKey;
        const char* fallbackTitle;
        const char* preferredIcon;
        int32_t priority;
        const std::vector<std::string>* items;
    };

    const TabSpec specs[] = {
        {"tacz:pistols", nullptr, "Pistols", "tacz:deagle", 10, &pistols},
        {"tacz:smg", nullptr, "SMG", "tacz:hk_mp5a5", 20, &smgs},
        {"tacz:assault_rifles", nullptr, "Assault Rifles", "tacz:ak47", 30, &assaultRifles},
        {"tacz:dmr", nullptr, "DMR", "tacz:scar_mk20", 40, &dmrs},
        {"tacz:sniper_rifles", nullptr, "Sniper Rifles", "tacz:ai_awp", 50, &sniperRifles},
        {"tacz:shotguns", nullptr, "Shotguns", "tacz:spas_12", 60, &shotguns},
        {"tacz:machine_guns", nullptr, "Machine Guns", "tacz:m249", 70, &machineGuns},
        {"tacz:heavy_weapons", nullptr, "Heavy Weapons", "tacz:rpg7", 80, &heavyWeapons},
        {"tacz:attachments", "tacz.creative_tab.attachments", "Attachments", "tacz:att_scope_acog_ta31", 90, &attachments},
        {"tacz:bullets", "tacz.creative_tab.bullets", "Bullets", "tacz:ammo_762x39", 100, &bullets},
        {"tacz:other", "tacz.creative_tab.other", "TaCZ Other", "tacz:gun_smith_table", 110, &other},
    };

    static const char* const kLegacyExcluded[] = {
        "tacz:modern_kinetic_gun",
        "tacz:ammo",
        "tacz:attachment",
    };

    std::vector<const char*> otherExcl;
    {
        for (const char* x : kLegacyExcluded) otherExcl.push_back(x);
        for (const auto* lst : {&pistols, &smgs, &assaultRifles, &dmrs, &sniperRifles,
                                &shotguns, &machineGuns, &heavyWeapons, &attachments, &bullets}) {
            for (const auto& s : *lst) otherExcl.push_back(s.c_str());
        }
    }
    static const char* const kTaczNs[] = {"tacz"};

    int okCount = 0;
    for (const auto& sp : specs) {
        if (!sp.items || sp.items->empty()) continue;
        std::vector<const char*> ptrs;
        ptrs.reserve(sp.items->size());
        for (const auto& id : *sp.items) {
            ptrs.push_back(id.c_str());
        }
        const std::string iconItem = pickIconItem(*sp.items, sp.preferredIcon);

        LCT_TabV1 tab = LCT_TAB_V1_INIT;
        tab.id = sp.id;
        tab.title_key = sp.titleKey;
        tab.fallback_title = sp.fallbackTitle;
        tab.icon_item = iconItem.empty() ? nullptr : iconItem.c_str();
        tab.priority = sp.priority;
        tab.include_items = LCT_StringList{ptrs.data(), static_cast<uint32_t>(ptrs.size())};
        if (std::string_view(sp.id) == "tacz:other") {
            tab.include_namespaces = LCT_StringList{kTaczNs, 1u};
            tab.exclude_items = LCT_StringList{otherExcl.data(), static_cast<uint32_t>(otherExcl.size())};
        } else {
            tab.exclude_items = LCT_StringList{kLegacyExcluded, static_cast<uint32_t>(sizeof(kLegacyExcluded) / sizeof(kLegacyExcluded[0]))};
        }

        const LCT_Status st = api->upsert_tab(mProvider, &tab);
        if (st == LCT_OK) {
            ++okCount;
        } else {
            __android_log_print(
                ANDROID_LOG_WARN, kLogTag,
                "upsert_tab('%s', %zu items) failed (status=%d)",
                sp.id, sp.items->size(), st
            );
        }
    }

    mDirty = false;
    mTabCount.store(okCount, std::memory_order_relaxed);
    mPublished.store(okCount > 0, std::memory_order_release);
    __android_log_print(
        ANDROID_LOG_INFO, kLogTag,
        "Published %d TaCZ Creative tabs: PST=%zu SMG=%zu AR=%zu DMR=%zu SNP=%zu SG=%zu MG=%zu HW=%zu ATT=%zu AMMO=%zu OTH=%zu",
        okCount,
        pistols.size(), smgs.size(), assaultRifles.size(), dmrs.size(), sniperRifles.size(),
        shotguns.size(), machineGuns.size(), heavyWeapons.size(), attachments.size(), bullets.size(), other.size()
    );
    return okCount > 0;
}

void CreativeTabsBridge::shutdown() {
    std::lock_guard lock(mMutex);
    if (mApi && mProvider != 0) {
        const auto* api = static_cast<const LCT_ApiV1*>(mApi);
        if (api->destroy_provider) {
            (void)api->destroy_provider(mProvider);
        }
    }
    mApi = nullptr;
    mProvider = 0;
    mPublished.store(false, std::memory_order_release);
    mTabCount.store(0, std::memory_order_relaxed);
}

}
