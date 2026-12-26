#include "pack/GunPackLoader.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <map>
#include <ranges>
#include <sstream>
#include <system_error>

#include "pack/GunPackParser.h"
#include "pack/BuiltinAssets.h"
#include "pack/GunAnimations.h"
#include "pack/ParticleTranslation.h"
#include "pack/ZipPackSource.h"

namespace tacz::pack {
namespace {

std::atomic<uint64_t> gNextPackGeneration{0};

namespace fs = std::filesystem;

std::string toUtf8(fs::path const& path) {
    auto u8 = path.generic_u8string();
    return {reinterpret_cast<char const*>(u8.data()), u8.size()};
}

class FolderPack final : public PackSource {
public:
    FolderPack(
        std::string                                        name,
        std::map<std::string, std::string, std::less<>>    files,
        std::vector<std::string>                           sortedPaths
    )
        : mName(std::move(name)), mFiles(std::move(files)), mSortedPaths(std::move(sortedPaths)) {}

    [[nodiscard]] std::string const& name() const override { return mName; }

    [[nodiscard]] std::vector<std::string> list(std::string_view prefix) const override {
        while (prefix.starts_with("./")) prefix.remove_prefix(2);
        while (prefix.starts_with('/')) prefix.remove_prefix(1);
        std::vector<std::string> out;
        auto it = std::ranges::lower_bound(mSortedPaths, prefix);
        for (; it != mSortedPaths.end() && it->starts_with(prefix); ++it) {
            out.push_back(*it);
        }
        return out;
    }

    [[nodiscard]] std::optional<std::string> read(std::string_view path) const override {
        while (path.starts_with("./")) path.remove_prefix(2);
        while (path.starts_with('/')) path.remove_prefix(1);
        auto it = mFiles.find(path);
        if (it == mFiles.end()) return std::nullopt;
        return it->second;
    }

    [[nodiscard]] bool contains(std::string_view path) const override {
        while (path.starts_with("./")) path.remove_prefix(2);
        while (path.starts_with('/')) path.remove_prefix(1);
        return mFiles.contains(path);
    }

private:
    std::string                                     mName;
    std::map<std::string, std::string, std::less<>> mFiles;
    std::vector<std::string>                        mSortedPaths;
};

// Splits "data/<ns>/<dir>/<path>.<ext>" into an id, as FileToIdConverter does.
std::optional<ResourceId>
fileToId(std::string_view file, std::string_view root, std::string_view dir, std::string_view ext) {
    if (!file.starts_with(root)) return std::nullopt;
    file.remove_prefix(root.size());
    auto slash = file.find('/');
    if (slash == std::string_view::npos) return std::nullopt;
    auto ns   = file.substr(0, slash);
    auto rest = file.substr(slash + 1);
    if (!rest.starts_with(dir) || rest.size() <= dir.size() || rest[dir.size()] != '/') return std::nullopt;
    rest.remove_prefix(dir.size() + 1);
    if (!rest.ends_with(ext)) return std::nullopt;
    rest.remove_suffix(ext.size());
    return ResourceId::parse(std::string(ns) + ':' + std::string(rest));
}

struct RawFile {
    ResourceId  id;
    std::string pack;
    std::string text;
};

// Collects <root><ns>/<dir>/**.<ext> across packs; later packs win on clashes.
std::map<ResourceId, RawFile> collect(
    GunPackRegistry const&       registry,
    std::string_view             root,
    std::string_view             dir,
    std::string_view             ext,
    GunPackRegistry::LogFn const& warn
) {
    std::map<ResourceId, RawFile> out;
    for (auto const& file : registry.listFiles(root)) {
        if (!file.ends_with(ext)) continue;
        auto id = fileToId(file, root, dir, ext);
        if (!id) {
            // Only complain about files that are inside the directory but have an invalid name.
            if (file.find(std::string("/") + std::string(dir) + "/") != std::string::npos) {
                warn("Skipping " + file + ": invalid resource name");
            }
            continue;
        }
        auto selected=registry.resolve(file,ResourceLookup::Listed);
        if (selected.empty()) continue;
        auto& source=selected.front();
        if (!source.bytes) {
            warn("Cannot read " + source.pack + "/" + file);
            continue;
        }
        out[*id] = RawFile{*id, std::move(source.pack), std::move(*source.bytes)};
    }
    return out;
}

} // namespace

std::unique_ptr<PackSource> openFolderPack(fs::path const& root) {
    constexpr uint64_t kMaxFolderFileBytes  = 64ULL * 1024ULL * 1024ULL;
    constexpr uint64_t kMaxFolderTotalBytes = 1024ULL * 1024ULL * 1024ULL;

    std::error_code ec;
    auto            resolved = fs::canonical(root, ec);
    fs::path const& baseRoot = ec ? root : resolved;

    std::map<std::string, std::string, std::less<>> files;
    uint64_t                                        totalBytes = 0;

    if (fs::is_directory(baseRoot, ec)) {
        for (fs::recursive_directory_iterator it(baseRoot, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            uint64_t const size = it->file_size(ec);
            if (ec || size > kMaxFolderFileBytes || size > kMaxFolderTotalBytes - totalBytes) continue;
            std::ifstream in(it->path(), std::ios::binary);
            if (!in) continue;
            std::string contents(static_cast<size_t>(size), '\0');
            if (!contents.empty()) {
                in.read(contents.data(), static_cast<std::streamsize>(contents.size()));
                if (!in || static_cast<size_t>(in.gcount()) != contents.size()) continue;
            }
            std::string rel = toUtf8(fs::relative(it->path(), baseRoot, ec));
            if (ec || rel.empty()) continue;
            totalBytes += contents.size();
            files.insert_or_assign(std::move(rel), std::move(contents));
        }
    }

    std::vector<std::string> sortedPaths;
    sortedPaths.reserve(files.size());
    for (auto const& [k, _] : files) sortedPaths.push_back(k);

    return std::make_unique<FolderPack>(toUtf8(root.filename()), std::move(files), std::move(sortedPaths));
}

std::string validateGun(GunIndexData const& index, GunData& data) {
    if (index.type.find_first_not_of(" \t\r\n") == std::string::npos) return "index object missing type field";
    if (!index.data) return "index object missing data field";
    if (!data.ammoId) return "ammo id is empty";
    if (data.ammoAmount < 1) return "ammo count must >= 1";
    if (data.extendedMagAmmoAmount && data.extendedMagAmmoAmount->size() < 3) return "extended_mag_ammo_amount size must is 3";
    if (data.rpm < 1) return "rpm count must >= 1";
    if (!data.bolt) return "bolt type is error";
    if (!data.reload.type) return "reload type is error";
    if (data.fireModes.empty()) return "fire mode is empty";
    for (auto const& mode : data.fireModes) {
        if (!mode) return "fire mode is error";
    }
    // checkInaccuracy: fill missing entries with the defaults.
    auto defaults = defaultInaccuracy();
    if (!data.inaccuracy || data.inaccuracy->empty()) {
        data.inaccuracy = defaults;
    } else {
        for (auto const& [type, value] : defaults) data.inaccuracy->try_emplace(type, value);
    }
    // checkRecoil
    for (auto const* frames : {&data.recoil.pitch, &data.recoil.yaw}) {
        for (auto const& frame : *frames) {
            if (frame.value.size() != 2) return "Recoil value's length must be 2";
            if (frame.value[0] > frame.value[1]) return "Recoil value's left must be less than right";
            if (frame.time < 0) return "Recoil time must be more than 0";
        }
    }
    return {};
}

void GunPackRegistry::clear() {
    mGeneration = gNextPackGeneration.fetch_add(1, std::memory_order_relaxed) + 1;
    mSources.clear();
    mPacks.clear();
    mGuns.clear();
    mAmmo.clear();
    mAttachments.clear(); mAttachmentDisplays.clear(); mAllowAttachments.clear(); mAttachmentTags.clear();
    mVariants.clear(); mSlotAdapters.clear(); mVariantDisplays.clear(); mSlotAdapterDisplays.clear();
    mRuleTags.clear(); mVariantRules.clear(); mAdapterRules.clear();
    mGunDisplays.clear();
    mParticleDefinitions.clear();
    mAmmoSlots.clear(); mAmmoShells.clear(); mLanguages.clear(); mLanguageOrigins.clear(); mPackDisplayNames.clear();
    mPackInfos.clear(); mRecipes.clear(); mRecipeFilters.clear(); mBlocks.clear(); mBlockDisplays.clear();
    mDataScripts.clear();
    mAssetScripts.clear();
    mAssetPaths.clear();
    mAttachmentAssetIssues.clear();
    mAssetIssues.clear();
}

std::string GunPackRegistry::packDisplayName(ResourceId const& id,std::string const& locale) const {
    auto name=mPackDisplayNames.find(id.ns);
    return name==mPackDisplayNames.end() ? std::string{} : localize(name->second,locale);
}

void GunPackRegistry::loadFolder(fs::path const& folder, LogFn const& info, LogFn const& warn) {
    loadFolders({folder}, info, warn);
}

void GunPackRegistry::loadFolders(std::vector<fs::path> const& folders, LogFn const& info, LogFn const& warn) {
    std::vector<std::unique_ptr<PackSource>> packs;
    std::set<fs::path> loaded;
    for (const auto& folder : folders) {
        std::error_code ec;
        if (!fs::is_directory(folder, ec)) continue;
        info("Start scanning for gun packs in " + toUtf8(folder));
        std::vector<fs::path> entries;
        for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) entries.push_back(it->path());
        std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
            const bool baseA = a.filename() == "tacz_default_gun.zip";
            const bool baseB = b.filename() == "tacz_default_gun.zip";
            if (baseA != baseB) return baseA;
            return a.filename() < b.filename();
        });
        for (auto const& entry : entries) {
            const auto canonical = fs::weakly_canonical(entry, ec);
            if (ec) { ec.clear(); continue; }
            if (!loaded.insert(canonical).second) continue;
            if (fs::is_directory(entry, ec)) {
                if (fs::is_regular_file(entry / "gunpack.meta.json", ec)) packs.push_back(openFolderPack(entry));
            } else if (fs::is_regular_file(entry, ec)) {
                auto ext = entry.extension().string();
                std::ranges::transform(ext, ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (ext == ".zip") {
                    if (auto zip = openZipPack(entry)) {
                        if (zip->contains("gunpack.meta.json")) packs.push_back(std::move(zip));
                    } else {
                        warn("Failed to open zip gun pack " + toUtf8(entry.filename()));
                    }
                }
            }
        }
    }
    load(std::move(packs), info, warn);
}

void GunPackRegistry::load(std::vector<std::unique_ptr<PackSource>> packs, LogFn const& info, LogFn const& warn) {
    clear();
    // gunpack.meta.json gates whether a pack is used at all.
    auto& valid = mSources;
    for (auto& pack : packs) {
        auto text = pack->read("gunpack.meta.json");
        if (!text) {
            warn("Failed to read info json: " + pack->name());
            continue;
        }
        try {
            auto meta = parsePackMeta(parseJsonText(*text));
            // TACZ checks dependencies against loaded Forge mods; there is no equivalent here,
            // so packs with dependencies are accepted and the requirement is only logged.
            if (!meta.dependencies.empty()) {
                info("- " + pack->name() + " declares mod dependencies; they are not checked on Bedrock");
            }
            info("- " + pack->name() + ", Main namespace: " + meta.ns);
            mPacks.push_back({pack->name(), std::move(meta)});
            valid.push_back(std::move(pack));
        } catch (ParseError const& e) {
            warn("Failed to read info json: " + pack->name() + ": " + e.what());
        }
    }
    info("Found " + std::to_string(mPacks.size()) + " possible gunpack(s)");
    for (auto const& source:valid) for (auto const& file:source->list("assets/")) mAssetPaths.insert(file);
    for (auto const& file : mAssetPaths) {
        if (auto id = fileToId(file, "assets/", "particle_definitions", ".particle.json"))
            mParticleDefinitions.insert(std::move(*id));
    }

    auto parseAll = [&](std::string_view root, std::string_view dir, auto&& parse) {
        using Value = decltype(parse(std::declval<nlohmann::json const&>()));
        std::map<ResourceId, std::pair<Value, std::string>> out;
        for (auto& [id, file] : collect(*this, root, dir, ".json", warn)) {
            try {
                out.emplace(id, std::pair{parse(parseJsonText(file.text)), file.pack});
            } catch (ParseError const& e) {
                warn("Failed to load data file " + id.toString() + " (" + std::string(dir) + "): " + e.what());
            } catch (nlohmann::json::exception const& e) {
                warn("Failed to load data file " + id.toString() + " (" + std::string(dir) + "): " + e.what());
            }
        }
        return out;
    };

    for (auto& [id, file] : collect(*this, "data/", "scripts", ".lua", warn)) mDataScripts[id] = std::move(file.text);
    mAssetScripts[ResourceId{"tacz", "default_state_machine"}] = *builtinAsset("assets/tacz/scripts/default_state_machine.lua");
    for (auto& [id, file] : collect(*this, "assets/", "scripts", ".lua", warn)) mAssetScripts[id] = std::move(file.text);

    auto gunData  = parseAll("data/", "data/guns", parseGunData);
    auto gunIndex = parseAll("data/", "index/guns", parseGunIndex);
    auto ammo     = parseAll("data/", "index/ammo", parseAmmoIndex);
    auto attachmentData = parseAll("data/", "data/attachments", parseAttachmentData);
    auto attachmentIndex = parseAll("data/", "index/attachments", parseAttachmentIndex);
    for (auto& [id,entry]:parseAll("assets/","display/attachments",parseAttachmentDisplay))
        mAttachmentDisplays.emplace(id,std::move(entry.first));
    for (auto& [id,entry]:attachmentIndex) {
        auto& [index,packName]=entry;
        auto data=index.data ? attachmentData.find(*index.data) : attachmentData.end();
        bool validType=index.type=="scope" || index.type=="muzzle" || index.type=="stock" || index.type=="grip"
            || index.type=="laser" || index.type=="extended_mag" || index.type=="NONE";
        if (!validType || data==attachmentData.end()) {
            warn("Attachment "+id.toString()+": invalid type or missing corresponding data file"); continue;
        }
        index.sort=std::clamp(index.sort,0,65536);
        if (index.display && !mAttachmentDisplays.contains(*index.display))
            warn("Attachment "+id.toString()+": display '"+index.display->toString()+"' not found");
        mAttachments.emplace(id,AttachmentEntry{id,std::move(index),data->second.first,std::move(packName)});
    }
    // Java AttachmentsTagManager scans all resource stacks, unions each list in
    // delegate order and separates the allow_attachments/ prefix from tag IDs.
    for (auto const& file:listFiles("data/")) {
        auto id=fileToId(file,"data/","tacz_tags/attachments",".json");
        if (!id) continue;
        bool allow=id->path.starts_with("allow_attachments/") && id->path.size()>18;
        ResourceId key=allow ? ResourceId{id->ns,id->path.substr(18)} : *id;
        auto& entries=(allow ? mAllowAttachments : mAttachmentTags)[key];
        for (auto const& source:resolve(file,ResourceLookup::ListedStack)) try {
            if (!source.bytes) { warn("Cannot read attachment tags "+source.pack+"/"+file); continue; }
            auto json=parseJsonText(*source.bytes);
            if (!json.is_array()) throw ParseError("attachment tag is not an array");
            std::vector<std::string> parsed;
            for (auto const& value:json) {
                if (!value.is_string()) throw ParseError("attachment tag entry is not a string");
                parsed.push_back(value.get<std::string>());
            }
            for (auto& value:parsed) if (std::find(entries.begin(),entries.end(),value)==entries.end()) entries.push_back(std::move(value));
        } catch (std::exception const& e) { warn("Invalid attachment tags "+source.pack+"/"+file+": "+e.what()); }
    }
    // Rule-level tag table: gun roots use their original allow_attachments/ path (as attachmentRuleTags does).
    for (auto const& [id,entries]:mAttachmentTags) mRuleTags[id.toString()]=entries;
    for (auto const& [id,entries]:mAllowAttachments) mRuleTags[id.ns+":allow_attachments/"+id.path]=entries;
    // Java 1.2.0 attachment variants and slot adapters. The data files are empty POJOs; keep the JSON raw.
    auto rawObject=[](nlohmann::json const& j) {
        if (!j.is_object()) throw ParseError("data file is not an object");
        return j;
    };
    auto variantData=parseAll("data/","data/attachment_variants",rawObject);
    auto variantIndex=parseAll("data/","index/attachment_variants",parseVariantIndex);
    auto adapterData=parseAll("data/","data/slot_adapters",rawObject);
    auto adapterIndex=parseAll("data/","index/slot_adapters",parseSlotAdapterIndex);
    for (auto& [id,entry]:parseAll("assets/","display/attachment_variants",parseAttachmentDisplay))
        mVariantDisplays.emplace(id,std::move(entry.first));
    for (auto& [id,entry]:parseAll("assets/","display/slot_adapters",parseAttachmentDisplay))
        mSlotAdapterDisplays.emplace(id,std::move(entry.first));
    for (auto& [id,entry]:variantIndex) {
        auto& [index,packName]=entry;
        if (!index.display) { warn("Attachment variant "+id.toString()+": attachment variant display must be nonnull."); continue; }
        auto data=index.data ? variantData.find(*index.data) : variantData.end();
        if (!index.data) { warn("Attachment variant "+id.toString()+": index object missing data field"); continue; }
        if (data==variantData.end()) { warn("Attachment variant "+id.toString()+": there is no corresponding data file"); continue; }
        index.sort=std::clamp(index.sort,0,65536);
        if (!mVariantDisplays.contains(*index.display))
            warn("Attachment variant "+id.toString()+": display '"+index.display->toString()+"' not found");
        mVariants.emplace(id,VariantEntry{id,std::move(index),data->second.first,std::move(packName)});
    }
    for (auto& [id,entry]:adapterIndex) {
        auto& [index,packName]=entry;
        if (!index.display) { warn("Slot adapter "+id.toString()+": slot adapter display must be nonnull."); continue; }
        // Gson enum: the serialized name or the constant name, case sensitive; NONE is not a valid slot.
        std::string slot;
        for (size_t i=0;i+1<gun::AttachmentTypes.size();++i)
            if (index.slot==gun::AttachmentTypes[i].serialized || index.slot==gun::AttachmentTypes[i].constant) slot=std::string(gun::AttachmentTypes[i].constant);
        if (slot.empty()) { warn("Slot adapter "+id.toString()+": slot adapter slot must be a valid attachment type."); continue; }
        auto data=index.data ? adapterData.find(*index.data) : adapterData.end();
        if (!index.data) { warn("Slot adapter "+id.toString()+": index object missing data field"); continue; }
        if (data==adapterData.end()) { warn("Slot adapter "+id.toString()+": there is no corresponding data file"); continue; }
        index.sort=std::clamp(index.sort,0,65536);
        if (!mSlotAdapterDisplays.contains(*index.display))
            warn("Slot adapter "+id.toString()+": display '"+index.display->toString()+"' not found");
        mSlotAdapters.emplace(id,SlotAdapterEntry{id,std::move(index),slot,data->second.first,std::move(packName)});
    }
    for (auto const& [id,entry]:mVariants) {
        gun::variant::Variant rule; rule.sort=entry.index.sort;
        for (auto const& target:entry.index.targets) rule.targets.push_back(target.toString());
        for (auto const& tag:entry.index.targetTags) rule.targetTags.push_back(tag.toString());
        mVariantRules.emplace(id.toString(),std::move(rule));
    }
    for (auto const& [id,entry]:mSlotAdapters)
        mAdapterRules.emplace(id.toString(),gun::adapter::Adapter{entry.slot,entry.index.allowedAttachments});
    // Locale filenames are not ResourceIds (the default pack includes tr-TR).
    for (auto const& entry : builtinLanguages()) {
        auto lang = parseJsonText(std::string(entry.text));
        if (lang.is_object()) {
            for (auto const& [key, value] : lang.items()) {
                if (value.is_string()) mLanguages[std::string(entry.code)][key] = value.get<std::string>();
            }
        }
    }
    struct Translation { std::string text; LanguageOrigin origin; };
    std::map<std::string,std::map<std::string,std::map<std::string,Translation>>> translations;
    for (auto const& file:listFiles("assets/")) {
        auto slash=file.find('/',7); if (slash==std::string::npos) continue;
        auto ns=file.substr(7,slash-7),relative=file.substr(slash+1);
        if (relative=="gunpack_info.json") {
            try {
                auto text=readFile(file,ResourceLookup::Direct); if (!text) continue;
                auto info=parseJsonText(*text);
                if (auto name=info.find("name");name!=info.end() && name->is_string()) mPackDisplayNames[ns]=name->get<std::string>();
                mPackInfos[ns]=parsePackInfo(info);
            } catch (std::exception const& e) { warn("Invalid pack info "+file+": "+e.what()); }
            continue;
        }
        if (!relative.starts_with("lang/") || !relative.ends_with(".json")) continue;
        auto code=relative.substr(5,relative.size()-10);
        if (code.empty() || code.find('/')!=std::string::npos) continue;
        for (auto const& source:resolve(file,ResourceLookup::ResourceStack)) try {
            if (!source.bytes) { warn("Cannot read language "+source.pack+"/"+file); continue; }
            auto lang=parseJsonText(*source.bytes);
            if (lang.is_object()) for (auto it=lang.begin();it!=lang.end();++it) if (it->is_string())
                translations[ns][normalizeLanguage(code)][it.key()]={it->get<std::string>(),{ns,source.pack,file}};
        } catch (std::exception const& e) { warn("Invalid language "+source.pack+"/"+file+": "+e.what()); }
    }
    // Java iterates a namespace HashMap: cross-namespace key collisions have no
    // priority contract. Deterministic port policy: the key's leading namespace
    // owns it; otherwise the lexicographically last namespace wins. This is NOT
    // an emulation of Java HashMap layout or a rule about particular namespaces.
    auto owns=[](std::string const& ns,std::string const& key) { return key.starts_with(ns+".") || key.starts_with(ns+":"); };
    for (auto& [ns,locales]:translations) for (auto& [locale,values]:locales) for (auto& [key,value]:values) {
        auto& origins=mLanguageOrigins[locale];
        auto previous=origins.find(key);
        if (previous!=origins.end() && owns(previous->second.nameSpace,key) && !owns(ns,key)) continue;
        mLanguages[locale][key]=std::move(value.text);
        origins[key]=std::move(value.origin);
    }
    // Client-side display definitions. Small, so both sides load them; only the client uses them.
    auto presets=parseAll("assets/","ads_presets",parseAdsPreset);
    ResourceId legacyId{"tacz","legacy"};
    AdsPreset legacy=presets.contains(legacyId) ? presets.at(legacyId).first : legacyAdsPreset();
    std::set<ResourceId> warnedPresets;
    for (auto& [id, entry] : parseAll("assets/", "display/guns", parseGunDisplay)) {
        auto& display=entry.first;
        auto preset=display.adsPreset.value_or(legacyId);
        auto selected=presets.find(preset);
        if (selected==presets.end() && preset!=legacyId && warnedPresets.insert(preset).second)
            warn("Missing ADS preset "+preset.toString()+" referenced by gun display "+id.toString()+"; falling back to tacz:legacy");
        display.ads=resolveAdsPreset(selected==presets.end() ? legacy : selected->second.first,display.adsOverrides);
        if (auto const& flash = display.muzzleFlash) {
            for (auto const* id : {&flash->firstPersonFlash, &flash->firstPersonSmoke,
                     &flash->thirdPersonFlash, &flash->thirdPersonSmoke}) {
                if (*id) mParticleDefinitions.insert(**id);
            }
        }
        mGunDisplays.emplace(id,std::move(display));
    }

    for (auto& [id, entry] : ammo) {
        if (entry.first.display) try {
            auto text=readFile(assetPath(*entry.first.display,"display/ammo",".json"),ResourceLookup::Listed);
            if (text) { auto display=parseJsonText(*text); auto s=display.find("slot");
                if (s!=display.end() && s->is_string()) if (auto slot=ResourceId::parse(s->get<std::string>())) mAmmoSlots[id]=*slot;
                if (auto shell=parseAmmoShell(display)) mAmmoShells.emplace(id,std::move(*shell));
            }
        } catch (std::exception const& e) { warn("Invalid ammo display "+id.toString()+": "+e.what()); }
        entry.first.sort = std::clamp(entry.first.sort, 0, 65536);
        mAmmo.emplace(id, AmmoEntry{id, std::move(entry.first), std::move(entry.second)});
    }

    for (auto& [id, entry] : gunIndex) {
        auto& [index, packName] = entry;
        index.sort              = std::clamp(index.sort, 0, 65536);
        auto dataIt             = index.data ? gunData.find(*index.data) : gunData.end();
        if (index.data && dataIt == gunData.end()) {
            warn("Gun " + id.toString() + ": there is no corresponding data file");
            continue;
        }
        GunData data = index.data ? dataIt->second.first : GunData{};
        if (auto error = validateGun(index, data); !error.empty()) {
            warn("Gun " + id.toString() + ": " + error);
            continue;
        }
        if (data.script && !mDataScripts.contains(*data.script)) {
            warn("Gun " + id.toString() + ": script '" + data.script->toString() + "' not found");
        }
        if (index.display && !mGunDisplays.contains(*index.display)) {
            warn("Gun " + id.toString() + ": display '" + index.display->toString() + "' not found");
        }
        mGuns.emplace(id, GunEntry{id, std::move(index), std::move(data), std::move(packName)});
    }
    std::map<ResourceId,std::vector<std::string>> displayIssues;
    for (auto const& [id,gun]:mGuns) {
        std::vector<std::string> missing;
        if (!gun.index.display || !gunDisplay(*gun.index.display)) {
            missing.push_back("display="+(gun.index.display ? gun.index.display->toString() : "<not declared>"));
        } else if (auto cached=displayIssues.find(*gun.index.display); cached!=displayIssues.end()) missing=cached->second;
        else {
            auto const& d=*gunDisplay(*gun.index.display);
            auto check=[&](char const* kind,std::optional<ResourceId> const& resource,char const* dir,char const* ext,bool required=false) {
                if (!resource) { if (required) missing.push_back(std::string(kind)+"=<not declared>"); return; }
                auto path=assetPath(*resource,dir,ext);
                if (!hasFile(path)) missing.push_back(std::string(kind)+"="+resource->toString()+" ("+path+")");
            };
            check("model",d.model,"geo_models",".json",true);
            check("texture",d.texture,"textures",".png",true);
            check("animation",d.animation,"animations",".animation.json");
            auto fallback=d.defaultAnimation;
            if (!fallback && (d.useDefaultAnimation=="rifle" || d.useDefaultAnimation=="pistol")) fallback=ResourceId{"tacz",d.useDefaultAnimation+"_default"};
            check("animation",fallback,"animations",".animation.json");
            check("state_machine",d.stateMachine,"scripts",".lua");
            std::set<ResourceId> sounds;
            for (auto const& [key,sound]:d.sounds) sounds.insert(sound);
            try {
                auto clips=loadGunAnimations(*this,d,[](auto const&){});
                for (auto const& [name,clip]:clips) for (auto const& sound:clip.sounds) sounds.insert(sound.sound);
            } catch (std::exception const& e) { missing.push_back(std::string("animation parse: ")+e.what()); }
            for (auto const& sound:sounds) check("sound",sound,"tacz_sounds",".ogg");
            displayIssues.emplace(*gun.index.display,missing);
        }
        if (!missing.empty()) {
            std::string message="[gun-assets] "+id.toString()+" missing: ";
            for (size_t i=0;i<missing.size();++i) message+=(i ? "; " : "")+missing[i];
            info(message); // optional missing sounds are not a gun-data load failure
            mAssetIssues.emplace(id,std::move(missing));
        }
    }
    for (auto const& [id,attachment]:mAttachments) {
        auto const* display=attachment.index.display ? attachmentDisplay(*attachment.index.display) : nullptr;
        if (!display) continue;
        std::vector<std::string> missing;
        for (auto const& [key,sound]:display->sounds) {
            auto path=assetPath(sound,"tacz_sounds",".ogg");
            if (!hasFile(path)) missing.push_back("sound="+sound.toString()+" ("+path+")");
        }
        if (missing.empty()) continue;
        std::string message="[attachment-assets] "+id.toString()+" missing: ";
        for (size_t i=0;i<missing.size();++i) message+=(i ? "; " : "")+missing[i];
        info(message); // a missing install/uninstall sound only stays silent
        mAttachmentAssetIssues.emplace(id,std::move(missing));
    }
    // Workbench recipes (mod built-in recipes first so packs can override by ID), merged recipe filters, and blocks.
    for (auto const& builtinRecipe : builtinRecipes()) {
        ResourceId rid{std::string(builtinRecipe.ns), std::string(builtinRecipe.idPath)};
        try {
            if (auto recipe = parseWorkbenchRecipe(rid, parseJsonText(std::string(builtinRecipe.text)), "<builtin>")) {
                mRecipes.insert_or_assign(rid, std::move(*recipe));
            }
        } catch (std::exception const& e) {
            warn("Failed to load built-in recipe " + rid.toString() + ": " + e.what());
        }
    }
    for (auto& [id, file] : collect(*this, "data/", "recipes", ".json", warn)) {
        try {
            if (auto recipe = parseWorkbenchRecipe(id, parseJsonText(file.text), file.pack)) {
                mRecipes.insert_or_assign(id, std::move(*recipe));
            }
        } catch (std::exception const& e) {
            warn("Failed to load recipe " + id.toString() + ": " + e.what());
        }
    }
    for (auto const& file : listFiles("data/")) {
        auto id = fileToId(file, "data/", "recipe_filters", ".json");
        if (!id) continue;
        for (auto const& source : resolve(file, ResourceLookup::ListedStack)) {
            if (!source.bytes) {
                warn("Cannot read recipe filter " + source.pack + "/" + file);
                continue;
            }
            try {
                auto parsed = parseRecipeFilter(parseJsonText(*source.bytes), warn);
                auto it     = mRecipeFilters.find(*id);
                if (it == mRecipeFilters.end()) {
                    mRecipeFilters.emplace(*id, std::move(parsed));
                } else {
                    it->second.merge(parsed);
                }
            } catch (std::exception const& e) {
                warn("Invalid recipe filter " + source.pack + "/" + file + ": " + e.what());
            }
        }
    }
    for (auto& [id, entry] : parseAll("assets/", "display/blocks", parseBlockDisplay)) {
        mBlockDisplays.emplace(id, std::move(entry.first));
    }
    auto blockData  = parseAll("data/", "data/blocks", parseBlockData);
    auto blockIndex = parseAll("data/", "index/blocks", parseBlockIndex);
    for (auto& [id, entry] : blockIndex) {
        auto& [index, packName] = entry;
        BlockData data;
        if (index.data) {
            if (auto it = blockData.find(*index.data); it != blockData.end()) {
                data = it->second.first;
            } else {
                warn("Block " + id.toString() + ": there is no corresponding data file");
                continue;
            }
        }
        if (index.display && !mBlockDisplays.contains(*index.display)) {
            warn("Block " + id.toString() + ": display '" + index.display->toString() + "' not found");
        }
        mBlocks.emplace(id, BlockEntry{id, std::move(index), std::move(data), std::move(packName)});
    }

    info(
        "Loaded " + std::to_string(mGuns.size()) + " gun(s), " + std::to_string(mAmmo.size()) + " ammo type(s), "
        + std::to_string(mAttachments.size()) + " attachment(s), " + std::to_string(mVariants.size()) + " variant(s), "
        + std::to_string(mSlotAdapters.size()) + " slot adapter(s), " + std::to_string(mRecipes.size()) + " recipe(s), "
        + std::to_string(mBlocks.size()) + " block(s), " + std::to_string(mDataScripts.size()) + " gun logic script(s)"
    );
}

GunEntry const* GunPackRegistry::gun(ResourceId const& id) const {
    auto it = mGuns.find(id);
    return it == mGuns.end() ? nullptr : &it->second;
}

AmmoEntry const* GunPackRegistry::ammo(ResourceId const& id) const {
    auto it = mAmmo.find(id);
    return it == mAmmo.end() ? nullptr : &it->second;
}

AttachmentEntry const* GunPackRegistry::attachment(ResourceId const& id) const {
    auto it=mAttachments.find(id); return it==mAttachments.end() ? nullptr : &it->second;
}
AttachmentDisplay const* GunPackRegistry::attachmentDisplay(ResourceId const& id) const {
    auto it=mAttachmentDisplays.find(id); return it==mAttachmentDisplays.end() ? nullptr : &it->second;
}

VariantEntry const* GunPackRegistry::variant(ResourceId const& id) const {
    auto it=mVariants.find(id); return it==mVariants.end() ? nullptr : &it->second;
}
SlotAdapterEntry const* GunPackRegistry::slotAdapter(ResourceId const& id) const {
    auto it=mSlotAdapters.find(id); return it==mSlotAdapters.end() ? nullptr : &it->second;
}
AttachmentDisplay const* GunPackRegistry::variantDisplay(ResourceId const& id) const {
    auto it=mVariantDisplays.find(id); return it==mVariantDisplays.end() ? nullptr : &it->second;
}
AttachmentDisplay const* GunPackRegistry::slotAdapterDisplay(ResourceId const& id) const {
    auto it=mSlotAdapterDisplays.find(id); return it==mSlotAdapterDisplays.end() ? nullptr : &it->second;
}
std::vector<VariantEntry const*> GunPackRegistry::variantsFor(ResourceId const& attachment) const {
    std::vector<VariantEntry const*> out;
    for (auto const& key:gun::variant::variantsFor(mVariantRules,attachment.toString(),mRuleTags))
        if (auto id=ResourceId::parse(key)) if (auto entry=variant(*id)) out.push_back(entry);
    return out;
}
std::vector<SlotAdapterEntry const*> GunPackRegistry::slotAdaptersFor(ResourceId const& gunId,std::string_view type) const {
    std::vector<SlotAdapterEntry const*> out;
    for (auto const& key:gun::adapter::available(gunId.toString(),type,mRuleTags,mAdapterRules))
        if (auto id=ResourceId::parse(key)) if (auto entry=slotAdapter(*id)) out.push_back(entry);
    return out;
}

GunDisplay const* GunPackRegistry::gunDisplay(ResourceId const& id) const {
    auto it = mGunDisplays.find(id);
    return it == mGunDisplays.end() ? nullptr : &it->second;
}

WorkbenchRecipe const* GunPackRegistry::recipe(ResourceId const& id) const {
    auto it = mRecipes.find(id);
    return it == mRecipes.end() ? nullptr : &it->second;
}

RecipeFilter const* GunPackRegistry::recipeFilter(ResourceId const& id) const {
    auto it = mRecipeFilters.find(id);
    return it == mRecipeFilters.end() ? nullptr : &it->second;
}

BlockEntry const* GunPackRegistry::block(ResourceId const& id) const {
    auto it = mBlocks.find(id);
    return it == mBlocks.end() ? nullptr : &it->second;
}

BlockDisplay const* GunPackRegistry::blockDisplay(ResourceId const& id) const {
    auto it = mBlockDisplays.find(id);
    return it == mBlockDisplays.end() ? nullptr : &it->second;
}

PackInfo const* GunPackRegistry::packInfo(std::string const& ns) const {
    auto it = mPackInfos.find(ns);
    return it == mPackInfos.end() ? nullptr : &it->second;
}

std::optional<std::string> GunPackRegistry::readFile(std::string_view path) const {
    return readFile(path,ResourceLookup::Direct);
}

std::optional<std::string> GunPackRegistry::readParticleDefinition(ResourceId const& id) const {
    if (!isParticleAssetId(id)) return std::nullopt;
    return readFile(assetPath(id, "particle_definitions", ".particle.json"), ResourceLookup::Direct);
}

std::set<std::string> GunPackRegistry::listFiles(std::string_view prefix) const {
    std::set<std::string> out;
    for (auto const& source:mSources) for (auto const& file:source->list(prefix)) out.insert(file);
    return out;
}

std::optional<LanguageOrigin> GunPackRegistry::languageOrigin(std::string const& key,std::string const& locale) const {
    for (auto const& code:{normalizeLanguage(locale),std::string("en_us")}) {
        auto values=mLanguages.find(code);
        if (values==mLanguages.end() || !values->second.contains(key)) continue;
        if (auto l=mLanguageOrigins.find(code);l!=mLanguageOrigins.end())
            if (auto it=l->second.find(key);it!=l->second.end()) return it->second;
        return std::nullopt; // this locale's builtin won; do not report an English source
    }
    return std::nullopt;
}

std::optional<std::string> GunPackRegistry::readFile(std::string_view path,ResourceLookup mode) const {
    if (mode!=ResourceLookup::Direct && mode!=ResourceLookup::Listed) return std::nullopt;
    auto selected=resolve(path,mode);
    return selected.empty() ? std::nullopt : std::move(selected.front().bytes);
}

std::vector<ResolvedResource> GunPackRegistry::resolve(std::string_view path,ResourceLookup mode) const {
    std::vector<ResolvedResource> out;
    auto append=[&](auto const& source) {
        if (!source->contains(path)) return false;
        out.push_back({source->name(),source->read(path)});
        return true;
    };
    if (mode==ResourceLookup::Direct) {
        for (auto const& source:mSources) if (append(source)) return out;
    } else if (mode==ResourceLookup::Listed) {
        for (auto it=mSources.rbegin();it!=mSources.rend();++it) if (append(*it)) return out;
    } else if (mode==ResourceLookup::ListedStack) {
        for (auto const& source:mSources) append(source);
    } else {
        // Forge getResourceStack expands children, then reverses the collected
        // list. Within this single delegating pack its children are reversed.
        for (auto it=mSources.rbegin();it!=mSources.rend();++it) append(*it);
    }
    if (auto text=builtinAsset(path)) {
        ResolvedResource fallback{"<builtin>",std::string(*text),true};
        if (mode==ResourceLookup::ListedStack || mode==ResourceLookup::ResourceStack) out.insert(out.begin(),std::move(fallback));
        else out.push_back(std::move(fallback));
    }
    return out;
}

bool GunPackRegistry::hasFile(std::string const& path) const {
    return mAssetPaths.contains(path) || builtinAsset(path).has_value();
}

} // namespace tacz::pack
