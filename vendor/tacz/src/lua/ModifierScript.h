#pragma once

#include <functional>
#include <string>
#include <string_view>

// TACZ AttachmentScriptManager: a modifier's "function" is a short Lua chunk run after the arithmetic
// part. Globals x (current value) and r (default value) are set, the chunk writes y; a non-number y or an
// error keeps x. Java lower-cases the source before compiling it. Lua 5.4 stands in for LuaJ (5.2).
namespace tacz::lua {

// Logs at most once per distinct message; empty log function is allowed.
using ModifierScriptLog = std::function<void(std::string const&)>;
void setModifierScriptLog(ModifierScriptLog log);

// Returns `value` unchanged when the script is empty, fails to compile, errors or yields a non-number.
double evalModifierScript(std::string_view script, double value, double defaultValue);

// Drops every compiled chunk (pack reload).
void clearModifierScripts();

} // namespace tacz::lua
