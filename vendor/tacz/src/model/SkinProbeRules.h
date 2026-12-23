#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>

namespace tacz::model {

constexpr bool addressRangeLooksValid(uintptr_t address, size_t bytes) {
    return bytes == 0 || (address != 0 && bytes <= std::numeric_limits<uintptr_t>::max() - address);
}

// Win32 constants kept scalar here: MEM_COMMIT, readable PAGE_* base modes.
constexpr bool regionLooksReadable(uint32_t state, uint32_t protect) {
    if (state != 0x1000 || (protect & (0x100 | 0x01))) return false;
    auto const mode = protect & 0xff;
    return mode == 0x02 || mode == 0x04 || mode == 0x08
        || mode == 0x20 || mode == 0x40 || mode == 0x80;
}

constexpr bool stringLooksValid(uint64_t size, uint64_t capacity) {
    return size <= 2048 && size <= capacity && capacity <= 1024 * 1024
        && (capacity >= 16 || capacity == 15); // MSVC x64 SSO capacity is exactly 15.
}

constexpr bool imageLooksValid(uint64_t width, uint64_t height, uint64_t byteCount) {
    return width <= 4096 && height <= 4096
        && ((width == 0) == (height == 0))
        && (byteCount == 0 || (width != 0 && byteCount == width * height * 4));
}

constexpr bool imageScalarsLookValid(uint32_t format, uint32_t depth, uint32_t usage, uint32_t alpha) {
    return format <= 5 && depth <= 1 && usage <= 2 && alpha <= 2;
}

constexpr bool vectorLooksValid(uint64_t count) { return count <= 1024; }

constexpr bool vectorRangeLooksValid(uintptr_t begin, uintptr_t end, uintptr_t capacity, size_t stride) {
    if (!stride || begin > end || end > capacity) return false;
    if (!begin) return end == 0 && capacity == 0;
    return (end - begin) % stride == 0 && (capacity - begin) % stride == 0
        && vectorLooksValid((end - begin) / stride) && vectorLooksValid((capacity - begin) / stride);
}

constexpr bool armSizeLooksValid(unsigned raw) { return raw <= 2; }
constexpr bool boolLooksValid(unsigned raw) { return raw <= 1; }
constexpr bool jsonTypeLooksValid(unsigned raw) { return raw <= 7; }

enum class SkinProbeStatus { Ok, Invalid, Unreadable };
constexpr std::string_view skinProbeStatusName(SkinProbeStatus status) {
    switch (status) {
    case SkinProbeStatus::Ok: return "ok";
    case SkinProbeStatus::Invalid: return "invalid";
    case SkinProbeStatus::Unreadable: return "unreadable";
    }
    return "invalid";
}

struct SkinProbeFieldResult {
    std::string_view name;
    size_t offset;
    SkinProbeStatus status;
};

// Storage order, independent of display order; unreadable is also a failed field.
inline std::string firstInvalidSkinProbeField(std::span<SkinProbeFieldResult const> fields) {
    SkinProbeFieldResult const* first = nullptr;
    for (auto const& field : fields) {
        if (field.status != SkinProbeStatus::Ok && (!first || field.offset < first->offset)) first = &field;
    }
    return first ? std::string(first->name) : "none";
}

inline std::string skinProbeSummary(std::span<SkinProbeFieldResult const> fields) {
    return "firstInvalidField=" + firstInvalidSkinProbeField(fields);
}

} // namespace tacz::model
