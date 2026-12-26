#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include <nlohmann/json_fwd.hpp>

namespace tacz::android::scriptBridge {

using SignalHandler = bool (*)(std::string_view);

bool install(uintptr_t engineBase, void* evalTarget, SignalHandler handler);
void remove();
[[nodiscard]] bool hasWorldScript();
void setLocalPlayer(const void* player, std::optional<int64_t> uniqueId);
[[nodiscard]] bool queueAction(nlohmann::json action);

}
