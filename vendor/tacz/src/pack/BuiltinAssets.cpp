#include "pack/BuiltinAssets.h"

#include <array>

#include "TaczBuiltinAssets.h"

namespace tacz::pack {
namespace {
constexpr auto makeBuiltinLanguages() {
    std::array<BuiltinLanguage, std::size(builtin::langs)> out{};
    for (std::size_t i = 0; i < std::size(builtin::langs); ++i) {
        out[i] = {builtin::langs[i].code, builtin::langs[i].text};
    }
    return out;
}
constexpr auto kBuiltinLanguages = makeBuiltinLanguages();

constexpr auto makeBuiltinRecipes() {
    std::array<BuiltinRecipe, std::size(builtin::recipes)> out{};
    for (std::size_t i = 0; i < std::size(builtin::recipes); ++i) {
        out[i] = {
            builtin::recipes[i].ns,
            builtin::recipes[i].idPath,
            builtin::recipes[i].path,
            builtin::recipes[i].text,
        };
    }
    return out;
}
constexpr auto kBuiltinRecipes = makeBuiltinRecipes();
} // namespace

std::optional<std::string_view> builtinAsset(std::string_view path) {
    for (auto const& lang : builtin::langs) {
        if (path == lang.path) return lang.text;
    }
    for (auto const& rec : builtin::recipes) {
        if (path == rec.path) return rec.text;
    }
    if (path == "assets/tacz/animations/rifle_default.animation.json") return builtin::rifle_default;
    if (path == "assets/tacz/animations/pistol_default.animation.json") return builtin::pistol_default;
    if (path == "assets/tacz/scripts/default_state_machine.lua") return builtin::default_state_machine;
    for (auto const& image:builtin::images) if (path==image.path)
        return std::string_view(reinterpret_cast<char const*>(image.data),image.size);
    for (auto const& model : builtin::models) {
        if (path == model.path) return model.text;
    }
    return std::nullopt;
}

std::span<BuiltinLanguage const> builtinLanguages() {
    return kBuiltinLanguages;
}

std::span<BuiltinRecipe const> builtinRecipes() {
    return kBuiltinRecipes;
}
}
