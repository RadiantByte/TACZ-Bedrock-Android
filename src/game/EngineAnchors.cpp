#include "BulletHoles3D.hpp"
#include "EngineAnchors.hpp"
#include "Minecraft26_71.hpp"
#include "ScriptBridge.hpp"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <android/log.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <atomic>
#include <charconv>
#include <chrono>
#include <ctime>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <elf.h>
#include <link.h>
#include <memory>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <pl/memory/Hook.hpp>

#include "model/CrawlPitch.h"
#include "model/FunctionalBones.h"
#include "model/ThirdPersonPose.h"

static std::mutex gHeatMutex;
static std::array<float, 32> gHeatFloats{};
static int gHeatCount = 0;
static std::chrono::steady_clock::time_point gHeatSampleTime;

void publishHeat(const char* data) {
    std::array<float, 32> sample{};
    int count = 0;
    while (*data && count < 8) {
        int x = 0, y = 0, w = 0, h = 0, used = 0;
        if (std::sscanf(data, "%d_%d_%d_%d%n", &x, &y, &w, &h, &used) != 4 || used <= 0) break;
        const size_t i = static_cast<size_t>(count) * 4;
        sample[i] = std::clamp(x * .001f, -2.f, 2.f);
        sample[i + 1] = std::clamp(y * .001f, -2.f, 2.f);
        sample[i + 2] = std::clamp(w * .001f, .001f, .5f);
        sample[i + 3] = std::clamp(h * .001f, .001f, .5f);
        ++count;
        data += used;
        if (*data++ != '_') break;
    }

    std::lock_guard lock(gHeatMutex);
    gHeatFloats = sample;
    gHeatCount = count;
    gHeatSampleTime = std::chrono::steady_clock::now();
}

int copyHeatBlobs(float* out, int maxBlobs) {
    std::lock_guard lock(gHeatMutex);
    if (std::chrono::steady_clock::now() - gHeatSampleTime > std::chrono::milliseconds(280)) return 0;
    const int count = std::min(gHeatCount, maxBlobs);
    std::copy_n(gHeatFloats.begin(), count * 4, out);
    return count;
}

static std::atomic<bool> gArmed{false};

void setWalkCapActive(bool active) {
    gArmed.store(active, std::memory_order_relaxed);
}

namespace tacz::android {
namespace {

constexpr const char* kTag = "TaCZ-Android";

using namespace profile;

constexpr size_t kClientSkinRefOffset = 0x20;
constexpr size_t kSerializedSkinImageOffset = 0x60;
constexpr size_t kMceImageWidthOff = 0x04;
constexpr size_t kMceImageHeightOff = 0x08;
constexpr size_t kMceImageBlobDataOff = 0x18;
constexpr size_t kMceImageBlobSizeOff = 0x28;
constexpr size_t kBoneOrientationSize = 0xE8;
constexpr size_t kBoneOrientationNameStrOff = 0x10;
constexpr size_t kBoneOrientationRotOff = 0x84;

constexpr size_t kUiCtxClientOffset = 0x8;
constexpr size_t kUiCtxVtableDrawImage = 9;
constexpr size_t kUiCtxVtableFlushImages = 11;
constexpr size_t kUiCtxVtableGetTexture = 33;

constexpr size_t kActorStateVectorOffset = 0x230;
constexpr size_t kActorAabbShapeOffset = 0x238;
constexpr size_t kActorRotationOffset = 0x240;

constexpr size_t kPlayerSuppliesOffset = 0x5A8;
constexpr size_t kSuppliesInventoryOffset = 0xB8;
constexpr size_t kSuppliesSelectedSlotOffset = 0x10;

constexpr size_t kLrpClientOffset = 0x1120;

constexpr size_t kLrpCameraClientOffset = 0x1100;

constexpr uint32_t kCameraComponentHash = 0x4F6047C7u;
constexpr size_t kCameraComponentStride = 0x120;
constexpr size_t kCameraComponentOrientationOffset = 0x30;
constexpr size_t kClientOptionsOffset = 0x3C8;
constexpr size_t kOptionsVtableGet = 28;
constexpr int32_t kOptionIdThirdPerson = 3;
constexpr size_t kOptionImplOffset = 0x08;
constexpr size_t kOptionOverrideOffset = 0x1A0;
constexpr size_t kIntOptionValueOffset = 0x18;
constexpr size_t kInventoryVtableGetItem = 8;
constexpr size_t kInventoryVtableGetSize = 21;

constexpr size_t kInputReqUnblockedToStandOffset = 0x0C;
constexpr size_t kInputReqUnblockedToSneakOffset = 0x0D;

constexpr size_t kItemStackItemCounterOffset = 0x8;
constexpr size_t kItemStackUserDataOffset = 0x10;
constexpr size_t kItemStackCountOffset = 0x22;
constexpr size_t kItemStackValidOffset = 0x23;

constexpr size_t kCompoundTagTreeEndOffset = 0x10;
constexpr size_t kNbtNodeKeyOffset = 0x20;
constexpr size_t kNbtNodeValueOffset = 0x40;
constexpr size_t kNbtNodeTypeOffset = 0x60;

constexpr uint32_t kNbtTypeByte = 1;
constexpr uint32_t kNbtTypeInt = 3;
constexpr uint32_t kNbtTypeString = 8;

constexpr size_t kMaxQueuedIconsPerFrame = 128;

struct UiVec2 {
    float x;
    float y;
};

struct UiColor {
    float r;
    float g;
    float b;
    float a;
};

struct ClientTexture {
    std::byte storage[24]{};
};

struct BedrockTextureData {
    ClientTexture clientTexture;
};

enum class ResourceFileSystem : int {
    UserPackage = 0,
};

uint64_t fnv1a64(std::string_view text) {
    if (text.empty()) return 0;

    constexpr uint64_t kOffset = 0xCBF29CE484222325ULL;
    constexpr uint64_t kPrime = 0x100000001B3ULL;
    uint64_t h = kOffset;
    for (unsigned char ch : text) {
        h = static_cast<uint64_t>(ch) ^ (kPrime * h);
    }
    return h;
}

class ResourceLocation {
public:
    ResourceFileSystem fileSystem;
    std::string path;
    uint64_t pathHash;
    uint64_t fullHash;

    explicit ResourceLocation(std::string_view value)
        : fileSystem(ResourceFileSystem::UserPackage),
          path(value),
          pathHash(fnv1a64(path)),
          fullHash(pathHash ^ static_cast<uint64_t>(fileSystem)) {}
};
static_assert(offsetof(ResourceLocation, path) == 0x8);
static_assert(offsetof(ResourceLocation, pathHash) == 0x20);
static_assert(offsetof(ResourceLocation, fullHash) == 0x28);

class TexturePtr {
public:
    std::shared_ptr<const BedrockTextureData> clientTexture;
    std::shared_ptr<ResourceLocation> resourceLocation;

    [[nodiscard]] const ClientTexture& getClientTexture() const {
        static const ClientTexture kEmpty{};
        return clientTexture ? clientTexture->clientTexture : kEmpty;
    }
};

class HashedString {
public:
    uint64_t hash;
    std::string value;
    mutable const HashedString* lastMatch;

    explicit HashedString(const char* text)
        : hash(fnv1a64(text ? std::string_view(text) : std::string_view())),
          value(text ? text : ""),
          lastMatch(nullptr) {}
};

struct QueuedIcon {
    TexturePtr tex;
    float x = 0.0f;
    float y = 0.0f;
    float size = 16.0f;
    float alpha = 1.0f;
};

struct PhdrMatch {
    bool found = false;
    bool buildIdOk = false;
    uintptr_t base = 0;
    uintptr_t textBegin = 0;
    uintptr_t textEnd = 0;
};

bool isSafePtr(const void* p) {
    if (!p) return false;

    const uintptr_t raw = reinterpret_cast<uintptr_t>(p) & 0x00FFFFFFFFFFFFFFULL;
    return raw >= 0x10000ULL && raw < 0x0001000000000000ULL;
}

bool readLibcxxString(const void* strAddr, std::string_view& out, size_t maxLen = 256) {
    if (!isSafePtr(strAddr)) return false;
    const auto* bytes = reinterpret_cast<const uint8_t*>(strAddr);
    const uint8_t tag = bytes[0];
    if ((tag & 1u) == 0u) {

        const size_t len = tag >> 1u;
        if (len > 22u) return false;
        out = std::string_view(reinterpret_cast<const char*>(bytes + 1), len);
        return true;
    }

    size_t len = 0;
    const char* data = nullptr;
    std::memcpy(&len, bytes + 0x8, sizeof(len));
    std::memcpy(&data, bytes + 0x10, sizeof(data));
    if (len > maxLen || (len > 0 && !isSafePtr(data))) return false;
    out = std::string_view(len > 0 ? data : "", len);
    return true;
}

const std::byte* findCompoundNode(const void* compound, std::string_view key) {
    if (!isSafePtr(compound)) return nullptr;
    const auto* base = reinterpret_cast<const std::byte*>(compound);
    const void* endSentinel = base + kCompoundTagTreeEndOffset;
    const void* cur = nullptr;
    std::memcpy(&cur, endSentinel, sizeof(cur));

    for (int depth = 0; depth < 64 && isSafePtr(cur) && cur != endSentinel; ++depth) {
        const auto* node = reinterpret_cast<const std::byte*>(cur);
        std::string_view nodeKey;
        if (!readLibcxxString(node + kNbtNodeKeyOffset, nodeKey)) return nullptr;
        const int cmp = key.compare(nodeKey);
        if (cmp == 0) return node;
        const size_t branchOffset = (cmp < 0) ? 0x0u : 0x8u;
        std::memcpy(&cur, node + branchOffset, sizeof(cur));
    }
    return nullptr;
}

bool readNbtString(const void* compound, std::string_view key, std::string& out) {
    const auto* node = findCompoundNode(compound, key);
    if (!node) return false;
    uint32_t ty = 0;
    std::memcpy(&ty, node + kNbtNodeTypeOffset, sizeof(ty));
    if (ty != kNbtTypeString) return false;
    std::string_view sv;
    if (!readLibcxxString(node + kNbtNodeValueOffset, sv, 1024)) return false;
    out.assign(sv.data(), sv.size());
    return true;
}

const void* readNbtCompound(const void* parent, std::string_view key) {
    const auto* node = findCompoundNode(parent, key);
    if (!node) return nullptr;
    uint32_t type = 0;
    std::memcpy(&type, node + kNbtNodeTypeOffset, sizeof(type));
    return type == 10 ? node + 0x38 : nullptr;
}

const void* taczItemProperties(const void* userData) {
    const void* properties = readNbtCompound(userData, "DynamicProperties");
    return readNbtCompound(properties, "5b984bb6-ecdd-4135-a04b-151c0a230eb3");
}

bool readNbtInt(const void* compound, std::string_view key, int& out) {
    const auto* node = findCompoundNode(compound, key);
    if (!node) return false;
    uint32_t ty = 0;
    std::memcpy(&ty, node + kNbtNodeTypeOffset, sizeof(ty));
    if (ty != kNbtTypeInt) return false;
    int32_t v = 0;
    std::memcpy(&v, node + kNbtNodeValueOffset, sizeof(v));
    out = static_cast<int>(v);
    return true;
}

bool readNbtBool(const void* compound, std::string_view key, bool& out) {
    const auto* node = findCompoundNode(compound, key);
    if (!node) return false;
    uint32_t ty = 0;
    std::memcpy(&ty, node + kNbtNodeTypeOffset, sizeof(ty));
    if (ty != kNbtTypeByte) return false;
    int8_t v = 0;
    std::memcpy(&v, node + kNbtNodeValueOffset, sizeof(v));
    out = (v != 0);
    return true;
}

std::mutex gKnownItemsMutex;

std::unordered_map<std::string, std::string> gKnownGunItems;

std::unordered_map<std::string, std::string> gKnownAmmoItems;

std::unordered_map<std::string, std::string> gKnownAttItems;

bool isLegacyCarrierRawName(std::string_view raw) {
    return raw == "tacz:modern_kinetic_gun" || raw == "modern_kinetic_gun" ||
           raw == "tacz:ammo" || raw == "ammo" ||
           raw == "tacz:attachment" || raw == "attachment";
}

CarrierKind classifyCarrierName(std::string_view raw, std::string* impliedId = nullptr) {
    if (raw == "tacz:modern_kinetic_gun" || raw == "modern_kinetic_gun") return CarrierKind::Gun;
    if (raw == "tacz:ammo" || raw == "ammo") return CarrierKind::Ammo;
    if (raw == "tacz:attachment" || raw == "attachment") return CarrierKind::Attachment;
    if (raw == "tacz:ammo_box" || raw == "ammo_box") return CarrierKind::AmmoBox;
    if (raw == "tacz:creative_ammo" || raw == "creative_ammo" ||
        raw == "tacz:creative_ammo_all" || raw == "creative_ammo_all") return CarrierKind::CreativeAmmo;

    std::lock_guard lock(gKnownItemsMutex);
    const std::string key(raw);
    if (auto it = gKnownGunItems.find(key); it != gKnownGunItems.end()) {
        if (impliedId) *impliedId = it->second;
        return CarrierKind::Gun;
    }
    if (auto it = gKnownAmmoItems.find(key); it != gKnownAmmoItems.end()) {
        if (impliedId) *impliedId = it->second;
        return CarrierKind::Ammo;
    }
    if (auto it = gKnownAttItems.find(key); it != gKnownAttItems.end()) {
        if (impliedId) *impliedId = it->second;
        return CarrierKind::Attachment;
    }

    if (raw.starts_with("tacz:att_") && raw.size() > 9) {
        if (impliedId) *impliedId = "tacz:" + std::string(raw.substr(9));
        return CarrierKind::Attachment;
    }
    if (raw.starts_with("att_") && raw.size() > 4) {
        if (impliedId) *impliedId = "tacz:" + std::string(raw.substr(4));
        return CarrierKind::Attachment;
    }
    return CarrierKind::None;
}

bool endsWith(const char* str, const char* suffix) {
    if (!str || !suffix) return false;
    const size_t sl = std::strlen(str);
    const size_t sufl = std::strlen(suffix);
    return sl >= sufl && std::memcmp(str + sl - sufl, suffix, sufl) == 0;
}

bool checkGnuBuildId(const dl_phdr_info* info) {
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        const Elf64_Phdr& ph = info->dlpi_phdr[i];
        if (ph.p_type != PT_NOTE || ph.p_memsz < sizeof(Elf64_Nhdr)) continue;
        const auto* ptr = reinterpret_cast<const uint8_t*>(info->dlpi_addr + ph.p_vaddr);
        const auto* end = ptr + ph.p_memsz;
        while (ptr + sizeof(Elf64_Nhdr) <= end) {
            Elf64_Nhdr nh{};
            std::memcpy(&nh, ptr, sizeof(nh));
            ptr += sizeof(Elf64_Nhdr);
            const size_t nameAligned = (nh.n_namesz + 3u) & ~3u;
            const size_t descAligned = (nh.n_descsz + 3u) & ~3u;
            if (ptr + nameAligned + descAligned > end) break;
            if (nh.n_type == NT_GNU_BUILD_ID && nh.n_namesz == 4 &&
                std::memcmp(ptr, "GNU", 4) == 0 && nh.n_descsz == kExpectedBuildId.size()) {
                if (std::memcmp(ptr + nameAligned, kExpectedBuildId.data(), kExpectedBuildId.size()) == 0) {
                    return true;
                }
            }
            ptr += nameAligned + descAligned;
        }
    }
    return false;
}

int phdrCallback(dl_phdr_info* info, size_t, void* data) {
    auto* out = static_cast<PhdrMatch*>(data);
    if (!info->dlpi_name || !endsWith(info->dlpi_name, "libminecraftpe.so")) return 0;
    out->found = true;
    out->base = static_cast<uintptr_t>(info->dlpi_addr);
    out->buildIdOk = checkGnuBuildId(info);
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        const Elf64_Phdr& ph = info->dlpi_phdr[i];
        if (ph.p_type == PT_LOAD && (ph.p_flags & (PF_R | PF_X)) == (PF_R | PF_X)) {
            out->textBegin = ph.p_vaddr;
            out->textEnd = ph.p_vaddr + ph.p_memsz;
            break;
        }
    }
    return 1;
}

bool matchesAnchor(const PhdrMatch& match, const AnchorSpec& spec) {
    const uintptr_t offset = spec.rva + spec.guardOffset;
    if (spec.rva < match.textBegin || offset + sizeof(spec.words) > match.textEnd) return false;
    const auto* bytes = reinterpret_cast<const std::byte*>(match.base + offset);
    for (size_t i = 0; i < spec.words.size(); ++i) {
        uint32_t opcode = 0;
        std::memcpy(&opcode, bytes + i * sizeof(opcode), sizeof(opcode));
        if ((opcode & spec.masks[i]) != spec.words[i]) return false;
    }
    return true;
}

bool matchesCall(const PhdrMatch& match, uintptr_t callRva, uintptr_t targetRva) {
    if (callRva < match.textBegin || callRva + sizeof(uint32_t) > match.textEnd) return false;
    uint32_t opcode = 0;
    std::memcpy(&opcode, reinterpret_cast<const void*>(match.base + callRva), sizeof(opcode));
    if ((opcode & 0xfc000000) != 0x94000000) return false;
    int64_t delta = opcode & 0x03ffffff;
    if ((delta & 0x02000000) != 0) delta -= 0x04000000;
    return static_cast<int64_t>(callRva) + delta * 4 == static_cast<int64_t>(targetRva);
}

using ScreenViewRenderFn = void (*)(void* self, void* renderContext);
using ItemRendererRenderGuiItemNewFn = uint64_t (*)(
    void* self,
    void* baseActorRenderCtx,
    void* itemStackBase,
    unsigned int mode,
    unsigned char isFoil,
    uint64_t extra,
    float x,
    float y,
    float alpha,
    float scale,
    float maxFrame
);
using GetLocalPlayerFn = void* (*)(void* clientInstance);
using IsShowingMenuFn = bool (*)(void* clientInstance);
using GetCarriedItemFn = const void* (*)(void* player);
using GetRawNameIdFn = std::string (*)(const void* itemStackBase);
using GetFovFn = float (*)(void* levelRendererPlayer, float delta, int enableVariableFov);
using ApplyTurnDeltaFn = void (*)(void* localPlayer, float* vec2Delta);
using TickPlayerBboxFn = void (*)(
    const void* strictCtx,
    const void* aabb,
    void* request,
    float sneakHeight,
    const void* collisionViews,
    const void* region
);
using GetPlayerGameTypeFn = int (*)(const void* player);
using InvGetSizeFn = int (*)(const void* inventory);
using InvGetItemFn = const void* (*)(const void* inventory, int slot);

struct alignas(8) OptEntityContext {
    uintptr_t entityRegistry = 0;
    uintptr_t enttRegistry = 0;
    uint32_t entityId = 0xFFFFFFFFu;
    uint32_t pad0 = 0;
    uint8_t hasValue = 0;
    uint8_t pad1[7]{};
};
static_assert(sizeof(OptEntityContext) == 0x20);

using GetCameraEntityFn = OptEntityContext (*)(void* clientInstance);
using SetupCameraFn = void (*)(void* levelRendererPlayer, void* camera, float alpha);
using RenderLevelPrepFn = void (*)(void* screen, void* screenCtx, void* levelRenderer, void* actor);
using InGameRenderFn = void (*)(void* screen, void* screenCtx, void* frame);

std::mutex gHookMutex;
void* gScreenViewTarget = nullptr;
ScreenViewRenderFn gOrigScreenViewRender = nullptr;
void* gItemRendererTarget = nullptr;
ItemRendererRenderGuiItemNewFn gOrigRenderGuiItemNew = nullptr;
void* gGetFovTarget = nullptr;
GetFovFn gOrigGetFov = nullptr;
void* gApplyTurnDeltaTarget = nullptr;
ApplyTurnDeltaFn gOrigApplyTurnDelta = nullptr;
void* gSetupCameraTarget = nullptr;
SetupCameraFn gOrigSetupCamera = nullptr;
void* gRenderLevelPrepTarget = nullptr;
RenderLevelPrepFn gOrigRenderLevelPrep = nullptr;
void* gInGameRenderTarget = nullptr;
InGameRenderFn gOrigInGameRender = nullptr;
void* gTickPlayerBboxTarget = nullptr;
TickPlayerBboxFn gOrigTickPlayerBbox = nullptr;

GetLocalPlayerFn gGetLocalPlayer = nullptr;
GetCarriedItemFn gGetCarriedItem = nullptr;
const void* gUiDraw = nullptr;
const void* gUiFlush = nullptr;
const void* gUiTexture = nullptr;
const void* gInvItem = nullptr;
const void* gInvSize = nullptr;
IsShowingMenuFn gIsShowingMenu = nullptr;
GetCameraEntityFn gGetCameraEntity = nullptr;
GetRawNameIdFn gGetRawNameId = nullptr;
GetPlayerGameTypeFn gGetPlayerGameType = nullptr;
bool gHeldBridgeReady = false;

EngineAnchors::FrameCallback gFrameCb;
EngineAnchors::IconResolveCallback gIconResolveCb;
EngineAnchors::FovCallback gFovCb;
EngineAnchors::CameraBoneCallback gCameraBoneCb;
EngineAnchors::ThirdPersonPoseCallback gThirdPersonPoseCb;
using ApplyToPoseFn = void (*)(void* self, const void* ctx, void* renderParams, void* boneMap, float blendWeight);
void* gApplyToPoseTarget = nullptr;
ApplyToPoseFn gOrigApplyToPose = nullptr;
std::atomic<void*> gLastLocalPlayerPtr{nullptr};
std::atomic<int> gRenderParamsActorOff{-1};
std::atomic<int32_t> gViewPerspective{0};
std::atomic<bool> gLoggedFirst3pPose{false};

EngineAnchors::ThirdPersonItemCallback gThirdPersonItemCb;
using ItemInHandRenderItemFn = void (*)(
    void* self, void* renderContext, void* entity, const void* item,
    bool posAndRotSetByJSON, uint8_t itemFlags, bool useMatrixAsIs, bool renderingMainHand);
void* gRenderItemTarget = nullptr;
ItemInHandRenderItemFn gOrigRenderItem = nullptr;
std::atomic<bool> gLoggedThirdPersonItem{false};

EngineAnchors::PlayerSkinCallback gPlayerSkinCb;
using UpdateSkinFn = void (*)(void* self, const void* skinRef, const void* skinImg, const void* capeImg);
void* gUpdateSkinTarget = nullptr;
UpdateSkinFn gOrigUpdateSkin = nullptr;
std::mutex gSkinCaptureMutex;
void* gTrackedLocalSkinInfo = nullptr;
uint64_t gLastSkinHash = 0;

bool extractVerifiedMceImage(const void* imgPtr, int& outW, int& outH, std::vector<uint8_t>& outRgba) {
    if (!isSafePtr(imgPtr)) return false;
    const auto* b = reinterpret_cast<const std::byte*>(imgPtr);
    uint32_t w = 0, h = 0;
    const uint8_t* data = nullptr;
    uint64_t sz = 0;
    std::memcpy(&w, b + kMceImageWidthOff, sizeof(w));
    std::memcpy(&h, b + kMceImageHeightOff, sizeof(h));
    std::memcpy(&data, b + kMceImageBlobDataOff, sizeof(data));
    std::memcpy(&sz, b + kMceImageBlobSizeOff, sizeof(sz));
    if (!isSafePtr(data)) return false;

    if (w == 0 || h == 0) {
        if (sz == 0x4000u) { w = 64; h = 64; }
        else if (sz == 0x10000u) { w = 128; h = 128; }
        else if (sz == 0x2000u) { w = 64; h = 32; }
    }
    if (!((w == 64 && h == 64) || (w == 64 && h == 32) || (w == 128 && h == 128) || (w == 128 && h == 64))) {
        return false;
    }
    const uint64_t expect = static_cast<uint64_t>(w) * static_cast<uint64_t>(h) * 4ULL;
    if (sz != expect) return false;

    const int dstW = static_cast<int>(w);
    const int dstH = static_cast<int>(w);
    outRgba.assign(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 4u, 0u);
    std::memcpy(outRgba.data(), data, static_cast<size_t>(expect));

    const int sc = dstW / 64;
    auto copyBlock = [&](int sx, int sy, int dx, int dy, int bw, int bh) {
        for (int y = 0; y < bh * sc; ++y) {
            for (int x = 0; x < bw * sc; ++x) {
                const size_t si = (static_cast<size_t>(sy * sc + y) * dstW + static_cast<size_t>(sx * sc + x)) * 4u;
                const size_t di = (static_cast<size_t>(dy * sc + y) * dstW + static_cast<size_t>(dx * sc + x)) * 4u;
                outRgba[di + 0] = outRgba[si + 0];
                outRgba[di + 1] = outRgba[si + 1];
                outRgba[di + 2] = outRgba[si + 2];
                outRgba[di + 3] = outRgba[si + 3];
            }
        }
    };
    auto blendOverlay = [&](int sx, int sy, int dx, int dy, int bw, int bh) {
        for (int y = 0; y < bh * sc; ++y) {
            for (int x = 0; x < bw * sc; ++x) {
                const size_t si = (static_cast<size_t>(sy * sc + y) * dstW + static_cast<size_t>(sx * sc + x)) * 4u;
                const size_t di = (static_cast<size_t>(dy * sc + y) * dstW + static_cast<size_t>(dx * sc + x)) * 4u;
                const uint32_t sa = outRgba[si + 3];
                if (sa == 0) continue;
                const uint32_t inv = 255u - sa;
                outRgba[di + 0] = static_cast<uint8_t>((outRgba[si + 0] * sa + outRgba[di + 0] * inv + 127u) / 255u);
                outRgba[di + 1] = static_cast<uint8_t>((outRgba[si + 1] * sa + outRgba[di + 1] * inv + 127u) / 255u);
                outRgba[di + 2] = static_cast<uint8_t>((outRgba[si + 2] * sa + outRgba[di + 2] * inv + 127u) / 255u);
                outRgba[di + 3] = 255u;
            }
        }
    };

    if (static_cast<int>(h) == dstH / 2) {
        copyBlock(40, 16, 32, 48, 16, 16);
    } else {
        bool leftHasPx = false;
        for (int y = 48 * sc; y < 64 * sc && !leftHasPx; ++y) {
            for (int x = 32 * sc; x < 48 * sc; ++x) {
                if (outRgba[(static_cast<size_t>(y) * dstW + static_cast<size_t>(x)) * 4u + 3] > 16) {
                    leftHasPx = true;
                    break;
                }
            }
        }
        if (!leftHasPx) {
            copyBlock(40, 16, 32, 48, 16, 16);
        }

        blendOverlay(40, 32, 40, 16, 16, 16);
        blendOverlay(48, 48, 32, 48, 16, 16);
    }

    int opaqueArmPx = 0;
    for (int y = 16 * sc; y < 32 * sc; ++y) {
        for (int x = 40 * sc; x < 56 * sc; ++x) {
            if (outRgba[(static_cast<size_t>(y) * dstW + static_cast<size_t>(x)) * 4u + 3] > 128) {
                ++opaqueArmPx;
            }
        }
    }
    if (opaqueArmPx < 32 * sc * sc) return false;

    outW = dstW;
    outH = dstH;
    return true;
}

void detourUpdateSkin(void* self, const void* skinRef, const void* skinImg, const void* capeImg) {
    if (gOrigUpdateSkin) {
        gOrigUpdateSkin(self, skinRef, skinImg, capeImg);
    }
    if (!gPlayerSkinCb || !isSafePtr(self)) return;

    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
    bool ok = false;

    const void* skinImpl = nullptr;
    std::memcpy(&skinImpl, reinterpret_cast<const std::byte*>(self) + kClientSkinRefOffset, sizeof(skinImpl));
    if (isSafePtr(skinImpl)) {
        ok = extractVerifiedMceImage(reinterpret_cast<const std::byte*>(skinImpl) + kSerializedSkinImageOffset, w, h, rgba);
    }
    if (!ok && isSafePtr(skinImg)) {
        ok = extractVerifiedMceImage(skinImg, w, h, rgba);
    }
    if (!ok) return;

    uint64_t hash = 0xCBF29CE484222325ULL;
    const size_t step = std::max<size_t>(1, rgba.size() / 2048);
    for (size_t i = 0; i < rgba.size(); i += step) {
        hash = (hash ^ rgba[i]) * 0x100000001B3ULL;
    }

    EngineAnchors::PlayerSkinCallback cbCopy;
    {
        std::lock_guard slock(gSkinCaptureMutex);
        const bool inWorld = (gLastLocalPlayerPtr.load(std::memory_order_acquire) != nullptr);
        if (gTrackedLocalSkinInfo != nullptr && gTrackedLocalSkinInfo != self && inWorld) {
            return;
        }
        if (gTrackedLocalSkinInfo == self && hash == gLastSkinHash) {
            return;
        }
        gTrackedLocalSkinInfo = self;
        gLastSkinHash = hash;
        cbCopy = gPlayerSkinCb;
    }

    __android_log_print(
        ANDROID_LOG_INFO, kTag,
        "Captured local player skin %dx%d (info=%p hash=%016llx)",
        w, h, self, static_cast<unsigned long long>(hash)
    );
    if (cbCopy) {
        cbCopy(w, h, std::move(rgba));
    }
}

bool extractCarrierNbt(const void* stack, CarrierNbt& out, bool forGui = false);

bool readMatrixStackTop(const void* matrixStack, glm::mat4& out) {
    if (!isSafePtr(matrixStack)) return false;
    const auto* bytes = reinterpret_cast<const std::byte*>(matrixStack);
    uintptr_t map = 0;
    uint64_t begin = 0, end = 0;
    std::memcpy(&map, bytes + 0x08, sizeof(map));
    std::memcpy(&begin, bytes + 0x20, sizeof(begin));
    std::memcpy(&end, bytes + 0x28, sizeof(end));
    if (!isSafePtr(reinterpret_cast<const void*>(map)) || begin + end == 0) return false;

    if (begin > (1ULL << 20) || end > (1ULL << 20)) return false;
    if (end == 0) return false;
    const uint64_t index = begin + end - 1;
    const uint64_t mapByteOffset = (index >> 3u) & ~7ULL;
    uintptr_t block = 0;
    std::memcpy(&block, reinterpret_cast<const void*>(map + mapByteOffset), sizeof(block));
    if (!isSafePtr(reinterpret_cast<const void*>(block))) return false;
    const uintptr_t matrixAddr = block + (index & 0x3FULL) * 64ULL;
    if (!isSafePtr(reinterpret_cast<const void*>(matrixAddr))) return false;
    float values[16]{};
    std::memcpy(values, reinterpret_cast<const void*>(matrixAddr), sizeof(values));
    for (float v : values) {
        if (!std::isfinite(v) || std::fabs(v) > 1.0e7f) return false;
    }
    std::memcpy(&out, values, sizeof(values));
    return true;
}

bool readThirdPersonView(const void* renderContext, glm::mat4& world, glm::mat4& projection) {
    if (!isSafePtr(renderContext)) return false;
    const auto* ctx = reinterpret_cast<const std::byte*>(renderContext);
    const void* screen = nullptr;
    std::memcpy(&screen, ctx + 0x28, sizeof(screen));
    if (!isSafePtr(screen)) return false;
    const void* camera = nullptr;
    std::memcpy(&camera, reinterpret_cast<const std::byte*>(screen) + 0x18, sizeof(camera));
    if (!isSafePtr(camera)) return false;
    const auto* cam = reinterpret_cast<const std::byte*>(camera);

    return readMatrixStackTop(cam + 0x48, world) && readMatrixStackTop(cam + 0x88, projection);
}

bool isThirdPersonWorldFlags(uint8_t flags) {
    constexpr uint8_t firstPerson = 1u << 0;
    constexpr uint8_t world = 1u << 1;
    constexpr uint8_t ui = 1u << 2;
    return (flags & world) != 0 && (flags & (firstPerson | ui)) == 0;
}

struct DropVisuals {
    std::mutex mutex;
    std::array<int64_t, 48> ids{};
    std::atomic<int64_t> untilMs{0};
    size_t count = 0;
} gDropVisuals;

int64_t monotonicMillis() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::optional<int64_t> readActorUniqueId(const void* actor);

void publishDropVisuals(std::string_view data) {
    std::array<int64_t, 48> ids{};
    size_t count = 0;
    while (!data.empty() && count < ids.size()) {
        const auto token = data.substr(0, data.find('_'));
        const auto end = token.data() + token.size();
        auto result = std::from_chars(token.data(), end, ids[count]);
        if (result.ec != std::errc{} || result.ptr != end) return;
        ++count;
        if (token.size() == data.size()) break;
        data.remove_prefix(token.size() + 1);
    }
    std::lock_guard lock(gDropVisuals.mutex);
    gDropVisuals.ids = ids;
    gDropVisuals.count = count;
    gDropVisuals.untilMs.store(count ? monotonicMillis() + 1000 : 0, std::memory_order_release);
}

bool hasDropVisual(const void* actor) {
    const auto until = gDropVisuals.untilMs.load(std::memory_order_acquire);
    if (!until || until <= monotonicMillis()) return false;
    const auto id = readActorUniqueId(actor);
    if (!id) return false;
    std::lock_guard lock(gDropVisuals.mutex);
    const auto begin = gDropVisuals.ids.begin();
    const auto end = begin + gDropVisuals.count;
    return std::find(begin, end, *id) != end;
}

void detourRenderItem(
    void* self, void* renderContext, void* entity, const void* item,
    bool posAndRotSetByJSON, uint8_t itemFlags, bool useMatrixAsIs, bool renderingMainHand
) {
    if (isThirdPersonWorldFlags(itemFlags) && hasDropVisual(entity)) return;
    auto nativeDraw = [&]() {
        if (gOrigRenderItem) {
            gOrigRenderItem(self, renderContext, entity, item, posAndRotSetByJSON,
                            itemFlags, useMatrixAsIs, renderingMainHand);
        }
    };

    {
        glm::mat4 holeView{1.0f}, holeProj{1.0f};
        if (readThirdPersonView(renderContext, holeView, holeProj)) {
            bholes::captureCamera(glm::value_ptr(holeView), glm::value_ptr(holeProj));
        }
    }

    if (!gThirdPersonItemCb || !isThirdPersonWorldFlags(itemFlags) || !renderingMainHand) {
        nativeDraw();
        return;
    }
    void* localPlayer = gLastLocalPlayerPtr.load(std::memory_order_acquire);
    if (!isSafePtr(localPlayer) || entity != localPlayer || !isSafePtr(renderContext) || !isSafePtr(item)) {
        nativeDraw();
        return;
    }

    CarrierNbt carried;
    if (!extractCarrierNbt(item, carried) || carried.kind != CarrierKind::Gun || carried.gunId.empty()) {
        nativeDraw();
        return;
    }

    glm::mat4 world{1.0f}, projection{1.0f};
    if (!readThirdPersonView(renderContext, world, projection)) {
        nativeDraw();
        return;
    }

    EngineAnchors::ThirdPersonItemView view;
    view.gunId = carried.gunId;
    view.world = world;
    view.projection = projection;

    bool suppress = false;
    try {
        suppress = gThirdPersonItemCb(view);
    } catch (...) {
        suppress = false;
    }
    if (suppress) {
        if (!gLoggedThirdPersonItem.exchange(true, std::memory_order_relaxed)) {
            __android_log_print(ANDROID_LOG_INFO, kTag,
                "[3p-render] intercepted local gun '%s' flags=0x%x (native static attachable suppressed)",
                carried.gunId.c_str(), itemFlags);
        }
        return;
    }
    nativeDraw();
}

void detourApplyToPose(void* self, const void* ctx, void* renderParams, void* boneMap, float blendWeight) {
    if (gOrigApplyToPose) {
        gOrigApplyToPose(self, ctx, renderParams, boneMap, blendWeight);
    }
    if (!gThirdPersonPoseCb || !isSafePtr(renderParams) || !isSafePtr(boneMap)) return;
    void* localPlayer = gLastLocalPlayerPtr.load(std::memory_order_acquire);
    if (!isSafePtr(localPlayer)) return;

    int actorOff = gRenderParamsActorOff.load(std::memory_order_acquire);
    const auto* rpBytes = reinterpret_cast<const std::byte*>(renderParams);
    bool isLocal = false;
    if (actorOff >= 0) {
        void* candidate = nullptr;
        std::memcpy(&candidate, rpBytes + actorOff, sizeof(candidate));
        isLocal = (candidate == localPlayer);
    } else {
        for (int off = 0x00; off <= 0x48; off += 8) {
            void* candidate = nullptr;
            std::memcpy(&candidate, rpBytes + off, sizeof(candidate));
            if (candidate == localPlayer) {
                gRenderParamsActorOff.store(off, std::memory_order_release);
                actorOff = off;
                isLocal = true;
                __android_log_print(ANDROID_LOG_INFO, kTag, "[3p-pose] Discovered RenderParams::mActor @ +0x%X", off);
                break;
            }
        }
    }
    if (!isLocal) return;

    const ThirdPersonPoseState st = gThirdPersonPoseCb();

    if (!st.holdingGun || st.animName.empty()) return;
    const auto* mapBytes = reinterpret_cast<const std::byte*>(boneMap);
    const std::byte* node = nullptr;
    std::memcpy(&node, mapBytes + 0x10, sizeof(node));
    size_t updated = 0;
    model::ArmPoseDeg applied{};
    for (int guard = 0; isSafePtr(node) && guard < 64; ++guard) {
        std::byte* begin = nullptr;
        std::byte* end = nullptr;
        std::memcpy(&begin, node + 0x18, sizeof(begin));
        std::memcpy(&end, node + 0x20, sizeof(end));
        const std::byte* next = nullptr;
        std::memcpy(&next, node, sizeof(next));
        node = next;
        if (!isSafePtr(begin) || end <= begin) continue;
        const auto span = static_cast<size_t>(end - begin);
        if (span % kBoneOrientationSize || span / kBoneOrientationSize > 256) continue;
        std::byte *head = nullptr, *right = nullptr, *left = nullptr;
        for (auto* bone = begin; bone < end; bone += kBoneOrientationSize) {
            std::string_view name;
            if (!readLibcxxString(bone + kBoneOrientationNameStrOff, name, 9)) continue;
            if (name == "head" || name == "Head") head = bone;
            else if (name == "rightArm" || name == "rightarm" || name == "right_arm") right = bone;
            else if (name == "leftArm" || name == "leftarm" || name == "left_arm") left = bone;
            if (head && right && left) break;
        }
        if (!head || !right || !left) continue;
        float angles[2]{};
        std::memcpy(angles, head + kBoneOrientationRotOff, sizeof(angles));
        if (!std::isfinite(angles[0]) || !std::isfinite(angles[1])) continue;
        auto pose = model::computeThirdPersonArmPose(st.animName, angles[0], angles[1], st.aimProgress);
        if (!pose.valid) continue;
        const float reload = st.reloading ? std::sin(st.reloadProgress * 3.14159265f) : 0.f;
        const float sprint = st.sprinting ? 1.f : 0.f;
        const float restLift = gViewPerspective.load(std::memory_order_relaxed) == 2 ? 7.f : 4.f;
        const float lift = (st.sprinting || st.reloading || st.animName == "minigun") ? 0.f :
            restLift * (1.f - std::clamp(st.aimProgress, 0.f, 1.f)) * (1.f - st.melee);
        pose.rightArm.x -= lift;
        pose.leftArm.x -= lift;
        pose.rightArm.x += 20.f * reload + 28.f * sprint - 11.f * st.recoilKick - 37.f * st.melee;
        pose.rightArm.y += 12.f * reload - 18.f * sprint + 15.f * st.melee;
        pose.leftArm.x += 43.f * reload + 18.f * sprint - 5.f * st.recoilKick;
        pose.leftArm.y += -28.f * reload + 15.f * sprint;
        std::memcpy(right + kBoneOrientationRotOff, &pose.rightArm.x, sizeof(angles));
        std::memcpy(left + kBoneOrientationRotOff, &pose.leftArm.x, sizeof(angles));
        applied = pose;
        updated += 2;
    }

    if (updated > 0 && !gLoggedFirst3pPose.exchange(true, std::memory_order_relaxed)) {
        __android_log_print(
            ANDROID_LOG_INFO, kTag,
            "[3p-pose] Active anim=%s gun=%s right=(%.1f,%.1f,%.1f) left=(%.1f,%.1f,%.1f) bones=%zu",
            st.animName.c_str(), st.gunId.c_str(),
            applied.rightArm.x, applied.rightArm.y, applied.rightArm.z,
            applied.leftArm.x, applied.leftArm.y, applied.leftArm.z, updated
        );
    }
}
std::atomic<uint64_t> gCameraInjected{0};
std::atomic<bool> gLoggedFirstCamRoll{false};
std::atomic<bool> gCustomIconsEnabled{true};
std::atomic<float> gTurnSensScale{1.0f};
std::atomic<bool> gCrawlOverrideActive{false};
std::atomic<bool> gGunHeldForPitch{false};
std::atomic<bool> gCrawlingForPitch{false};
std::atomic<bool> gLocalPosValid{false};
std::atomic<float> gLocalPosX{0.0f};
std::atomic<float> gLocalPosY{0.0f};
std::atomic<float> gLocalPosZ{0.0f};
std::atomic<float> gLocalPitchDeg{0.0f};
std::atomic<bool> gLoggedFirstCrawlTighten{false};
std::mutex gInvQueryMutex;
std::string gInvAmmoQuery;
std::string gBoxAmmoId;
int gBoxAmmoCount = 0;
std::atomic<bool> gLoggedFirstHeld{false};
std::atomic<bool> gLoggedFirstIcon{false};
std::atomic<uint64_t> gIconCalls{0};
std::atomic<uint64_t> gIconTaczSeen{0};
std::atomic<uint64_t> gIconReplaced{0};
std::atomic<uint64_t> gRecoilApplied{0};

std::atomic<int> gPendingWorkbenchKind{0};
std::atomic<uint32_t> gPendingHfHits{0};
std::atomic<uint32_t> gPendingHfHeadshots{0};
std::atomic<uint32_t> gPendingHfKills{0};
std::atomic<uint32_t> gPendingHfHeadshotKills{0};
std::atomic<uint32_t> gPendingHfCountedKills{0};

bool receiveScriptSignal(std::string_view signal) {
    if (signal == "wb_open_gun") gPendingWorkbenchKind.store(1, std::memory_order_release);
    else if (signal == "wb_open_ammo") gPendingWorkbenchKind.store(2, std::memory_order_release);
    else if (signal == "wb_open_att") gPendingWorkbenchKind.store(3, std::memory_order_release);
    else if (signal.starts_with("box_")) {
        const auto sep = signal.find('_', 4);
        if (sep == std::string_view::npos || sep + 1 >= signal.size()) return false;
        int count = 0;
        const auto end = signal.data() + sep;
        const auto parsed = std::from_chars(signal.data() + 4, end, count);
        if (parsed.ec != std::errc{} || parsed.ptr != end || count < 0 || count > 960) return false;
        std::lock_guard lock(gInvQueryMutex);
        gBoxAmmoId = signal.substr(sep + 1);
        gBoxAmmoCount = count;
    }
    else if (signal == "hf_count") gPendingHfCountedKills.fetch_add(1, std::memory_order_relaxed);
    else if (signal.starts_with("heat_batch_")) publishHeat(signal.data() + sizeof("heat_batch_") - 1);
    else if (signal.starts_with("drop_batch_")) publishDropVisuals(signal.substr(sizeof("drop_batch_") - 1));
    else return false;
    return true;
}

void detourTickPlayerBbox(
    const void* strictCtx,
    const void* aabb,
    void* request,
    float sneakHeight,
    const void* collisionViews,
    const void* region
) {
    if (gOrigTickPlayerBbox) {
        gOrigTickPlayerBbox(strictCtx, aabb, request, sneakHeight, collisionViews, region);
    }
    if (!gCrawlOverrideActive.load(std::memory_order_relaxed)) return;
    if (!gLocalPosValid.load(std::memory_order_relaxed)) return;
    if (!isSafePtr(aabb) || !isSafePtr(request)) return;

    float box[6]{};
    std::memcpy(box, aabb, sizeof(box));
    if (!std::isfinite(box[0]) || !std::isfinite(box[1]) || !std::isfinite(box[2]) ||
        !std::isfinite(box[3]) || !std::isfinite(box[4]) || !std::isfinite(box[5])) {
        return;
    }
    const float cx = 0.5f * (box[0] + box[3]);
    const float cz = 0.5f * (box[2] + box[5]);
    const float dx = cx - gLocalPosX.load(std::memory_order_relaxed);
    const float dz = cz - gLocalPosZ.load(std::memory_order_relaxed);
    const float dy = box[1] - gLocalPosY.load(std::memory_order_relaxed);

    if ((dx * dx + dz * dz) <= 4.0f && std::fabs(dy) <= 3.0f) {
        auto* req = reinterpret_cast<uint8_t*>(request);
        req[kInputReqUnblockedToStandOffset] = 0;
        req[kInputReqUnblockedToSneakOffset] = 0;
        if (!gLoggedFirstCrawlTighten.exchange(true, std::memory_order_relaxed)) {
            __android_log_print(
                ANDROID_LOG_INFO, kTag,
                "Native prone/crawl active via PlayerBoundingBoxStateUpdateSystem (aabbH=%.2f)",
                box[4] - box[1]
            );
        }
    }
}

std::mutex gRecoilMutex;
float gPendingRecoilPitch = 0.0f;
float gPendingRecoilYaw = 0.0f;
float gPendingLookPitch = 0.0f, gPendingLookYaw = 0.0f;
thread_local bool tInRecoilApply = false;

using OptionsGetFn = void* (*)(void* options, int32_t optionId);

int32_t readThirdPersonPerspective(void* levelRendererPlayer) {
    if (!isSafePtr(levelRendererPlayer)) return -1;
    const void* client = nullptr;
    std::memcpy(&client, reinterpret_cast<const std::byte*>(levelRendererPlayer) + kLrpClientOffset, sizeof(client));
    if (!isSafePtr(client)) return -1;

    void* options = nullptr;
    std::memcpy(&options, reinterpret_cast<const std::byte*>(client) + kClientOptionsOffset, sizeof(options));
    if (!isSafePtr(options)) return -1;

    const void* const* vtbl = nullptr;
    std::memcpy(&vtbl, options, sizeof(vtbl));
    if (!isSafePtr(vtbl)) return -1;

    const void* getFnPtr = vtbl[kOptionsVtableGet];
    if (!isSafePtr(getFnPtr)) return -1;
    auto getFn = reinterpret_cast<OptionsGetFn>(const_cast<void*>(getFnPtr));

    const void* opt = getFn(options, kOptionIdThirdPerson);
    for (int hop = 0; hop < 8 && isSafePtr(opt); ++hop) {
        const void* impl = nullptr;
        std::memcpy(&impl, reinterpret_cast<const std::byte*>(opt) + kOptionImplOffset, sizeof(impl));
        if (!isSafePtr(impl)) break;
        const void* overrideOpt = nullptr;
        std::memcpy(&overrideOpt, reinterpret_cast<const std::byte*>(impl) + kOptionOverrideOffset, sizeof(overrideOpt));
        if (!overrideOpt) break;
        if (!isSafePtr(overrideOpt)) return -1;
        opt = overrideOpt;
    }
    if (!isSafePtr(opt)) return -1;

    int32_t value = -1;
    std::memcpy(&value, reinterpret_cast<const std::byte*>(opt) + kIntOptionValueOffset, sizeof(value));
    if (value < 0 || value > 8) return -1;
    return value;
}

uintptr_t findEcsComponent(uintptr_t reg, uint32_t entity, uint32_t hash, size_t stride) {
    if (!isSafePtr(reinterpret_cast<const void*>(reg))) return 0;
    uintptr_t bucketBegin = 0, bucketEnd = 0;
    std::memcpy(&bucketBegin, reinterpret_cast<const void*>(reg + 0x38), sizeof(bucketBegin));
    std::memcpy(&bucketEnd, reinterpret_cast<const void*>(reg + 0x40), sizeof(bucketEnd));
    if (!isSafePtr(reinterpret_cast<const void*>(bucketBegin)) || bucketEnd <= bucketBegin) return 0;
    const size_t numBuckets = (bucketEnd - bucketBegin) >> 3u;
    if (numBuckets == 0 || numBuckets > (1u << 20u)) return 0;

    uintptr_t packedBegin = 0, packedEnd = 0;
    std::memcpy(&packedBegin, reinterpret_cast<const void*>(reg + 0x50), sizeof(packedBegin));
    std::memcpy(&packedEnd, reinterpret_cast<const void*>(reg + 0x58), sizeof(packedEnd));
    if (!isSafePtr(reinterpret_cast<const void*>(packedBegin)) || packedEnd <= packedBegin) return 0;

    const size_t bucketIdx = static_cast<size_t>(hash & static_cast<uint32_t>(numBuckets - 1u));
    size_t idx = SIZE_MAX;
    std::memcpy(&idx, reinterpret_cast<const void*>(bucketBegin + bucketIdx * sizeof(size_t)), sizeof(idx));

    uintptr_t node = 0;
    for (int hop = 0; hop < 64 && idx != SIZE_MAX; ++hop) {
        if (idx >= (packedEnd - packedBegin) / 32u) return 0;
        const size_t byteOff = idx * 32u;
        const uintptr_t cand = packedBegin + byteOff;
        uint32_t h = 0;
        std::memcpy(&h, reinterpret_cast<const void*>(cand + 0x08), sizeof(h));
        if (h == hash) {
            node = cand;
            break;
        }
        std::memcpy(&idx, reinterpret_cast<const void*>(cand), sizeof(idx));
    }
    if (!node) return 0;

    uintptr_t storage = 0;
    std::memcpy(&storage, reinterpret_cast<const void*>(node + 0x10), sizeof(storage));
    if (!isSafePtr(reinterpret_cast<const void*>(storage))) return 0;

    uintptr_t sparseBegin = 0, sparseEnd = 0;
    std::memcpy(&sparseBegin, reinterpret_cast<const void*>(storage + 0x08), sizeof(sparseBegin));
    std::memcpy(&sparseEnd, reinterpret_cast<const void*>(storage + 0x10), sizeof(sparseEnd));
    if (!isSafePtr(reinterpret_cast<const void*>(sparseBegin)) || sparseEnd <= sparseBegin) return 0;

    const size_t pageIdx = static_cast<size_t>((entity >> 11u) & 0x7Fu);
    if (pageIdx >= ((sparseEnd - sparseBegin) >> 3u)) return 0;

    uintptr_t sparsePage = 0;
    std::memcpy(&sparsePage, reinterpret_cast<const void*>(sparseBegin + pageIdx * sizeof(uintptr_t)), sizeof(sparsePage));
    if (!isSafePtr(reinterpret_cast<const void*>(sparsePage))) return 0;

    const size_t inPage = static_cast<size_t>(entity & 0x7FFu);
    uint32_t slot = 0;
    std::memcpy(&slot, reinterpret_cast<const void*>(sparsePage + inPage * sizeof(uint32_t)), sizeof(slot));

    const uint32_t entVer = entity & 0xFFFC0000u;
    if ((slot ^ entVer) > 0x3FFFEu) return 0;

    uintptr_t densePagesBegin = 0;
    std::memcpy(&densePagesBegin, reinterpret_cast<const void*>(storage + 0x50), sizeof(densePagesBegin));
    if (!isSafePtr(reinterpret_cast<const void*>(densePagesBegin))) return 0;

    const size_t densePageOff = static_cast<size_t>((slot & 0x3FF80u) >> 4u);
    uintptr_t densePage = 0;
    std::memcpy(&densePage, reinterpret_cast<const void*>(densePagesBegin + densePageOff), sizeof(densePage));
    if (!isSafePtr(reinterpret_cast<const void*>(densePage))) return 0;

    const size_t denseInPage = static_cast<size_t>(slot & 0x7Fu);
    return densePage + denseInPage * stride;
}

std::optional<int64_t> readActorUniqueId(const void* player) {
    if (!isSafePtr(player)) return std::nullopt;
    const auto* actor = static_cast<const std::byte*>(player);
    uintptr_t registry = 0;
    uint32_t entity = 0;
    std::memcpy(&registry, actor + 0x10, sizeof(registry));
    std::memcpy(&entity, actor + 0x18, sizeof(entity));
    const uintptr_t address = findEcsComponent(registry, entity, 0x18F957AFu, sizeof(int64_t));
    if (!address) return std::nullopt;
    int64_t uniqueId;
    std::memcpy(&uniqueId, reinterpret_cast<const void*>(address), sizeof(uniqueId));
    if (uniqueId == -1 || uniqueId == 0) return std::nullopt;
    return uniqueId;
}

float* findCameraOrientationPtr(uintptr_t reg, uint32_t entity) {
    const uintptr_t cc = findEcsComponent(reg, entity, kCameraComponentHash, kCameraComponentStride);
    if (!cc) return nullptr;
    auto* orient = reinterpret_cast<float*>(cc + kCameraComponentOrientationOffset);
    float q[4]{};
    std::memcpy(q, orient, sizeof(q));
    const float n2 = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
    if (!std::isfinite(n2) || n2 < 0.90f || n2 > 1.10f) return nullptr;
    return orient;
}

bool quatNear(const float a[4], const glm::quat& b) {
    const float eps = 1e-4f;
    const bool same = std::fabs(a[0] - b.x) < eps && std::fabs(a[1] - b.y) < eps &&
                      std::fabs(a[2] - b.z) < eps && std::fabs(a[3] - b.w) < eps;
    const bool neg = std::fabs(a[0] + b.x) < eps && std::fabs(a[1] + b.y) < eps &&
                     std::fabs(a[2] + b.z) < eps && std::fabs(a[3] + b.w) < eps;
    return same || neg;
}

struct CameraRenderScope {
    struct Saved {
        void* client = nullptr;
        uintptr_t reg = 0;
        uint32_t entity = 0xFFFFFFFFu;
        glm::quat before{1.0f, 0.0f, 0.0f, 0.0f};
        glm::quat after{1.0f, 0.0f, 0.0f, 0.0f};
    };
    bool hasSaved = false;
    Saved saved{};
    CameraRenderScope* prev = nullptr;

    static thread_local CameraRenderScope* current;

    CameraRenderScope() : prev(current) {
        if (prev) prev->restore();
        current = this;
    }

    void restore() {
        if (!hasSaved) return;
        const Saved s = saved;
        hasSaved = false;
        if (!gGetCameraEntity || !isSafePtr(s.client)) return;

        const OptEntityContext opt = gGetCameraEntity(s.client);
        if (!opt.hasValue || opt.enttRegistry != s.reg || opt.entityId != s.entity) return;
        if (float* orient = findCameraOrientationPtr(opt.enttRegistry, opt.entityId)) {
            float cur[4]{};
            std::memcpy(cur, orient, sizeof(cur));
            if (quatNear(cur, s.after)) {
                const float orig[4] = {s.before.x, s.before.y, s.before.z, s.before.w};
                std::memcpy(orient, orig, sizeof(orig));
            }
        }
    }

    ~CameraRenderScope() {
        restore();
        current = prev;
    }
};
thread_local CameraRenderScope* CameraRenderScope::current = nullptr;

void detourRenderLevelPrep(void* screen, void* screenCtx, void* levelRenderer, void* actor) {
    CameraRenderScope scope;
    if (isSafePtr(levelRenderer) && isSafePtr(actor)) GunRenderer3D::markWorldPass();
    if (gOrigRenderLevelPrep) gOrigRenderLevelPrep(screen, screenCtx, levelRenderer, actor);
}

void detourInGameRender(void* screen, void* screenCtx, void* frame) {
    CameraRenderScope scope;
    if (gOrigInGameRender) gOrigInGameRender(screen, screenCtx, frame);
}

void detourSetupCamera(void* self, void* camera, float alpha) {
    if (CameraRenderScope::current) {
        CameraRenderScope::current->restore();
    }
    if (CameraRenderScope::current && gCameraBoneCb && gGetCameraEntity &&
        gViewPerspective.load(std::memory_order_relaxed) == 0 && isSafePtr(self)) {
        const glm::quat anim = gCameraBoneCb();
        if (std::isfinite(anim.w) && std::isfinite(anim.x) && std::isfinite(anim.y) && std::isfinite(anim.z) &&
            (std::fabs(anim.x) > 1e-6f || std::fabs(anim.y) > 1e-6f || std::fabs(anim.z) > 1e-6f)) {
            void* client = nullptr;
            std::memcpy(&client, reinterpret_cast<const std::byte*>(self) + kLrpCameraClientOffset, sizeof(client));
            if (isSafePtr(client)) {
                const OptEntityContext opt = gGetCameraEntity(client);
                if (opt.hasValue) {
                    if (float* orient = findCameraOrientationPtr(opt.enttRegistry, opt.entityId)) {
                        float q[4]{};
                        std::memcpy(q, orient, sizeof(q));
                        const glm::quat before(q[3], q[0], q[1], q[2]);
                        const glm::quat after = model::cameraEntityOrientation(before, anim);
                        if (std::isfinite(after.w) && std::isfinite(after.x) &&
                            std::isfinite(after.y) && std::isfinite(after.z)) {
                            const float out[4] = {after.x, after.y, after.z, after.w};
                            std::memcpy(orient, out, sizeof(out));
                            CameraRenderScope::current->saved = {client, opt.enttRegistry, opt.entityId, before, after};
                            CameraRenderScope::current->hasSaved = true;
                            gCameraInjected.fetch_add(1, std::memory_order_relaxed);
                            if (!gLoggedFirstCamRoll.exchange(true, std::memory_order_relaxed)) {
                                const glm::vec3 deg = glm::degrees(model::quaternionAngles(anim));
                                __android_log_print(
                                    ANDROID_LOG_INFO, kTag,
                                    "True 3-axis world camera-bone roll active via setupCamera (deg=%.2f, %.2f, %.2f)",
                                    deg.x, deg.y, deg.z
                                );
                            }
                        }
                    }
                }
            }
        }
    }
    if (gOrigSetupCamera) gOrigSetupCamera(self, camera, alpha);
}

float detourGetFov(void* self, float delta, int enableVariableFov) {
    const float orig = gOrigGetFov ? gOrigGetFov(self, delta, enableVariableFov) : 70.0f;

    if (enableVariableFov != 0 && isSafePtr(self)) {
        const int32_t persp = readThirdPersonPerspective(self);
        if (persp >= 0) {
            const int32_t prev = gViewPerspective.exchange(persp, std::memory_order_relaxed);
            if (prev != persp) {
                __android_log_print(
                    ANDROID_LOG_INFO, kTag,
                    "Camera perspective changed: %d -> %d (%s)",
                    prev, persp,
                    persp == 0 ? "first-person" : (persp == 1 ? "third-person-back" : "third-person-front")
                );
            }
        }
    }
    if (gFovCb && std::isfinite(orig) && orig > 5.0f && orig < 175.0f) {
        const float out = gFovCb(orig, enableVariableFov != 0);
        if (std::isfinite(out) && out > 5.0f && out < 175.0f) {
            return out;
        }
    }
    return orig;
}

void detourApplyTurnDelta(void* self, float* delta) {
    if (!gOrigApplyTurnDelta) return;
    if (!delta || tInRecoilApply) {
        gOrigApplyTurnDelta(self, delta);
        return;
    }
    float mod[2] = {delta[0], delta[1]};
    const float scale = std::clamp(gTurnSensScale.load(std::memory_order_relaxed), 0.1f, 2.0f);
    if (std::fabs(scale - 1.0f) > 0.002f) {
        mod[0] *= scale;
        mod[1] *= scale;
    }

    if (gGunHeldForPitch.load(std::memory_order_relaxed) &&
        gCrawlingForPitch.load(std::memory_order_relaxed) &&
        gLocalPosValid.load(std::memory_order_relaxed)) {
        const double curPitch = static_cast<double>(gLocalPitchDeg.load(std::memory_order_relaxed));
        const model::CrawlPitchLimits limits{};
        mod[0] = static_cast<float>(-model::crawlPitchDegrees(-static_cast<double>(mod[0]), curPitch, limits));
    }

    float rp = 0.0f, ry = 0.0f;
    {
        std::lock_guard lock(gRecoilMutex);
        rp = gPendingRecoilPitch;
        ry = gPendingRecoilYaw;
        gPendingRecoilPitch = 0.0f;
        gPendingRecoilYaw = 0.0f;
    }
    if (std::fabs(rp) > 1e-4f || std::fabs(ry) > 1e-4f) {

        mod[0] += rp;
        mod[1] += ry;
        gRecoilApplied.fetch_add(1, std::memory_order_relaxed);
    }
    gOrigApplyTurnDelta(self, mod);
}

void flushPendingRecoil(void* localPlayer) {
    if (!gOrigApplyTurnDelta || !isSafePtr(localPlayer)) return;
    float look[2]{};
    {
        std::lock_guard lock(gRecoilMutex);
        look[0] = gPendingLookPitch; look[1] = gPendingLookYaw;
        gPendingLookPitch = gPendingLookYaw = 0.0f;
    }
    if (std::fabs(look[0]) > 1e-4f || std::fabs(look[1]) > 1e-4f) detourApplyTurnDelta(localPlayer, look);
    float rp = 0.0f, ry = 0.0f;
    {
        std::lock_guard lock(gRecoilMutex);
        rp = gPendingRecoilPitch;
        ry = gPendingRecoilYaw;
        gPendingRecoilPitch = 0.0f;
        gPendingRecoilYaw = 0.0f;
    }
    if (std::fabs(rp) <= 1e-4f && std::fabs(ry) <= 1e-4f) return;
    float vec[2] = {std::clamp(rp, -20.0f, 20.0f), std::clamp(ry, -20.0f, 20.0f)};
    tInRecoilApply = true;
    gOrigApplyTurnDelta(localPlayer, vec);
    tInRecoilApply = false;
    gRecoilApplied.fetch_add(1, std::memory_order_relaxed);
}

thread_local void* tActiveUiCtx = nullptr;
thread_local int tRenderDepth = 0;
std::mutex gFrameDispatchMutex;
thread_local std::vector<QueuedIcon> tQueuedIcons;

bool extractCarrierNbt(const void* stack, CarrierNbt& out, bool forGui) {
    out = CarrierNbt{};
    if (!gGetRawNameId || !isSafePtr(stack)) return false;

    const auto* bytes = reinterpret_cast<const std::byte*>(stack);
    const void* itemCounter = nullptr;
    std::memcpy(&itemCounter, bytes + kItemStackItemCounterOffset, sizeof(itemCounter));
    if (!isSafePtr(itemCounter)) return false;

    const void* itemPtr = nullptr;
    std::memcpy(&itemPtr, itemCounter, sizeof(itemPtr));
    if (!isSafePtr(itemPtr)) return false;

    const uint8_t count = static_cast<uint8_t>(bytes[kItemStackCountOffset]);
    const uint8_t valid = static_cast<uint8_t>(bytes[kItemStackValidOffset]);
    if (count == 0 || valid == 0) return false;

    std::string raw = gGetRawNameId(stack);
    if (forGui && (raw == "tacz:statue" || raw == "statue")) {
        out.rawName = std::move(raw);
        return true;
    }
    std::string impliedId;
    const CarrierKind kind = classifyCarrierName(raw, &impliedId);
    if (kind == CarrierKind::None) return false;

    out.kind = kind;
    out.rawName = std::move(raw);
    if (kind == CarrierKind::Gun && !impliedId.empty()) {
        out.gunId = impliedId;
    } else if (kind == CarrierKind::Ammo && !impliedId.empty()) {
        out.ammoId = impliedId;
    }

    const void* userData = nullptr;
    std::memcpy(&userData, bytes + kItemStackUserDataOffset, sizeof(userData));
    if (isSafePtr(userData)) {
        if (kind == CarrierKind::Gun) {
            std::string nbtGun;
            if (readNbtString(userData, "GunId", nbtGun) && !nbtGun.empty()) {
                out.gunId = std::move(nbtGun);
            }
            if (!forGui) {
                const void* properties = taczItemProperties(userData);
                readNbtString(properties, "tacz:gun_instance", out.instanceId);
                std::string loaded;
                if (readNbtString(properties, "tacz:loaded", loaded)) {
                    int count = 0;
                    const auto end = loaded.data() + loaded.size();
                    const auto result = std::from_chars(loaded.data(), end, count);
                    if (result.ec == std::errc{} && result.ptr == end && count >= 0)
                        out.loadedRounds = count;
                }
                std::string packed;
                if (readNbtString(properties, "tacz:installed_attachments", packed)) {
                    auto resourceId = [](std::string_view item) {
                        std::string id(item);
                        if (auto colon = id.find(':'); colon != std::string::npos &&
                            id.substr(colon + 1).starts_with("att_")) id.erase(colon + 1, 4);
                        return id;
                    };
                    if (packed.starts_with("{")) {
                        const auto legacy = nlohmann::json::parse(packed, nullptr, false);
                        if (legacy.is_object()) {
                            for (size_t i = 0; i < out.installed.size(); ++i) {
                                const auto it = legacy.find(std::to_string(i));
                                if (it != legacy.end() && it->is_string()) out.installed[i] = resourceId(it->get<std::string>());
                            }
                        }
                    } else {
                        std::string_view rest(packed);
                        for (auto& attachment : out.installed) {
                            const auto comma = rest.find(',');
                            attachment = resourceId(rest.substr(0, comma));
                            if (comma == std::string_view::npos) break;
                            rest.remove_prefix(comma + 1);
                        }
                    }
                }
            }
            out.hasAmmoCount = readNbtInt(userData, "GunCurrentAmmoCount", out.ammoCount);
            out.hasFireMode = readNbtString(userData, "GunFireMode", out.fireMode);
            out.hasBarrel = readNbtBool(userData, "HasBulletInBarrel", out.bulletInBarrel);
        } else if (kind == CarrierKind::Ammo) {
            std::string nbtAmmo;
            if (readNbtString(userData, "AmmoId", nbtAmmo) && !nbtAmmo.empty()) {
                out.ammoId = std::move(nbtAmmo);
            }
        } else if (kind == CarrierKind::Attachment) {
            readNbtString(userData, "AttachmentId", out.attachmentId);
        }
    }
    return true;
}

using RenderHudCursorFn = void (*)(void*, void*, void*, void*, int);
RenderHudCursorFn gOrigRenderHudCursor = nullptr;
void* gHudCursorTarget = nullptr;

void detourRenderHudCursor(void* self, void* renderContext, void* client, void* owner, int pass) {
    if (gHeldBridgeReady && isSafePtr(client) && !gIsShowingMenu(client)) {
        if (void* player = gGetLocalPlayer(client); isSafePtr(player)) {
            CarrierNbt item;
            if (extractCarrierNbt(gGetCarriedItem(player), item, true) && item.kind == CarrierKind::Gun) return;
        }
    }
    if (gOrigRenderHudCursor) gOrigRenderHudCursor(self, renderContext, client, owner, pass);
}

TexturePtr uiGetTexture(void* uiCtx, std::string_view path) {
    if (!isSafePtr(uiCtx)) return {};
    void** vtable = *reinterpret_cast<void***>(uiCtx);
    if (!isSafePtr(vtable) || vtable[kUiCtxVtableGetTexture] != gUiTexture ||
        vtable[kUiCtxVtableDrawImage] != gUiDraw || vtable[kUiCtxVtableFlushImages] != gUiFlush) return {};
    using Fn = TexturePtr (*)(void*, const ResourceLocation&, bool);
    ResourceLocation loc(path);
    return reinterpret_cast<Fn>(vtable[kUiCtxVtableGetTexture])(uiCtx, loc, false);
}

void uiDrawImage(void* uiCtx, const ClientTexture& tex, UiVec2 pos, UiVec2 size) {
    void** vtable = *reinterpret_cast<void***>(uiCtx);
    if (!isSafePtr(vtable) || !gUiDraw || vtable[kUiCtxVtableDrawImage] != gUiDraw) return;
    using Fn = void (*)(void*, const ClientTexture&, const UiVec2&, const UiVec2&, const UiVec2&, const UiVec2&, bool);
    static constexpr UiVec2 kUv{0.0f, 0.0f};
    static constexpr UiVec2 kUvSize{1.0f, 1.0f};
    reinterpret_cast<Fn>(vtable[kUiCtxVtableDrawImage])(uiCtx, tex, pos, size, kUv, kUvSize, false);
}

void uiFlushImages(void* uiCtx, float alpha) {
    void** vtable = *reinterpret_cast<void***>(uiCtx);
    if (!isSafePtr(vtable) || !gUiFlush || vtable[kUiCtxVtableFlushImages] != gUiFlush) return;
    using Fn = void (*)(void*, const UiColor&, float, const HashedString&);
    static const HashedString kMaterial("ui_flush");
    static constexpr UiColor kWhite{1.0f, 1.0f, 1.0f, 1.0f};
    reinterpret_cast<Fn>(vtable[kUiCtxVtableFlushImages])(uiCtx, kWhite, alpha, kMaterial);
}

void flushQueuedIcons(void* uiCtx, size_t startIdx) {
    if (startIdx >= tQueuedIcons.size() || !isSafePtr(uiCtx)) {
        if (startIdx < tQueuedIcons.size()) tQueuedIcons.resize(startIdx);
        return;
    }

    float batchAlpha = tQueuedIcons[startIdx].alpha;
    bool batchDirty = false;
    for (size_t i = startIdx; i < tQueuedIcons.size(); ++i) {
        const auto& icon = tQueuedIcons[i];
        if (batchDirty && std::fabs(icon.alpha - batchAlpha) > 0.02f) {
            uiFlushImages(uiCtx, batchAlpha);
            batchAlpha = icon.alpha;
            batchDirty = false;
        }
        uiDrawImage(uiCtx, icon.tex.getClientTexture(), UiVec2{icon.x, icon.y}, UiVec2{icon.size, icon.size});
        batchDirty = true;
    }
    if (batchDirty) {
        uiFlushImages(uiCtx, batchAlpha);
    }

    tQueuedIcons.resize(startIdx);
}

uint64_t detourRenderGuiItemNew(
    void* self,
    void* baseActorRenderCtx,
    void* itemStackBase,
    unsigned int mode,
    unsigned char isFoil,
    uint64_t extra,
    float x,
    float y,
    float alpha,
    float scale,
    float maxFrame
) {
    gIconCalls.fetch_add(1, std::memory_order_relaxed);
    if (tActiveUiCtx && gCustomIconsEnabled.load(std::memory_order_relaxed) &&
        gIconResolveCb && tQueuedIcons.size() < kMaxQueuedIconsPerFrame &&
        std::isfinite(x) && std::isfinite(y) && std::isfinite(scale) &&
        scale > 0.05f && scale < 32.0f) {
        CarrierNbt item;

        if (extractCarrierNbt(itemStackBase, item, true) &&
            (item.kind == CarrierKind::None ||
             (isLegacyCarrierRawName(item.rawName) &&
              (item.kind == CarrierKind::Gun || item.kind == CarrierKind::Ammo || item.kind == CarrierKind::Attachment)))) {
            gIconTaczSeen.fetch_add(1, std::memory_order_relaxed);
            const std::string texPath = item.kind == CarrierKind::None
                ? "textures/items/tacz_statue"
                : gIconResolveCb(item);
            if (!texPath.empty()) {
                if (isFoil != 0) {
                    return 0;
                }
                TexturePtr tex = uiGetTexture(tActiveUiCtx, texPath);
                if (tex.clientTexture) {
                    gIconReplaced.fetch_add(1, std::memory_order_relaxed);
                    if (!gLoggedFirstIcon.exchange(true, std::memory_order_relaxed)) {
                        __android_log_print(
                            ANDROID_LOG_INFO, kTag,
                            "Custom slot icon active: raw='%s' gunId='%s' -> '%s' @(%.1f,%.1f) scale=%.2f",
                            item.rawName.c_str(), item.gunId.c_str(), texPath.c_str(), x, y, scale
                        );
                    }
                    tQueuedIcons.push_back(QueuedIcon{
                        std::move(tex),
                        x,
                        y,
                        16.0f * scale,
                        std::clamp(alpha, 0.0f, 1.0f),
                    });
                    return 0;
                }
            }
        }
    }

    return gOrigRenderGuiItemNew
        ? gOrigRenderGuiItemNew(self, baseActorRenderCtx, itemStackBase, mode, isFoil, extra, x, y, alpha, scale, maxFrame)
        : 0;
}

bool readLiveHeldCarrier(void* uiRenderContext, CarrierNbt& out, bool& outInMenu, void*& outPlayer) {
    out = CarrierNbt{};
    outInMenu = false;
    outPlayer = nullptr;
    if (!gHeldBridgeReady || !gGetLocalPlayer || !isSafePtr(uiRenderContext)) return false;

    void* client = nullptr;
    std::memcpy(&client, reinterpret_cast<const std::byte*>(uiRenderContext) + kUiCtxClientOffset, sizeof(client));
    if (!isSafePtr(client)) return false;

    outInMenu = gIsShowingMenu && gIsShowingMenu(client);

    void* player = gGetLocalPlayer(client);
    if (!isSafePtr(player)) return false;
    outPlayer = player;

    const void* carried = gGetCarriedItem(player);
    if (isSafePtr(carried)) {
        if (extractCarrierNbt(carried, out)) {
            const void* supplies = nullptr;
            std::memcpy(&supplies, static_cast<const std::byte*>(player) + kPlayerSuppliesOffset, sizeof(supplies));
            if (isSafePtr(supplies)) {
                int slot = -1;
                std::memcpy(&slot, static_cast<const std::byte*>(supplies) + kSuppliesSelectedSlotOffset, sizeof(slot));
                if (slot >= 0 && slot < 9) out.inventorySlot = slot;
            }
            if (!gLoggedFirstHeld.exchange(true, std::memory_order_relaxed)) {
                __android_log_print(
                    ANDROID_LOG_INFO, kTag,
                    "Detected held TaCZ carrier: raw='%s' gunId='%s' ammo=%d(%d) mode='%s' barrel=%d",
                    out.rawName.c_str(),
                    out.gunId.c_str(),
                    out.ammoCount,
                    out.hasAmmoCount ? 1 : 0,
                    out.fireMode.c_str(),
                    out.bulletInBarrel ? 1 : 0
                );
            }
        }
    }
    return true;
}

std::string normalizeResId(std::string_view raw) {
    if (raw.empty()) return {};
    if (raw.find(':') == std::string_view::npos) {
        return "tacz:" + std::string(raw);
    }
    return std::string(raw);
}

void readPlayerKinematics(void* player, PlayerKinematics& out) {
    out = PlayerKinematics{};
    if (!isSafePtr(player)) return;
    const auto* pbytes = reinterpret_cast<const std::byte*>(player);

    const void* svPtr = nullptr;
    const void* aabbPtr = nullptr;
    const void* rotPtr = nullptr;
    std::memcpy(&svPtr, pbytes + kActorStateVectorOffset, sizeof(svPtr));
    std::memcpy(&aabbPtr, pbytes + kActorAabbShapeOffset, sizeof(aabbPtr));
    std::memcpy(&rotPtr, pbytes + kActorRotationOffset, sizeof(rotPtr));
    if (!isSafePtr(svPtr) || !isSafePtr(rotPtr)) return;

    float pos[3]{};
    float posPrev[3]{};
    float vel[3]{};
    std::memcpy(pos, reinterpret_cast<const std::byte*>(svPtr) + 0x00, sizeof(pos));
    std::memcpy(posPrev, reinterpret_cast<const std::byte*>(svPtr) + 0x0C, sizeof(posPrev));
    std::memcpy(vel, reinterpret_cast<const std::byte*>(svPtr) + 0x18, sizeof(vel));
    float rot[2]{};
    std::memcpy(rot, reinterpret_cast<const std::byte*>(rotPtr) + 0x00, sizeof(rot));

    if (!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2]) ||
        !std::isfinite(rot[0]) || !std::isfinite(rot[1])) {
        return;
    }

    out.valid = true;
    out.posX = pos[0];
    out.posY = pos[1];
    out.posZ = pos[2];
    if (std::isfinite(posPrev[0]) && std::isfinite(posPrev[1]) && std::isfinite(posPrev[2])) {
        out.hasPosPrev = true;
        out.prevPosX = posPrev[0];
        out.prevPosY = posPrev[1];
        out.prevPosZ = posPrev[2];
    }
    if (std::isfinite(vel[0]) && std::isfinite(vel[1]) && std::isfinite(vel[2])) {
        out.velX = vel[0];
        out.velY = vel[1];
        out.velZ = vel[2];
    }
    out.pitchDeg = rot[0];
    out.yawDeg = rot[1];

    float feetY = pos[1];
    if (isSafePtr(aabbPtr)) {
        float box[6]{};
        std::memcpy(box, aabbPtr, sizeof(box));
        if (std::isfinite(box[1]) && std::isfinite(box[4])) {
            const float h = box[4] - box[1];
            if (h > 0.1f && h < 4.0f) {
                out.aabbHeight = h;
                feetY = box[1];
            }
        }
    }

    if (gGetPlayerGameType) {
        const int gt = gGetPlayerGameType(player);
        if (gt >= 0 && gt <= 10) {
            out.gameType = gt;
        }
    }

    gLocalPosX.store(out.posX, std::memory_order_relaxed);
    gLocalPosY.store(feetY, std::memory_order_relaxed);
    gLocalPosZ.store(out.posZ, std::memory_order_relaxed);
    gLocalPitchDeg.store(out.pitchDeg, std::memory_order_relaxed);
    gLocalPosValid.store(true, std::memory_order_relaxed);
}

void readInventoryAmmo(void* player, const std::string& targetAmmoId, InventoryAmmoState& out) {
    out = InventoryAmmoState{};

    out.itemCounts.reserve(48);
    out.ownedAttachments.reserve(16);
    if (!isSafePtr(player) || !gGetRawNameId) return;
    const std::string want = targetAmmoId.empty() ? std::string{} : normalizeResId(targetAmmoId);
    out.queriedAmmoId = want;

    const auto* pbytes = reinterpret_cast<const std::byte*>(player);
    const void* supplies = nullptr;
    std::memcpy(&supplies, pbytes + kPlayerSuppliesOffset, sizeof(supplies));
    if (!isSafePtr(supplies)) return;

    const void* inv = nullptr;
    std::memcpy(&inv, reinterpret_cast<const std::byte*>(supplies) + kSuppliesInventoryOffset, sizeof(inv));
    if (!isSafePtr(inv)) return;

    void** invVt = *reinterpret_cast<void***>(const_cast<void*>(inv));
    if (!isSafePtr(invVt) || !gInvSize || !gInvItem ||
        invVt[kInventoryVtableGetSize] != gInvSize || invVt[kInventoryVtableGetItem] != gInvItem) {
        return;
    }

    const int rawSize = reinterpret_cast<InvGetSizeFn>(invVt[kInventoryVtableGetSize])(inv);
    if (rawSize <= 0 || rawSize > 128) return;
    const int slots = std::min(rawSize, 36);
    auto getItem = reinterpret_cast<InvGetItemFn>(invVt[kInventoryVtableGetItem]);

    out.valid = true;
    int64_t total = 0;
    bool hasBox = false;
    for (int s = 0; s < slots; ++s) {
        const void* stack = getItem(inv, s);
        if (!isSafePtr(stack)) continue;

        const auto* sb = reinterpret_cast<const std::byte*>(stack);
        const void* itemCounter = nullptr;
        std::memcpy(&itemCounter, sb + kItemStackItemCounterOffset, sizeof(itemCounter));
        if (!isSafePtr(itemCounter)) continue;
        const void* itemPtr = nullptr;
        std::memcpy(&itemPtr, itemCounter, sizeof(itemPtr));
        if (!isSafePtr(itemPtr)) continue;

        const uint8_t count = static_cast<uint8_t>(sb[kItemStackCountOffset]);
        const uint8_t valid = static_cast<uint8_t>(sb[kItemStackValidOffset]);
        if (count == 0 || valid == 0) continue;

        const std::string raw = gGetRawNameId(stack);
        if (!raw.empty()) {
            std::string normRaw = raw;
            if (normRaw.find(':') == std::string::npos) {
                normRaw = "minecraft:" + normRaw;
            }
            for (char& ch : normRaw) {
                if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
            }
            out.itemCounts[normRaw] += static_cast<int>(count);
        }
        std::string impliedId;
        const CarrierKind kind = classifyCarrierName(raw, &impliedId);

        if (kind == CarrierKind::CreativeAmmo) {
            if (raw == "tacz:creative_ammo_all" || raw == "creative_ammo_all") {
                out.creativeBox = true;
            } else if (!want.empty()) {
                const void* data = nullptr;
                std::memcpy(&data, sb + kItemStackUserDataOffset, sizeof(data));
                std::string caliber;
                if (readNbtString(taczItemProperties(data), "tacz:caliber", caliber)) {
                    const auto colon = want.find(':');
                    if (caliber == want.substr(0, colon + 1) + "ammo_" + want.substr(colon + 1)) out.creativeBox = true;
                }
            }
            continue;
        }

        if (kind == CarrierKind::Attachment) {
            if (!impliedId.empty()) {
                out.ownedAttachments[normalizeResId(impliedId)] += static_cast<int>(count);
            } else {
                const void* ud = nullptr;
                std::memcpy(&ud, sb + kItemStackUserDataOffset, sizeof(ud));
                std::string aid;
                if (isSafePtr(ud) && readNbtString(ud, "AttachmentId", aid) && !aid.empty()) {
                    out.ownedAttachments[normalizeResId(aid)] += static_cast<int>(count);
                }
            }
            continue;
        }

        if (kind == CarrierKind::AmmoBox) hasBox = true;
        if (want.empty() || (kind != CarrierKind::Ammo && kind != CarrierKind::AmmoBox)) continue;

        if (kind == CarrierKind::Ammo && !impliedId.empty()) {

            if (normalizeResId(impliedId) == want) {
                total += static_cast<int64_t>(count);
                out.slots.push_back(AmmoSlotEntry{s, static_cast<int>(count)});
            }
            continue;
        }

        const void* userData = nullptr;
        std::memcpy(&userData, sb + kItemStackUserDataOffset, sizeof(userData));
        if (!isSafePtr(userData)) continue;

        if (kind == CarrierKind::Ammo) {
            std::string aid;
            if (readNbtString(userData, "AmmoId", aid) && normalizeResId(aid) == want) {
                total += static_cast<int64_t>(count);
                out.slots.push_back(AmmoSlotEntry{s, static_cast<int>(count)});
            }
        } else if (kind == CarrierKind::AmmoBox) {
            bool allTypeCreative = false;
            bool creative = false;
            readNbtBool(userData, "AllTypeCreative", allTypeCreative);
            readNbtBool(userData, "Creative", creative);
            if (allTypeCreative) {
                out.creativeBox = true;
                continue;
            }
            std::string aid;
            if (readNbtString(userData, "AmmoId", aid) && normalizeResId(aid) == want) {
                if (creative) {
                    out.creativeBox = true;
                } else {
                    int boxCount = 0;
                    if (readNbtInt(userData, "AmmoCount", boxCount) && boxCount > 0) {
                        total += static_cast<int64_t>(boxCount);
                    }
                }
            }
        }
    }
    if (hasBox && !want.empty()) {
        std::lock_guard lock(gInvQueryMutex);
        if (want == gBoxAmmoId) total += gBoxAmmoCount;
    }
    out.totalCount = static_cast<int>(std::clamp<int64_t>(total, 0, 999999));
}

const void* gAuthInputVtable = nullptr;
constexpr size_t kAuthInputFlagsOffset = 0x88;
constexpr uint64_t kSprintDown = uint64_t{1} << 4;
constexpr uint64_t kSprinting = uint64_t{1} << 20;
constexpr uint64_t kStartSprinting = uint64_t{1} << 25;
constexpr uint64_t kStopSprinting = uint64_t{1} << 26;

void suppressPacketSprint(void* packet) {
    const auto* bytes = static_cast<const std::byte*>(packet);
    const void* table = nullptr;
    std::memcpy(&table, bytes, sizeof(table));
    if (table != gAuthInputVtable) return;
    uint64_t flags = 0;
    std::memcpy(&flags, bytes + kAuthInputFlagsOffset, sizeof(flags));
    if ((flags & (kSprintDown | kSprinting | kStartSprinting)) == 0) return;
    if (flags & kSprinting) flags |= kStopSprinting;
    flags &= ~(kSprintDown | kSprinting | kStartSprinting);
    std::memcpy(static_cast<std::byte*>(packet) + kAuthInputFlagsOffset, &flags, sizeof(flags));
}

using SendToServerDetourFn = void (*)(void* self, void* packet);
SendToServerDetourFn gOrigSendToServerDetour = nullptr;
void* gSendToServerHookTarget = nullptr;

void detourSendToServer(void* self, void* packet) {
    if (gOrigSendToServerDetour) {
        if (gArmed.load(std::memory_order_relaxed) &&
            isSafePtr(self) && isSafePtr(packet)) {
            if (gAuthInputVtable) suppressPacketSprint(packet);
        }
        gOrigSendToServerDetour(self, packet);
    }
}

void detourScreenViewRender(void* self, void* renderContext) {
    void* prevCtx = tActiveUiCtx;
    const bool outerPass = (tRenderDepth == 0);
    ++tRenderDepth;
    if (tQueuedIcons.capacity() < 32) tQueuedIcons.reserve(32);
    const size_t batchStart = tQueuedIcons.size();
    tActiveUiCtx = renderContext;

    if (gOrigScreenViewRender) {
        gOrigScreenViewRender(self, renderContext);
    }

    flushQueuedIcons(renderContext, batchStart);
    tActiveUiCtx = prevCtx;
    --tRenderDepth;

    if (outerPass && gFrameCb) {

        std::unique_lock dispatchLock(gFrameDispatchMutex, std::try_to_lock);
        if (!dispatchLock.owns_lock()) return;
        CarrierNbt held;
        bool inMenu = false;
        void* player = nullptr;
        const bool heldValid = readLiveHeldCarrier(renderContext, held, inMenu, player);
        if (scriptBridge::hasWorldScript()) {
            scriptBridge::setLocalPlayer(player, readActorUniqueId(player));
        }
        PlayerKinematics kin;
        InventoryAmmoState invAmmo;
        if (heldValid && isSafePtr(player)) {
            gLastLocalPlayerPtr.store(player, std::memory_order_release);
            readPlayerKinematics(player, kin);
            std::string queryAmmo;
            {
                std::lock_guard qlock(gInvQueryMutex);
                queryAmmo = gInvAmmoQuery;
            }

            static uint32_t sInvScanDiv = 0;
            static std::string sLastAmmoQuery;
            const bool queryChanged = (queryAmmo != sLastAmmoQuery);
            sLastAmmoQuery = queryAmmo;
            const bool heldGun = (held.kind == CarrierKind::Gun) || !queryAmmo.empty();
            const bool scanDue = heldGun ? ((++sInvScanDiv % 3u) == 0u) : ((++sInvScanDiv % 10u) == 0u);
            if (queryChanged || (!inMenu && scanDue)) {
                readInventoryAmmo(player, queryAmmo, invAmmo);
            }
        } else {
            gLastLocalPlayerPtr.store(nullptr, std::memory_order_release);
            gDropVisuals.untilMs.store(0, std::memory_order_release);
            gLocalPosValid.store(false, std::memory_order_relaxed);
            gCrawlOverrideActive.store(false, std::memory_order_relaxed);
        }
        gFrameCb(held, heldValid, inMenu, kin, invAmmo);
        if (heldValid && !inMenu) {
            flushPendingRecoil(player);
        } else {

            std::lock_guard rlock(gRecoilMutex);
            gPendingRecoilPitch = 0.0f;
            gPendingRecoilYaw = 0.0f;
            gPendingLookPitch = gPendingLookYaw = 0.0f;
        }
    }
}

}

AnchorReport EngineAnchors::probe() {
    mReport = AnchorReport{};
    PhdrMatch match{};
    dl_iterate_phdr(phdrCallback, &match);

    mReport.engineFound = match.found;
    mReport.buildIdMatched = match.buildIdOk;
    mReport.engineBase = match.base;
    mReport.totalPrologues = static_cast<int>(sizeof(kDiagnosticAnchors) / sizeof(kDiagnosticAnchors[0]));

    if (!match.found) {
        __android_log_print(ANDROID_LOG_WARN, kTag, "libminecraftpe.so not loaded yet during probe");
        return mReport;
    }

    __android_log_print(
        ANDROID_LOG_INFO,
        kTag,
        "libminecraftpe.so base=0x%lx textEnd=0x%lx buildId1.26.71.01=%s",
        static_cast<unsigned long>(match.base),
        static_cast<unsigned long>(match.textEnd),
        match.buildIdOk ? "MATCH" : "MISMATCH"
    );

    if (!match.buildIdOk) {
        __android_log_print(
            ANDROID_LOG_WARN,
            kTag,
            "Skipping RVA prologue checks: binary BuildID differs from 1.26.71.01_RC0"
        );
        return mReport;
    }

    for (const auto& spec : kDiagnosticAnchors) {
        const bool ok = matchesAnchor(match, spec);
        if (ok) mReport.verifiedPrologues++;
        __android_log_print(
            ok ? ANDROID_LOG_INFO : ANDROID_LOG_WARN,
            kTag,
            "Anchor %-42s @ +0x%lx : %s",
            spec.name,
            static_cast<unsigned long>(spec.rva),
            ok ? "OK" : "GUARD_MISMATCH"
        );
    }
    return mReport;
}

void EngineAnchors::setCustomIconsEnabled(bool enabled) {
    gCustomIconsEnabled.store(enabled, std::memory_order_relaxed);
}

void EngineAnchors::setTurnSensitivityScale(float scale) {
    if (std::isfinite(scale)) {
        gTurnSensScale.store(std::clamp(scale, 0.1f, 2.0f), std::memory_order_relaxed);
    }
}

void EngineAnchors::setCrawlState(bool overrideActive, bool gunHeld, bool crawling) {
    gCrawlOverrideActive.store(overrideActive, std::memory_order_relaxed);
    gGunHeldForPitch.store(gunHeld, std::memory_order_relaxed);
    gCrawlingForPitch.store(crawling, std::memory_order_relaxed);
}

void EngineAnchors::setInventoryAmmoQuery(std::string ammoId) {
    std::lock_guard lock(gInvQueryMutex);
    if (ammoId.empty()) gBoxAmmoCount = 0;
    gInvAmmoQuery = std::move(ammoId);
}

void EngineAnchors::clearPendingLook() {
    std::lock_guard lock(gRecoilMutex);
    gPendingLookPitch=gPendingLookYaw=0.0f;
    gPendingRecoilPitch=gPendingRecoilYaw=0.0f;
}

void EngineAnchors::addPendingLook(float pitchDeg, float yawDeg) {
    if (!std::isfinite(pitchDeg) || !std::isfinite(yawDeg)) return;
    std::lock_guard lock(gRecoilMutex);
    gPendingLookPitch = std::clamp(gPendingLookPitch + pitchDeg, -45.0f, 45.0f);
    gPendingLookYaw = std::clamp(gPendingLookYaw + yawDeg, -45.0f, 45.0f);
}

void EngineAnchors::addPendingRecoil(float pitchDeg, float yawDeg) {
    if (!std::isfinite(pitchDeg) || !std::isfinite(yawDeg)) return;
    std::lock_guard lock(gRecoilMutex);
    gPendingRecoilPitch = std::clamp(gPendingRecoilPitch + pitchDeg, -25.0f, 25.0f);
    gPendingRecoilYaw = std::clamp(gPendingRecoilYaw + yawDeg, -25.0f, 25.0f);
}

EngineAnchors::IconStats EngineAnchors::iconStats() const {
    return IconStats{
        gIconCalls.load(std::memory_order_relaxed),
        gIconTaczSeen.load(std::memory_order_relaxed),
        gIconReplaced.load(std::memory_order_relaxed),
    };
}

EngineAnchors::NetStats EngineAnchors::netStats() const {
    return NetStats{
        gRecoilApplied.load(std::memory_order_relaxed),
        gCameraInjected.load(std::memory_order_relaxed),
    };
}

void EngineAnchors::registerKnownItemIds(
    const std::vector<std::string>& gunResourceIds,
    const std::vector<std::string>& ammoResourceIds,
    const std::vector<std::string>& attResourceIds
) {
    std::lock_guard lock(gKnownItemsMutex);
    gKnownGunItems.clear();
    gKnownAmmoItems.clear();
    gKnownAttItems.clear();
    for (const auto& full : gunResourceIds) {
        const std::string canon = normalizeResId(full);
        if (canon.empty()) continue;
        const auto colon = canon.find(':');
        const std::string path = (colon != std::string::npos) ? canon.substr(colon + 1) : canon;
        gKnownGunItems[canon] = canon;
        gKnownGunItems[path] = canon;
    }
    for (const auto& full : ammoResourceIds) {
        const std::string canon = normalizeResId(full);
        if (canon.empty()) continue;
        const auto colon = canon.find(':');
        const std::string ns = (colon != std::string::npos) ? canon.substr(0, colon) : "tacz";
        const std::string path = (colon != std::string::npos) ? canon.substr(colon + 1) : canon;
        const std::string itemPath = "ammo_" + path;
        const std::string itemFull = ns + ":" + itemPath;
        gKnownAmmoItems[itemFull] = canon;
        gKnownAmmoItems[itemPath] = canon;
    }
    for (const auto& full : attResourceIds) {
        const std::string canon = normalizeResId(full);
        if (canon.empty()) continue;
        const auto colon = canon.find(':');
        const std::string ns = (colon != std::string::npos) ? canon.substr(0, colon) : "tacz";
        const std::string path = (colon != std::string::npos) ? canon.substr(colon + 1) : canon;
        const std::string itemPath = "att_" + path;
        const std::string itemFull = ns + ":" + itemPath;
        gKnownAttItems[itemFull] = canon;
        gKnownAttItems[itemPath] = canon;
    }
    __android_log_print(
        ANDROID_LOG_INFO, kTag,
        "Registered custom item lookup: %zu guns, %zu ammos, %zu attachments",
        gunResourceIds.size(), ammoResourceIds.size(), attResourceIds.size()
    );
}

bool EngineAnchors::installHooks(
    FrameCallback onFrame,
    IconResolveCallback resolveIcon,
    FovCallback onFov,
    CameraBoneCallback onCameraBone,
    ThirdPersonPoseCallback onThirdPersonPose,
    PlayerSkinCallback onPlayerSkin,
    ThirdPersonItemCallback onThirdPersonItem
) {
    std::lock_guard lock(gHookMutex);
    gFrameCb = std::move(onFrame);
    gIconResolveCb = std::move(resolveIcon);
    gFovCb = std::move(onFov);
    gCameraBoneCb = std::move(onCameraBone);
    gThirdPersonPoseCb = std::move(onThirdPersonPose);
    gPlayerSkinCb = std::move(onPlayerSkin);
    gThirdPersonItemCb = std::move(onThirdPersonItem);

    PhdrMatch match{};
    dl_iterate_phdr(phdrCallback, &match);
    if (!match.found || !match.buildIdOk) {
        __android_log_print(ANDROID_LOG_WARN, kTag, "Hooks skipped: BuildID != 1.26.71.01_RC0");
        return false;
    }

    const bool rawNameOk = matchesAnchor(match, kItemStackBaseGetRawNameId);
    const bool localPlayerOk = matchesAnchor(match, kClientInstanceGetLocalPlayer);
    const bool carriedOk = matchesAnchor(match, kLocalPlayerGetCarriedItem);

    gGetRawNameId = rawNameOk
        ? reinterpret_cast<GetRawNameIdFn>(match.base + kItemStackBaseGetRawNameId.rva)
        : nullptr;
    gGetLocalPlayer = localPlayerOk
        ? reinterpret_cast<GetLocalPlayerFn>(match.base + kClientInstanceGetLocalPlayer.rva)
        : nullptr;
    gGetCarriedItem = carriedOk
        ? reinterpret_cast<GetCarriedItemFn>(match.base + kLocalPlayerGetCarriedItem.rva)
        : nullptr;
    gIsShowingMenu = matchesAnchor(match, kClientIsShowingMenu)
        ? reinterpret_cast<IsShowingMenuFn>(match.base + kClientIsShowingMenu.rva)
        : nullptr;
    gHeldBridgeReady = gGetRawNameId && gGetLocalPlayer && gGetCarriedItem && gIsShowingMenu;
    const auto address = [&match](const AnchorSpec& spec) -> const void* {
        return matchesAnchor(match, spec) ? reinterpret_cast<const void*>(match.base + spec.rva) : nullptr;
    };
    if (!gHudCursorTarget && gHeldBridgeReady) {
        if (auto* target = const_cast<void*>(address(kHudCursorRender))) {
            void* original = nullptr;
            if (pl::memory::hook(target, reinterpret_cast<void*>(&detourRenderHudCursor), &original,
                                 pl::memory::HookPriority::Normal) == 0 && original) {
                gHudCursorTarget = target;
                gOrigRenderHudCursor = reinterpret_cast<RenderHudCursorFn>(original);
            }
        }
    }
    gUiDraw = address(kUiDrawImage);
    gUiFlush = address(kUiFlushImages);
    gUiTexture = address(kUiGetTexture);
    gInvItem = address(kInventoryGetItem);
    gInvSize = address(kInventoryGetSize);
    mReport.heldItemBridgeReady = gHeldBridgeReady;

    const bool sendSrvOk = matchesAnchor(match, kLoopbackPacketSenderSendToServer);
    mReport.scriptBridgeHooked = scriptBridge::install(match.base,
        const_cast<void*>(address(kQuickJsEval)), receiveScriptSignal);

    if (const auto* ctor = address(kPlayerAuthInputPacketCtor); ctor && match.buildIdOk) {
        gAuthInputVtable = reinterpret_cast<const void*>(match.base + kPlayerAuthInputVtableRva);
    }
    if (sendSrvOk && gAuthInputVtable && !gOrigSendToServerDetour) {
        void* hookOrig = nullptr;
        void* target = reinterpret_cast<void*>(
            match.base + kLoopbackPacketSenderSendToServer.rva);
        const int rc = pl::memory::hook(
            target, reinterpret_cast<void*>(&detourSendToServer), &hookOrig,
            pl::memory::HookPriority::Normal);
        if (rc == 0 && hookOrig) {
            gOrigSendToServerDetour = reinterpret_cast<SendToServerDetourFn>(hookOrig);
            gSendToServerHookTarget = target;

            __android_log_print(ANDROID_LOG_INFO, "TACZ",
                "Sprint-strip detour hooked");
        } else {
            __android_log_print(ANDROID_LOG_WARN, "TACZ",
                "Sprint-strip hook failed rc=%d (walk-cap will be inert)", rc);
        }
    }
    __android_log_print(ANDROID_LOG_INFO, kTag, "Bridges: held=%d script=%d",
        gHeldBridgeReady, mReport.scriptBridgeHooked);

    if (!gScreenViewTarget && matchesAnchor(match, kScreenViewRender)) {
        void* target = reinterpret_cast<void*>(match.base + kScreenViewRender.rva);
        void* orig = nullptr;
        const int rc = pl::memory::hook(
            target,
            reinterpret_cast<void*>(&detourScreenViewRender),
            &orig,
            pl::memory::HookPriority::Normal
        );
        if (rc == 0 && orig) {
            gScreenViewTarget = target;
            gOrigScreenViewRender = reinterpret_cast<ScreenViewRenderFn>(orig);
            mReport.screenViewRenderHooked = true;
            __android_log_print(ANDROID_LOG_INFO, kTag, "Hooked ScreenView::render @ %p", target);
        } else {
            __android_log_print(ANDROID_LOG_ERROR, kTag, "hook(ScreenView::render) failed rc=%d", rc);
        }
    }

    if (mReport.screenViewRenderHooked && gGetRawNameId && gUiDraw && gUiFlush && gUiTexture &&
        !gItemRendererTarget &&
        matchesAnchor(match, kItemRendererRenderGuiItemNew)) {
        void* target = reinterpret_cast<void*>(match.base + kItemRendererRenderGuiItemNew.rva);
        void* orig = nullptr;
        const int rc = pl::memory::hook(
            target,
            reinterpret_cast<void*>(&detourRenderGuiItemNew),
            &orig,
            pl::memory::HookPriority::Normal
        );
        if (rc == 0 && orig) {
            gItemRendererTarget = target;
            gOrigRenderGuiItemNew = reinterpret_cast<ItemRendererRenderGuiItemNewFn>(orig);
            mReport.itemRendererHooked = true;
            __android_log_print(ANDROID_LOG_INFO, kTag, "Hooked ItemRenderer::renderGuiItemNew @ %p", target);
        } else {
            __android_log_print(ANDROID_LOG_ERROR, kTag, "hook(ItemRenderer::renderGuiItemNew) failed rc=%d", rc);
        }
    }

    if (!gGetFovTarget) {
        if (matchesAnchor(match, kLevelRendererPlayerGetFov)) {
            void* target = reinterpret_cast<void*>(match.base + kLevelRendererPlayerGetFov.rva);
            void* orig = nullptr;
            const int rc = pl::memory::hook(
                target,
                reinterpret_cast<void*>(&detourGetFov),
                &orig,
                pl::memory::HookPriority::Normal
            );
            if (rc == 0 && orig) {
                gGetFovTarget = target;
                gOrigGetFov = reinterpret_cast<GetFovFn>(orig);
                mReport.fovHooked = true;
                __android_log_print(ANDROID_LOG_INFO, kTag, "Hooked LevelRendererPlayer::getFov @ %p", target);
            } else {
                __android_log_print(ANDROID_LOG_WARN, kTag, "hook(getFov) failed rc=%d", rc);
            }
        } else {
            __android_log_print(ANDROID_LOG_WARN, kTag, "getFov body signature mismatch @ +0x18");
        }
    }

    if (!gApplyTurnDeltaTarget && matchesAnchor(match, kLocalPlayerApplyTurnDelta)) {
        void* target = reinterpret_cast<void*>(match.base + kLocalPlayerApplyTurnDelta.rva);
        void* orig = nullptr;
        const int rc = pl::memory::hook(
            target,
            reinterpret_cast<void*>(&detourApplyTurnDelta),
            &orig,
            pl::memory::HookPriority::Normal
        );
        if (rc == 0 && orig) {
            gApplyTurnDeltaTarget = target;
            gOrigApplyTurnDelta = reinterpret_cast<ApplyTurnDeltaFn>(orig);
            mReport.turnDeltaHooked = true;
            __android_log_print(ANDROID_LOG_INFO, kTag, "Hooked LocalPlayer::applyTurnDelta @ %p", target);
        }
    }

    if (!gTickPlayerBboxTarget &&
        matchesAnchor(match, kTickPlayerBbox)) {
        {
            void* target = reinterpret_cast<void*>(match.base + kTickPlayerBbox.rva);
            void* orig = nullptr;
            const int rc = pl::memory::hook(
                target,
                reinterpret_cast<void*>(&detourTickPlayerBbox),
                &orig,
                pl::memory::HookPriority::Normal
            );
            if (rc == 0 && orig) {
                gTickPlayerBboxTarget = target;
                gOrigTickPlayerBbox = reinterpret_cast<TickPlayerBboxFn>(orig);
                mReport.crawlBboxHooked = true;
                __android_log_print(ANDROID_LOG_INFO, kTag, "Hooked PlayerBoundingBoxStateUpdateSystem @ %p", target);
            } else {
                __android_log_print(ANDROID_LOG_WARN, kTag, "hook(PlayerBoundingBoxStateUpdateSystem) failed rc=%d", rc);
            }
        }
    }

    if (matchesAnchor(match, kPlayerGetGameType)) {
        {
            gGetPlayerGameType = reinterpret_cast<GetPlayerGameTypeFn>(match.base + kPlayerGetGameType.rva);
            mReport.gameTypeReady = true;
        }
    }

    const bool camEntOk = matchesAnchor(match, kClientInstanceGetCameraEntity) &&
        matchesCall(match, kLevelRendererPlayerSetupCamera.rva + 0x64, kClientInstanceGetCameraEntity.rva);
    const bool prepOk = matchesAnchor(match, kInGamePlayScreenRenderLevelPrep);
    const bool igRenderOk = matchesAnchor(match, kInGamePlayScreenRender);
    const bool setupCamOk = matchesAnchor(match, kLevelRendererPlayerSetupCamera);
    if (prepOk && !gRenderLevelPrepTarget) {
        void* original = nullptr;
        auto* target = reinterpret_cast<void*>(match.base + kInGamePlayScreenRenderLevelPrep.rva);
        if (pl::memory::hook(target, reinterpret_cast<void*>(&detourRenderLevelPrep), &original,
                             pl::memory::HookPriority::Normal) == 0 && original) {
            gRenderLevelPrepTarget = target;
            gOrigRenderLevelPrep = reinterpret_cast<RenderLevelPrepFn>(original);
        }
    }
    if (camEntOk && gRenderLevelPrepTarget && igRenderOk && setupCamOk && !gSetupCameraTarget) {
        gGetCameraEntity = reinterpret_cast<GetCameraEntityFn>(match.base + kClientInstanceGetCameraEntity.rva);
        void* rTarget = reinterpret_cast<void*>(match.base + kInGamePlayScreenRender.rva);
        void* sTarget = reinterpret_cast<void*>(match.base + kLevelRendererPlayerSetupCamera.rva);
        void* rOrig = nullptr;
        void* sOrig = nullptr;
        const int rcR = pl::memory::hook(rTarget, reinterpret_cast<void*>(&detourInGameRender), &rOrig, pl::memory::HookPriority::Normal);
        const int rcS = pl::memory::hook(sTarget, reinterpret_cast<void*>(&detourSetupCamera), &sOrig, pl::memory::HookPriority::Normal);
        if (rcR == 0 && rOrig) { gInGameRenderTarget = rTarget; gOrigInGameRender = reinterpret_cast<InGameRenderFn>(rOrig); }
        if (rcS == 0 && sOrig) { gSetupCameraTarget = sTarget; gOrigSetupCamera = reinterpret_cast<SetupCameraFn>(sOrig); }
        if (gRenderLevelPrepTarget && gInGameRenderTarget && gSetupCameraTarget) {
            mReport.cameraBonesHooked = true;
            __android_log_print(
                ANDROID_LOG_INFO, kTag,
                "Hooked 3-axis CameraBones: prep=%p render=%p setupCamera=%p",
                gRenderLevelPrepTarget, gInGameRenderTarget, gSetupCameraTarget
            );
        } else {
            __android_log_print(
                ANDROID_LOG_WARN, kTag,
                "Partial CameraBones hook (rcR=%d rcS=%d), using fallback",
                rcR, rcS
            );
            if (gSetupCameraTarget) { pl::memory::unhook(gSetupCameraTarget, reinterpret_cast<void*>(&detourSetupCamera)); gSetupCameraTarget = nullptr; gOrigSetupCamera = nullptr; }
            if (gInGameRenderTarget) { pl::memory::unhook(gInGameRenderTarget, reinterpret_cast<void*>(&detourInGameRender)); gInGameRenderTarget = nullptr; gOrigInGameRender = nullptr; }
            gGetCameraEntity = nullptr;
        }
    } else {
        __android_log_print(
            ANDROID_LOG_WARN, kTag,
            "CameraBones anchors skipped (camEnt=%d prep=%d render=%d setup=%d)",
            camEntOk ? 1 : 0, prepOk ? 1 : 0, igRenderOk ? 1 : 0, setupCamOk ? 1 : 0
        );
    }

    if (!gApplyToPoseTarget && gThirdPersonPoseCb &&
        matchesAnchor(match, kActorApplyToPose)) {
        void* target = reinterpret_cast<void*>(match.base + kActorApplyToPose.rva);
        void* orig = nullptr;
        const int rc = pl::memory::hook(
            target, reinterpret_cast<void*>(&detourApplyToPose), &orig, pl::memory::HookPriority::Normal
        );
        if (rc == 0 && orig) {
            gApplyToPoseTarget = target;
            gOrigApplyToPose = reinterpret_cast<ApplyToPoseFn>(orig);
            mReport.thirdPersonPoseHooked = true;
            __android_log_print(ANDROID_LOG_INFO, kTag, "Hooked ActorSkeletalAnimationPlayer::applyToPose @ %p", target);
        } else {
            __android_log_print(ANDROID_LOG_WARN, kTag, "hook(applyToPose) failed rc=%d", rc);
        }
    }

    if (!gRenderItemTarget && gThirdPersonItemCb &&
        matchesAnchor(match, kItemInHandRenderItem)) {
        void* target = reinterpret_cast<void*>(match.base + kItemInHandRenderItem.rva);
        void* orig = nullptr;
        const int rc = pl::memory::hook(
            target, reinterpret_cast<void*>(&detourRenderItem), &orig, pl::memory::HookPriority::Normal
        );
        if (rc == 0 && orig) {
            gRenderItemTarget = target;
            gOrigRenderItem = reinterpret_cast<ItemInHandRenderItemFn>(orig);
            mReport.renderItemHooked = true;
            __android_log_print(ANDROID_LOG_INFO, kTag, "Hooked ItemInHandRenderer::renderItem @ %p", target);
        } else {
            __android_log_print(ANDROID_LOG_WARN, kTag, "hook(ItemInHandRenderer::renderItem) failed rc=%d", rc);
        }
    } else if (!gRenderItemTarget) {
        __android_log_print(ANDROID_LOG_WARN, kTag,
            "ItemInHandRenderer::renderItem anchor unavailable (third-person native fallback remains active)");
    }

    if (!gUpdateSkinTarget && gPlayerSkinCb &&
        matchesAnchor(match, kClientSkinUpdateSkin)) {
        void* target = reinterpret_cast<void*>(match.base + kClientSkinUpdateSkin.rva);
        void* orig = nullptr;
        const int rc = pl::memory::hook(
            target, reinterpret_cast<void*>(&detourUpdateSkin), &orig, pl::memory::HookPriority::Normal
        );
        if (rc == 0 && orig) {
            gUpdateSkinTarget = target;
            gOrigUpdateSkin = reinterpret_cast<UpdateSkinFn>(orig);
            mReport.skinHooked = true;
            __android_log_print(ANDROID_LOG_INFO, kTag, "Hooked ClientSkinInfoData::updateSkin @ %p", target);
        } else {
            __android_log_print(ANDROID_LOG_WARN, kTag, "hook(updateSkin) failed rc=%d", rc);
        }
    }

    return mReport.screenViewRenderHooked;
}

void* EngineAnchors::gameActivityTouchTarget() const {
    PhdrMatch match{};
    dl_iterate_phdr(phdrCallback, &match);
    if (!match.buildIdOk || !matchesAnchor(match, kGameActivityOnTouchEventNative)) return nullptr;
    return reinterpret_cast<void*>(match.base + kGameActivityOnTouchEventNative.rva);
}

void EngineAnchors::removeHooks() {
    std::lock_guard lock(gHookMutex);
    if (gHudCursorTarget) {
        pl::memory::unhook(gHudCursorTarget, reinterpret_cast<void*>(&detourRenderHudCursor));
        gHudCursorTarget = nullptr;
        gOrigRenderHudCursor = nullptr;
    }
    if (gRenderItemTarget) {
        pl::memory::unhook(gRenderItemTarget, reinterpret_cast<void*>(&detourRenderItem));
        gRenderItemTarget = nullptr;
        gOrigRenderItem = nullptr;
    }
    gAuthInputVtable = nullptr;
    setWalkCapActive(false);
    mReport.renderItemHooked = false;
    gLoggedThirdPersonItem.store(false, std::memory_order_relaxed);
    if (gUpdateSkinTarget) {
        pl::memory::unhook(gUpdateSkinTarget, reinterpret_cast<void*>(&detourUpdateSkin));
        gUpdateSkinTarget = nullptr;
        gOrigUpdateSkin = nullptr;
    }
    if (gApplyToPoseTarget) {
        pl::memory::unhook(gApplyToPoseTarget, reinterpret_cast<void*>(&detourApplyToPose));
        gApplyToPoseTarget = nullptr;
        gOrigApplyToPose = nullptr;
    }
    if (gSetupCameraTarget) {
        pl::memory::unhook(gSetupCameraTarget, reinterpret_cast<void*>(&detourSetupCamera));
        gSetupCameraTarget = nullptr;
        gOrigSetupCamera = nullptr;
    }
    if (gInGameRenderTarget) {
        pl::memory::unhook(gInGameRenderTarget, reinterpret_cast<void*>(&detourInGameRender));
        gInGameRenderTarget = nullptr;
        gOrigInGameRender = nullptr;
    }
    if (gRenderLevelPrepTarget) {
        pl::memory::unhook(gRenderLevelPrepTarget, reinterpret_cast<void*>(&detourRenderLevelPrep));
        gRenderLevelPrepTarget = nullptr;
        gOrigRenderLevelPrep = nullptr;
    }
    if (gTickPlayerBboxTarget) {
        pl::memory::unhook(gTickPlayerBboxTarget, reinterpret_cast<void*>(&detourTickPlayerBbox));
        gTickPlayerBboxTarget = nullptr;
        gOrigTickPlayerBbox = nullptr;
    }
    if (gApplyTurnDeltaTarget) {
        pl::memory::unhook(gApplyTurnDeltaTarget, reinterpret_cast<void*>(&detourApplyTurnDelta));
        gApplyTurnDeltaTarget = nullptr;
        gOrigApplyTurnDelta = nullptr;
    }
    if (gGetFovTarget) {
        pl::memory::unhook(gGetFovTarget, reinterpret_cast<void*>(&detourGetFov));
        gGetFovTarget = nullptr;
        gOrigGetFov = nullptr;
    }
    if (gItemRendererTarget) {
        pl::memory::unhook(gItemRendererTarget, reinterpret_cast<void*>(&detourRenderGuiItemNew));
        gItemRendererTarget = nullptr;
        gOrigRenderGuiItemNew = nullptr;
    }
    if (gScreenViewTarget) {
        pl::memory::unhook(gScreenViewTarget, reinterpret_cast<void*>(&detourScreenViewRender));
        gScreenViewTarget = nullptr;
        gOrigScreenViewRender = nullptr;
    }
    gFrameCb = nullptr;
    gIconResolveCb = nullptr;
    gFovCb = nullptr;
    gCameraBoneCb = nullptr;
    gThirdPersonPoseCb = nullptr;
    gPlayerSkinCb = nullptr;
    gThirdPersonItemCb = nullptr;
    {
        std::lock_guard slock(gSkinCaptureMutex);
        gTrackedLocalSkinInfo = nullptr;
        gLastSkinHash = 0;
    }
    mReport.skinHooked = false;
    gLastLocalPlayerPtr.store(nullptr, std::memory_order_release);
    gGetLocalPlayer = nullptr;
    gGetCarriedItem = nullptr;
    gIsShowingMenu = nullptr;
    gUiDraw = nullptr;
    gUiFlush = nullptr;
    gUiTexture = nullptr;
    gInvItem = nullptr;
    gInvSize = nullptr;
    gGetCameraEntity = nullptr;
    gGetRawNameId = nullptr;
    gGetPlayerGameType = nullptr;
    if (gOrigSendToServerDetour && gSendToServerHookTarget) {
        pl::memory::unhook(gSendToServerHookTarget,
                           reinterpret_cast<void*>(&detourSendToServer));
        gOrigSendToServerDetour = nullptr;
        gSendToServerHookTarget = nullptr;
    }
    gHeldBridgeReady = false;
    gCrawlOverrideActive.store(false, std::memory_order_relaxed);
    gLocalPosValid.store(false, std::memory_order_relaxed);
    gTurnSensScale.store(1.0f, std::memory_order_relaxed);
    gViewPerspective.store(0, std::memory_order_relaxed);
    {
        std::lock_guard rlock(gRecoilMutex);
        gPendingRecoilPitch = 0.0f;
        gPendingRecoilYaw = 0.0f;
        gPendingLookPitch = gPendingLookYaw = 0.0f;
    }
    scriptBridge::remove();
    mReport.screenViewRenderHooked = false;
    mReport.itemRendererHooked = false;
    mReport.heldItemBridgeReady = false;
    mReport.fovHooked = false;
    mReport.turnDeltaHooked = false;
    mReport.cameraBonesHooked = false;
    mReport.scriptBridgeHooked = false;
}

int EngineAnchors::viewPerspective() const {
    return static_cast<int>(gViewPerspective.load(std::memory_order_relaxed));
}

std::string EngineAnchors::consumePendingWorkbench() {
    const int k = gPendingWorkbenchKind.exchange(0, std::memory_order_acq_rel);
    if (k == 1) return "gun";
    if (k == 2) return "ammo";
    if (k == 3) return "attachment";
    return {};
}

EngineAnchors::HitFeedbackBatch EngineAnchors::consumeHitFeedback() {
    HitFeedbackBatch b;
    b.hits = gPendingHfHits.exchange(0, std::memory_order_relaxed);
    b.headshots = gPendingHfHeadshots.exchange(0, std::memory_order_relaxed);
    b.kills = gPendingHfKills.exchange(0, std::memory_order_relaxed);
    b.headshotKills = gPendingHfHeadshotKills.exchange(0, std::memory_order_relaxed);
    b.countedKills = gPendingHfCountedKills.exchange(0, std::memory_order_relaxed);
    return b;
}

}
