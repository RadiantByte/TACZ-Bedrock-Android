#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include <set>

#include "pack/GunData.h"
#include "pack/GunDisplay.h"
#include "pack/GunPackParser.h"
#include "pack/ResourceId.h"
#include "pack/PackItems.h"
#include "pack/AttachmentData.h"
#include "pack/AttachmentVariantData.h"
#include "pack/WorkbenchData.h"
#include "gun/AttachmentVariantRules.h"
#include "gun/SlotAdapters.h"

// Discovers TACZ gun packs in a folder (same layout as Java's .minecraft/tacz)
// and loads their common data. Mirrors GunPackLoader + CommonAssetsManager.
namespace tacz::pack {

// Read-only view of one gun pack (folder today; zip later).
class PackSource {
public:
    virtual ~PackSource() = default;

    [[nodiscard]] virtual std::string const& name() const = 0;
    // Paths relative to the pack root using '/', under the given prefix (e.g. "data/").
    [[nodiscard]] virtual std::vector<std::string> list(std::string_view prefix) const = 0;
    [[nodiscard]] virtual std::optional<std::string> read(std::string_view path) const = 0;
    // Separate discovery from opening: a selected but unreadable file must not
    // silently fall back to a lower-priority source.
    [[nodiscard]] virtual bool contains(std::string_view path) const { return read(path).has_value(); }
};

std::unique_ptr<PackSource> openFolderPack(std::filesystem::path const& root);

struct GunEntry {
    ResourceId   id;
    GunIndexData index;
    GunData      data;
    std::string  packName;
};

struct AmmoEntry {
    ResourceId    id;
    AmmoIndexData index;
    std::string   packName;
};

struct LoadedPack {
    std::string name;
    PackMeta    meta;
};

struct AttachmentEntry {
    ResourceId id;
    AttachmentIndexData index;
    AttachmentData data;
    std::string packName;
};
using AttachmentTagTable = std::map<ResourceId,std::vector<std::string>>;

// Retrieval operation, not file extension: Java's direct and listing APIs can
// deliberately select different contents for the very same path.
enum class ResourceLookup { Direct, Listed, ListedStack, ResourceStack };
struct ResolvedResource {
    std::string pack;
    std::optional<std::string> bytes; // selected supplier may fail to open
    bool builtin=false;
};
struct LanguageOrigin {
    std::string nameSpace,pack,path;
};

class GunPackRegistry {
public:
    using LogFn = std::function<void(std::string const&)>;

    // Scans `folder` for sub-folders containing gunpack.meta.json, then loads every pack.
    // Problems are reported through `warn` and the offending entry is skipped, like TACZ does.
    void loadFolder(std::filesystem::path const& folder, LogFn const& info, LogFn const& warn);
    void loadFolders(std::vector<std::filesystem::path> const& folders, LogFn const& info, LogFn const& warn);

    // Loads already-opened packs in the supplied delegate order. Precedence is
    // determined by the consumer's retrieval operation, not the pack's name.
    // The registry keeps the packs open so assets can be read on demand.
    void load(std::vector<std::unique_ptr<PackSource>> packs, LogFn const& info, LogFn const& warn);

    void clear();
    [[nodiscard]] uint64_t generation() const { return mGeneration; }

    [[nodiscard]] GunEntry const*   gun(ResourceId const& id) const;
    [[nodiscard]] AmmoEntry const*  ammo(ResourceId const& id) const;
    [[nodiscard]] AttachmentEntry const* attachment(ResourceId const& id) const;
    [[nodiscard]] AttachmentDisplay const* attachmentDisplay(ResourceId const& id) const;
    [[nodiscard]] std::map<ResourceId,AttachmentEntry> const& attachments() const { return mAttachments; }
    [[nodiscard]] AttachmentTagTable const& allowAttachments() const { return mAllowAttachments; }
    [[nodiscard]] AttachmentTagTable const& attachmentTags() const { return mAttachmentTags; }

    // Attachment variants and slot adapters (index/attachment_variants, index/slot_adapters; Java 1.2.0).
    [[nodiscard]] std::map<ResourceId,VariantEntry> const& variants() const { return mVariants; }
    [[nodiscard]] std::map<ResourceId,SlotAdapterEntry> const& slotAdapters() const { return mSlotAdapters; }
    [[nodiscard]] VariantEntry const* variant(ResourceId const& id) const;
    [[nodiscard]] SlotAdapterEntry const* slotAdapter(ResourceId const& id) const;
    [[nodiscard]] AttachmentDisplay const* variantDisplay(ResourceId const& id) const;
    [[nodiscard]] AttachmentDisplay const* slotAdapterDisplay(ResourceId const& id) const;
    // Variants that apply to an attachment (targets / target_tags), ordered by sort then id.
    [[nodiscard]] std::vector<VariantEntry const*> variantsFor(ResourceId const& attachment) const;
    // Slot adapters the gun offers for an attachment type constant (SCOPE ...), in the gun's tag order.
    [[nodiscard]] std::vector<SlotAdapterEntry const*> slotAdaptersFor(ResourceId const& gun, std::string_view type) const;
    // Rule-level views of the same data (normalized "ns:path" keys), rebuilt on every load.
    [[nodiscard]] gun::AttachmentTagTable const& ruleTags() const { return mRuleTags; }
    [[nodiscard]] gun::variant::Table const& variantRules() const { return mVariantRules; }
    [[nodiscard]] gun::adapter::Table const& adapterRules() const { return mAdapterRules; }
    [[nodiscard]] ShellDisplay const* ammoShell(ResourceId const& id) const {
        auto it=mAmmoShells.find(id); return it==mAmmoShells.end() ? nullptr : &it->second;
    }
    [[nodiscard]] GunDisplay const* gunDisplay(ResourceId const& id) const;
    [[nodiscard]] std::set<ResourceId> const& particleDefinitions() const { return mParticleDefinitions; }
    [[nodiscard]] std::optional<std::string> readParticleDefinition(ResourceId const& id) const;
    [[nodiscard]] std::optional<ResourceId> ammoSlot(ResourceId const& id) const {
        auto it=mAmmoSlots.find(id); return it==mAmmoSlots.end() ? std::nullopt : std::optional(it->second);
    }
    [[nodiscard]] std::string localize(std::string const& key,std::string const& locale) const { return lookupTranslation(mLanguages,key,locale); }
    [[nodiscard]] std::string packDisplayName(ResourceId const& id,std::string const& locale) const;
    [[nodiscard]] std::optional<LanguageOrigin> languageOrigin(std::string const& key,std::string const& locale) const;
    [[nodiscard]] LanguageTable const& languages() const { return mLanguages; }

    // Reads a file by pack-relative path (e.g. "assets/tacz/textures/gun/uv/ak47.png");
    // Java getResource semantics: the first containing delegate wins. Listing
    // consumers (e.g. sounds) must explicitly request Listed instead.
    [[nodiscard]] std::optional<std::string> readFile(std::string_view path) const;
    [[nodiscard]] std::optional<std::string> readFile(std::string_view path,ResourceLookup mode) const;
    [[nodiscard]] std::vector<ResolvedResource> resolve(std::string_view path,ResourceLookup mode) const;
    [[nodiscard]] std::set<std::string> listFiles(std::string_view prefix) const;
    [[nodiscard]] bool hasFile(std::string const& path) const;
    // Per-gun startup audit, aggregated once (including clip-keyed sounds).
    [[nodiscard]] std::map<ResourceId,std::vector<std::string>> const& assetIssues() const { return mAssetIssues; }
    // Attachment id -> install/uninstall sound files its display names that no pack provides.
    [[nodiscard]] std::map<ResourceId,std::vector<std::string>> const& attachmentAssetIssues() const { return mAttachmentAssetIssues; }

    [[nodiscard]] std::map<ResourceId, GunEntry> const&  guns() const { return mGuns; }
    [[nodiscard]] std::map<ResourceId, AmmoEntry> const& ammos() const { return mAmmo; }
    [[nodiscard]] std::vector<LoadedPack> const&         packs() const { return mPacks; }

    // Gun Smith Table data: recipes, merged recipe filters, workbench blocks, and pack metadata.
    [[nodiscard]] std::map<ResourceId, WorkbenchRecipe> const& recipes() const { return mRecipes; }
    [[nodiscard]] WorkbenchRecipe const*                       recipe(ResourceId const& id) const;
    [[nodiscard]] std::map<ResourceId, RecipeFilter> const&    recipeFilters() const { return mRecipeFilters; }
    [[nodiscard]] RecipeFilter const*                          recipeFilter(ResourceId const& id) const;
    [[nodiscard]] std::map<ResourceId, BlockEntry> const&      blocks() const { return mBlocks; }
    [[nodiscard]] BlockEntry const*                            block(ResourceId const& id) const;
    [[nodiscard]] std::map<ResourceId, BlockDisplay> const&    blockDisplays() const { return mBlockDisplays; }
    [[nodiscard]] BlockDisplay const*                          blockDisplay(ResourceId const& id) const;
    [[nodiscard]] std::map<std::string, PackInfo> const&       packInfos() const { return mPackInfos; }
    [[nodiscard]] PackInfo const*                              packInfo(std::string const& ns) const;

    // Lua sources found under data/<ns>/scripts/*.lua, keyed by id (e.g. tacz:xmag_reload_logic).
    [[nodiscard]] std::map<ResourceId, std::string> const& dataScripts() const { return mDataScripts; }
    [[nodiscard]] std::map<ResourceId, std::string> const& assetScripts() const { return mAssetScripts; }

private:
    uint64_t mGeneration=0;
    std::vector<std::unique_ptr<PackSource>> mSources; // packs with a valid gunpack.meta.json
    std::vector<LoadedPack>                  mPacks;
    std::map<ResourceId, GunEntry>           mGuns;
    std::map<ResourceId, AmmoEntry>          mAmmo;
    std::map<ResourceId,AttachmentEntry>     mAttachments;
    std::map<ResourceId,AttachmentDisplay>   mAttachmentDisplays;
    AttachmentTagTable mAllowAttachments, mAttachmentTags;
    std::map<ResourceId,VariantEntry>        mVariants;
    std::map<ResourceId,SlotAdapterEntry>    mSlotAdapters;
    std::map<ResourceId,AttachmentDisplay>   mVariantDisplays, mSlotAdapterDisplays;
    gun::AttachmentTagTable                  mRuleTags;
    gun::variant::Table                      mVariantRules;
    gun::adapter::Table                      mAdapterRules;
    std::map<ResourceId, GunDisplay>         mGunDisplays;
    std::set<ResourceId>                    mParticleDefinitions;
    std::map<ResourceId,ResourceId>          mAmmoSlots;
    std::map<ResourceId,ShellDisplay>        mAmmoShells;
    LanguageTable                          mLanguages;
    std::map<std::string,std::map<std::string,LanguageOrigin>> mLanguageOrigins;
    std::map<std::string,std::string>       mPackDisplayNames; // namespace -> gunpack_info.name translation key
    std::map<std::string, PackInfo>          mPackInfos;
    std::map<ResourceId, WorkbenchRecipe>    mRecipes;
    std::map<ResourceId, RecipeFilter>       mRecipeFilters;
    std::map<ResourceId, BlockEntry>         mBlocks;
    std::map<ResourceId, BlockDisplay>       mBlockDisplays;
    std::map<ResourceId, std::string>        mDataScripts;
    std::map<ResourceId, std::string>        mAssetScripts;
    std::set<std::string,std::less<>>        mAssetPaths;
    std::map<ResourceId,std::vector<std::string>> mAssetIssues, mAttachmentAssetIssues;
};

// CommonGunIndex.checkIndex / checkData. Returns an error message, or empty if valid.
// Also fills inaccuracy defaults in place, as TACZ does.
std::string validateGun(GunIndexData const& index, GunData& data);

} // namespace tacz::pack
