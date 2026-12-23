#pragma once

#include <pl/ModMenuConfig.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include "GunRuntime.hpp"
#include "HudOverlay.hpp"

namespace tacz::android {

class TouchControls {
public:
    static constexpr const char* kModuleId = "tacz.core";

    using VoidCallback = std::function<void()>;
    using BoolCallback = std::function<void(bool)>;
    using FloatCallback = std::function<void(float)>;
    using IntCallback = std::function<void(int)>;

    struct Callbacks {
        VoidCallback onDirty;
        VoidCallback onReloadPacks;
        VoidCallback onResetLoadouts;
        BoolCallback onCustomIconsChanged;
        BoolCallback onRender3DChanged;
        BoolCallback onArmsChanged;
        BoolCallback onSyncArmSkinChanged;
        BoolCallback onDynamicLightingChanged;
        BoolCallback onScopeThermalChanged;
        IntCallback onThermalModeChanged;
        BoolCallback onExpScopeLensChanged;
        BoolCallback onShellsChanged;
        BoolCallback onTurnInertiaChanged;
        BoolCallback onLaserChanged;
        IntCallback onLaserColorChanged;
        BoolCallback onAudioChanged;
        FloatCallback onAudioVolumeChanged;
        BoolCallback onCreativeTabsChanged;
        VoidCallback onHudEditorDrag;
        VoidCallback onHudEditorReset;
    };

    void setConfigPath(const std::filesystem::path& path);
    void registerAll(const std::string& modId, GunRuntime& runtime, Callbacks callbacks);
    void setContextualButtons(bool refitOpen, bool multiZoomScope);

    void setButtonsSuppressed(bool suppressed);
    void applyHudLayoutPatch(const HudLayoutPatch& patch, bool commit);

    void flushPendingSave();
    void unregisterAll();

    [[nodiscard]] bool enabled() const { return mEnabled; }
    [[nodiscard]] bool customIconsEnabled() const { return mEnabled && mCustomIcons; }
    [[nodiscard]] bool render3DEnabled() const { return mEnabled && mRender3D; }
    [[nodiscard]] bool armsEnabled() const { return mEnabled && mRenderArms; }
    [[nodiscard]] bool shellsEnabled() const { return mEnabled && mShellEjection; }
    [[nodiscard]] bool turnInertiaEnabled() const { return mEnabled && mTurnInertia; }
    [[nodiscard]] bool laserEnabled() const { return mEnabled && mLaserBeam; }
    [[nodiscard]] bool audioEnabled() const { return mEnabled && mAudioEnabled; }
    [[nodiscard]] bool creativeTabsEnabled() const { return mEnabled && mCreativeTabsEnabled; }

private:
    void registerButtons(GunRuntime& runtime, const VoidCallback& notify);
    void unregisterButtons();
    void rebuildButtons();
    void registerRefitButtons();
    void unregisterRefitButtons();
    void registerZoomButton();
    void unregisterZoomButton();
    void loadConfigFromDisk();
    void saveConfigToDisk() const;
    [[nodiscard]] std::vector<pl::modmenu::ConfigNodeV2> configNodes() const;
    void pushConfigSchema();

    std::string mModId;
    std::filesystem::path mConfigPath;
    std::mutex mCtxMutex;
    mutable std::mutex mCfgMutex;
    std::atomic<bool> mSavePending{false};
    std::atomic<int64_t> mSaveNotBeforeMs{0};
    GunRuntime* mRuntime = nullptr;
    VoidCallback mNotify;
    bool mModuleRegistered = false;
    bool mButtonsRegistered = false;
    bool mRefitButtonsRegistered = false;
    bool mZoomButtonRegistered = false;
    bool mWantRefitButtons = false;
    bool mWantZoomButton = false;
    bool mEnabled = true;
    bool mButtonsEnabled = true;
    bool mButtonsSuppressed = false;
    bool mHudEnabled = true;
    bool mHoldOnlyHud = true;
    bool mCustomIcons = true;
    bool mRender3D = true;
    bool mRenderArms = true;
    bool mSyncArmSkin = true;
    bool mDynamicLighting = true;
    bool mScopeThermal = true;
    int mThermalModeOverride = 0;
    bool mExpScopeLens = true;
    bool mShellEjection = true;
    bool mTurnInertia = true;
    bool mLaserBeam = true;
    bool mAudioEnabled = true;
    bool mAdsFovZoom = true;
    bool mCameraRecoil = true;
    bool mAdsLowSens = true;
    bool mServerBallistics = true;
    bool mAimToggle = true;
    bool mCreativeTabsEnabled = true;
    AndroidTaczConfig mCfg{};
};

}
