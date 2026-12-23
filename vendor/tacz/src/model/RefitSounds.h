#pragma once
#include <optional>
#include <string>
#include <string_view>
#include "model/RefitButtons.h"
#include "pack/AttachmentData.h"

// Game-independent decisions of the refit screen's sounds (Java GunRefitScreen and components/refit/*).
//
// Every Java refit widget is a vanilla Button (GunAttachmentSlot, InventoryAttachmentSlot, RefitTurnPageButton,
// RefitUnloadButton, FlatColorButton) or a ForgeSlider. None overrides playDownSound, so a Button plays the vanilla
// UI click when the press lands on it while it is active, before its own action. A slider keeps playDownSound empty
// and plays the click from onRelease, which the screen hands to the widget under the pointer when the button goes up.
// Installing and unloading add the attachment display's "sounds" entry on top of the click.
namespace tacz::model::refitsounds {

inline constexpr std::string_view ClickSound = "random.click"; // the sound of Bedrock's ui button

enum class Widget { Slot, Entry, Unload, PageUp, PageDown, Button, Slider }; // Button: FlatColorButton (variant, adapter, S, show/hide)
enum class Moment { Press, Release };

// `active` is the widget's Button.active: only the disabled adapter buttons are ever inactive. The screen's own
// in-flight / unsupported state does not exist in Java, where a press always acts and always clicks.
inline bool playsClick(Widget widget, Moment moment, bool active = true) {
    if (widget == Widget::Slider) return moment == Moment::Release;
    return moment == Moment::Press && active;
}

// The widget a press on the slot / entry / page controls lands on. Java builds a slot button for every attachment
// type, so a slot the gun does not allow still clicks even though the hit test skips it.
inline std::optional<Widget> widgetOf(refit::HitKind kind, bool overSlot) {
    switch (kind) {
    case refit::HitKind::Slot: return Widget::Slot;
    case refit::HitKind::Unload: return Widget::Unload;
    case refit::HitKind::Entry: return Widget::Entry;
    case refit::HitKind::PageUp: return Widget::PageUp;
    case refit::HitKind::PageDown: return Widget::PageDown;
    case refit::HitKind::None: break;
    }
    if (overSlot) return Widget::Slot;
    return std::nullopt;
}

// The button went up over a drawn slider (either one): that slider plays the click.
inline bool sliderReleaseClicks(refitbuttons::HitKind kind) {
    return kind == refitbuttons::HitKind::Hue || kind == refitbuttons::HitKind::Saturation;
}

enum class Refit { Install, Uninstall };
inline std::string_view key(Refit kind) { return kind == Refit::Install ? "install" : "uninstall"; }

// Java plays the uninstall sound only when the attachment can really leave: a free inventory slot, or a marked
// virtual OEM attachment. Otherwise it shows the no-space message instead.
inline bool uninstallPlays(bool attachmentInstalled, bool hasFreeSlot, bool virtualMarked) {
    return attachmentInstalled && (hasFreeSlot || virtualMarked);
}

struct Cue {
    pack::ResourceId sound;
    std::optional<pack::SoundData> data; // volume / pitch overrides of the object syntax
};
struct Playback { float volume = 1, pitch = 1; };

// The display's "install" / "uninstall" entry. No display or no entry: nothing plays.
inline std::optional<Cue> cue(pack::AttachmentDisplay const* display, Refit kind) {
    if (!display) return std::nullopt;
    std::string const name(key(kind));
    auto it = display->sounds.find(name);
    if (it == display->sounds.end()) return std::nullopt;
    Cue out{it->second, std::nullopt};
    if (auto data = display->soundData.find(name); data != display->soundData.end()) out.data = data->second;
    return out;
}

// Java playClientSound(player, sound, 1.0, 1.0): the entry's own volume and pitch win and random spreads apply.
// The unit samples are independent uniform draws in [0,1).
inline Playback resolve(Cue const& cue, float unitVolume, float unitPitch) {
    if (!cue.data) return {};
    return {cue.data->resolveVolume(1.f, unitVolume), cue.data->resolvePitch(1.f, unitPitch)};
}

} // namespace tacz::model::refitsounds
