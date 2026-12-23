#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>

#include <glm/gtc/quaternion.hpp>

#include "GunRuntime.hpp"

namespace tacz::android {

struct AnchorReport {
    bool engineFound = false;
    bool buildIdMatched = false;
    uintptr_t engineBase = 0;
    bool screenViewRenderHooked = false;
    bool itemRendererHooked = false;
    bool heldItemBridgeReady = false;
    bool fovHooked = false;
    bool turnDeltaHooked = false;
    bool cameraBonesHooked = false;
    bool thirdPersonPoseHooked = false;
    bool skinHooked = false;
    bool crawlBboxHooked = false;
    bool renderItemHooked = false;
    bool gameTypeReady = false;
    bool packetBridgeReady = false;
    int verifiedPrologues = 0;
    int totalPrologues = 0;
};

class EngineAnchors {
public:
    using FrameCallback = std::function<void(
        const CarrierNbt& held,
        bool heldValid,
        bool inMenu,
        const PlayerKinematics& kin,
        const InventoryAmmoState& invAmmo
    )>;
    using IconResolveCallback = std::function<std::string(const CarrierNbt& item)>;
    using FovCallback = std::function<float(float origFov, bool variableFov)>;
    using CameraBoneCallback = std::function<glm::quat()>;
    using ThirdPersonPoseCallback = std::function<ThirdPersonPoseState()>;
    using PlayerSkinCallback = std::function<void(int width, int height, std::vector<uint8_t> rgba)>;

    struct ThirdPersonItemView {
        std::string gunId;
        glm::mat4 world{1.0f};
        glm::mat4 projection{1.0f};
        glm::mat4 handBone{1.0f};
    };
    using ThirdPersonItemCallback = std::function<bool(const ThirdPersonItemView&)>;

    struct IconStats {
        uint64_t calls = 0;
        uint64_t taczSeen = 0;
        uint64_t replaced = 0;
    };

    struct NetStats {
        uint64_t commandsSent = 0;
        uint64_t serverCmdsHandled = 0;
        uint64_t scriptEventsExecuted = 0;
        uint64_t recoilApplied = 0;
        uint64_t cameraInjected = 0;
    };

    AnchorReport probe();

    bool installHooks(
        FrameCallback onFrame,
        IconResolveCallback resolveIcon,
        FovCallback onFov = {},
        CameraBoneCallback onCameraBone = {},
        ThirdPersonPoseCallback onThirdPersonPose = {},
        PlayerSkinCallback onPlayerSkin = {},
        ThirdPersonItemCallback onThirdPersonItem = {}
    );

    void registerKnownItemIds(
        const std::vector<std::string>& gunResourceIds,
        const std::vector<std::string>& ammoResourceIds,
        const std::vector<std::string>& attResourceIds = {}
    );
    void setCustomIconsEnabled(bool enabled);
    void setTurnSensitivityScale(float scale);
    void setCrawlState(bool overrideActive, bool gunHeld, bool crawling);
    void setInventoryAmmoQuery(std::string ammoId);
    void addPendingRecoil(float pitchDeg, float yawDeg);
    void clearPendingLook();
    void addPendingLook(float pitchDeg, float yawDeg);
    void queueServerCommand(std::string command);
    [[nodiscard]] bool consumeClientReady();
    void removeHooks();

    [[nodiscard]] std::string consumePendingWorkbench();

    struct HitFeedbackBatch {
        uint32_t hits = 0;
        uint32_t headshots = 0;
        uint32_t kills = 0;
        uint32_t headshotKills = 0;
        uint32_t countedKills = 0;
        [[nodiscard]] bool any() const {
            return hits || headshots || kills || headshotKills || countedKills;
        }
    };
    [[nodiscard]] HitFeedbackBatch consumeHitFeedback();

    [[nodiscard]] const AnchorReport& report() const { return mReport; }
    [[nodiscard]] IconStats iconStats() const;
    [[nodiscard]] NetStats netStats() const;

    [[nodiscard]] int viewPerspective() const;

private:
    AnchorReport mReport{};
};

int clientSignalChannel();

bool getHoleWorldBasis(glm::mat4& worldBasis, glm::vec3& camPos);

}

void setWalkCapActive(bool active);

int copyHeatBlobs(float* out, int maxBlobs);
