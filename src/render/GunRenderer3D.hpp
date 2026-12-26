#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "gun/LaserColor.h"
#include "model/Animation.h"
#include "model/GeoModel.h"
#include "model/GunModelRules.h"
#include "model/RefitView.h"
#include "model/RigidGunModel.h"
#include "model/ScopeLens.h"
#include "model/ScopeWindow.h"
#include "model/ShellEjection.h"
#include "model/ViewTurnInertia.h"
#include "pack/AdsPreset.h"
#include "pack/GunDisplay.h"

namespace tacz::android {

struct RawRgbaTexture {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;
};

struct ShellModelAsset {
    uint64_t assetKey = 0;
    std::string modelId;
    model::GeoModel geo;
    model::RigidGunModel rigid;
    RawRgbaTexture texture;
};

struct AttachmentModelAsset {
    uint64_t assetKey = 0;
    std::string attachmentId;
    model::GeoModel geo;
    model::RigidGunModel rigid;
    RawRgbaTexture texture;

    std::optional<std::array<float, 3>> mountOffset;
    std::string adapterNode;
    bool isScope = false;
    bool isSight = false;
    bool showMuzzle = false;
    bool showMount = true;
    int extendedMagLevel = 0;
    float idleScopeHeightAdjust = 0.0f;
    float muzzleFlashOffset = 0.0f;
    std::optional<std::vector<float>> zoom;
    std::optional<std::vector<float>> viewsFov;
    std::optional<std::vector<int>> views;

    std::vector<int> laserBones;
    std::optional<gun::laser::Config> laserConfig;

    std::vector<model::scope::OcularEntry> oculars;
    model::scope::ScopeLensConfig scopeLens;
};

struct GunModelAsset {
    uint64_t assetKey = 0;
    std::string displayId;
    model::GeoModel geo;
    model::RigidGunModel rigid;

    glm::mat4 idleView{1.0f};
    glm::mat4 ironView{1.0f};
    bool hasRefitWhole = false;
    glm::mat4 refitWhole{1.0f};
    std::array<glm::mat4, 6> refitViews{};
    std::array<int, 6> attachLocatorBones{-1, -1, -1, -1, -1, -1};
    std::optional<std::array<float, 3>> thirdPersonScale;
    std::array<std::vector<int>, 2> armPaths;
    int muzzleBone = -1;
    float muzzleScale = 0.75f;
    float idleModelFov = 70.0f;
    float zoomModelFov = 55.0f;
    float ironZoom = 1.2f;
    pack::AdsPreset ads = pack::legacyAdsPreset();
    bool enableTransparency = false;

    std::vector<int> shellWindows;
    std::optional<pack::ShellEjection> shellSettings;
    std::shared_ptr<const ShellModelAsset> shellAsset;
    int gunLaserBone = -1;
    std::optional<gun::laser::Config> gunLaserConfig;

    RawRgbaTexture gunTexture;
    RawRgbaTexture muzzleTexture;
};

struct RenderFrame3D {
    bool visible = false;
    bool thirdPerson = false;
    glm::mat4 thirdPersonHand{1.0f};
    glm::mat4 thirdPersonProjection{1.0f};
    uint64_t gunSessionEpoch = 0;
    int64_t nowMs = 0;
    std::shared_ptr<const GunModelAsset> asset;
    animation::Pose pose;

    int ammo = 0;
    bool bulletInBarrel = false;
    float aimProgress = 0.0f;
    float recoilKick = 0.0f;
    float idleTime = 0.0f;
    float meleeProgress = -1.0f;
    bool reloading = false;
    bool crawling = false;
    bool refitOpen = false;
    bool workbenchOpen = false;
    bool bgBlurEnabled = true;
    model::refitview::Snapshot refitSnapshot{};
    bool showMuzzleFlash = false;
    float muzzleAgeMs = 100.0f;
    float muzzleRotationDeg = 0.0f;
    float muzzleFlashScaleMul = 1.0f;
    float muzzleFlashOffset = 0.0f;
    bool worldCameraAnimActive = false;

    model::GunRenderState gunState{};
    std::array<std::shared_ptr<const AttachmentModelAsset>, 6> attachments;
    bool hasScopeAim = false;
    glm::mat4 scopeAimView{1.0f};
    int scopeViewIndex = 1;
    float activeZoomModelFov = 55.0f;
    float activeZoom = 1.2f;
    float worldFov = 70.0f;
    float idleScopeHeightAdjust = 0.0f;
    model::ViewTurnFrame viewTurn{};
    std::vector<model::shell::Request> newShells;

    glm::vec3 cameraPosition{0.f};
    float cameraPitch = 0.f, cameraYaw = 0.f;
    struct TracerRequest {
        glm::vec3 color{1.0f, 0.91f, 0.74f};
        glm::vec3 origin{0.f};
        glm::vec3 velocity{0.f};
        float gravity = 0.f, friction = 0.f;
        int lifeTicks = 1;
        int64_t startMs = 0;
        float size = 1.0f;
    };
    std::vector<TracerRequest> newTracers;
};

struct Renderer3DStats {
    bool hookInstalled = false;
    bool preUiHookInstalled = false;
    bool drewPreUi = false;
    bool enabled = true;
    bool armsEnabled = true;
    bool shellsEnabled = true;
    bool turnInertiaEnabled = true;
    bool laserEnabled = true;
    bool glReady = false;
    int viewportW = 0;
    int viewportH = 0;
    uint64_t framesDrawn = 0;
    uint32_t lastDrawCalls = 0;
    uint32_t lastTriangles = 0;
    uint32_t activeShells = 0;
    uint32_t drawnAttachments = 0;
    std::string loadedModel;
};

class GunRenderer3D {
public:
    using SnapshotFn = std::function<RenderFrame3D()>;

    GunRenderer3D();
    ~GunRenderer3D();

    GunRenderer3D(const GunRenderer3D&) = delete;
    GunRenderer3D& operator=(const GunRenderer3D&) = delete;

    using MuzzleFn = std::function<void(uint64_t, glm::vec3)>;
    bool installHook(SnapshotFn provider, MuzzleFn muzzle);
    static void markWorldPass();
    void removeHook();

    void setEnabled(bool enabled);
    void setArmsEnabled(bool enabled);
    void setShellsEnabled(bool enabled);
    void setTurnInertiaEnabled(bool enabled);
    void setLaserEnabled(bool enabled);
    void setLaserColorOverride(int rgb24);
    void setSyncArmSkinEnabled(bool enabled);
    void setDynamicLightingEnabled(bool enabled);
    void setScopeThermalEnabled(bool enabled);
    void setThermalModeOverride(int mode);
    void setExperimentalScopeLensEnabled(bool enabled);

    static bool thermalViewActive();
    void setPlayerSkin(int width, int height, std::vector<uint8_t> rgba);
    [[nodiscard]] bool hasSyncedPlayerSkin() const;
    void setInMenu(bool inMenu);
    void setInWorld(bool inWorld);
    void setFirstPerson(bool firstPerson);

    [[nodiscard]] Renderer3DStats stats() const;

    struct Impl;

private:
    std::unique_ptr<Impl> mImpl;
};

}
