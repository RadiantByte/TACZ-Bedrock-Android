#pragma once

#include <optional>
#include <span>
#include <string_view>

namespace tacz::pack {
struct BuiltinLanguage {
    std::string_view code;
    std::string_view text;
};
struct BuiltinRecipe {
    std::string_view ns;
    std::string_view idPath;
    std::string_view path;
    std::string_view text;
};
std::optional<std::string_view> builtinAsset(std::string_view path);
std::span<BuiltinLanguage const> builtinLanguages();
std::span<BuiltinRecipe const> builtinRecipes();
}
