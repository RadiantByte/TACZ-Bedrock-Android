#include "pack/ZipPackSource.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <zlib.h>

namespace tacz::pack {
namespace {

constexpr uint32_t kLocalHeaderSig       = 0x04034b50u;
constexpr uint32_t kCentralDirSig        = 0x02014b50u;
constexpr uint32_t kEocdSig              = 0x06054b50u;
constexpr uint32_t kZip64EocdLocatorSig  = 0x07064b50u;
constexpr uint32_t kZip64EocdSig         = 0x06064b50u;
constexpr uint16_t kZip64ExtraId         = 0x0001u;

constexpr uint16_t kMethodStored         = 0u;
constexpr uint16_t kMethodDeflated       = 8u;
constexpr uint16_t kFlagEncrypted        = 0x0001u;

constexpr size_t   kEocdFixedSize        = 22;
constexpr size_t   kZip64LocatorSize     = 20;
constexpr size_t   kZip64EocdFixedSize   = 56;
constexpr size_t   kCentralDirFixedSize  = 46;
constexpr size_t   kLocalHeaderFixedSize = 30;
constexpr uint64_t kMaxZipCommentSize    = 65535;
constexpr uint64_t kMaxEntrySize         = 256ULL * 1024ULL * 1024ULL; // 256 MiB guard against zip bombs
constexpr uint64_t kMaxCentralDirSize    = 256ULL * 1024ULL * 1024ULL;
constexpr uint64_t kMaxArchiveBytes      = 1024ULL * 1024ULL * 1024ULL; // 1 GiB snapshot cap

[[nodiscard]] uint32_t zipCrc32(std::string_view bytes) {
    static_assert(kMaxEntrySize <= std::numeric_limits<uInt>::max());
    return static_cast<uint32_t>(
        ::crc32(0L, reinterpret_cast<Bytef const*>(bytes.data()), static_cast<uInt>(bytes.size()))
    );
}

[[nodiscard]] uint16_t readU16(uint8_t const* p) noexcept {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

[[nodiscard]] uint32_t readU32(uint8_t const* p) noexcept {
    return static_cast<uint32_t>(p[0])
         | (static_cast<uint32_t>(p[1]) << 8)
         | (static_cast<uint32_t>(p[2]) << 16)
         | (static_cast<uint32_t>(p[3]) << 24);
}

[[nodiscard]] uint64_t readU64(uint8_t const* p) noexcept {
    return static_cast<uint64_t>(readU32(p))
         | (static_cast<uint64_t>(readU32(p + 4)) << 32);
}

[[nodiscard]] std::string toUtf8String(std::filesystem::path const& path) {
    auto u8 = path.generic_u8string();
    return {reinterpret_cast<char const*>(u8.data()), u8.size()};
}

// Normalizes an archive entry or query path:
// - rejects NUL bytes and ".." path traversal segments
// - converts '\' to '/'
// - strips leading "./" and '/'
// - when `isPrefix` is false, ignores empty paths and directory paths ending with '/'
[[nodiscard]] std::optional<std::string> normalizeZipPath(std::string_view raw, bool isPrefix) {
    if (raw.find('\0') != std::string_view::npos) {
        return std::nullopt;
    }

    std::string normalized;
    normalized.reserve(raw.size());
    for (char ch : raw) {
        normalized.push_back(ch == '\\' ? '/' : ch);
    }

    size_t start = 0;
    while (start < normalized.size()) {
        if (normalized[start] == '/') {
            ++start;
        } else if (start + 1 < normalized.size() && normalized[start] == '.' && normalized[start + 1] == '/') {
            start += 2;
        } else {
            break;
        }
    }
    if (start > 0) {
        normalized.erase(0, start);
    }

    if (!isPrefix && (normalized.empty() || normalized.back() == '/')) {
        return std::nullopt;
    }

    if (normalized.empty()) {
        return normalized; // empty prefix is valid when `isPrefix == true`
    }

    // Validate segments against "." and ".." traversal.
    std::string cleaned;
    cleaned.reserve(normalized.size());
    size_t pos = 0;
    while (pos < normalized.size()) {
        size_t next = normalized.find('/', pos);
        bool hasSlash = (next != std::string::npos);
        std::string_view seg = hasSlash
            ? std::string_view(normalized).substr(pos, next - pos)
            : std::string_view(normalized).substr(pos);

        if (seg == "..") {
            return std::nullopt;
        }
        if (!seg.empty() && seg != ".") {
            if (!cleaned.empty()) {
                cleaned.push_back('/');
            }
            cleaned.append(seg);
        }

        if (!hasSlash) {
            break;
        }
        pos = next + 1;
    }

    if (isPrefix) {
        if (normalized.back() == '/' && !cleaned.empty()) {
            cleaned.push_back('/');
        }
        return cleaned;
    }

    if (cleaned.empty()) {
        return std::nullopt;
    }
    return cleaned;
}

struct TransparentStringHash {
    using is_transparent = void;

    [[nodiscard]] size_t operator()(std::string_view sv) const noexcept {
        return std::hash<std::string_view>{}(sv);
    }

    [[nodiscard]] size_t operator()(std::string const& s) const noexcept {
        return std::hash<std::string_view>{}(s);
    }
};

struct ZipEntry {
    uint64_t localHeaderOffset = 0;
    uint64_t compressedSize    = 0;
    uint64_t uncompressedSize  = 0;
    uint32_t crc32             = 0;
    uint16_t method            = 0;
    uint16_t flags             = 0;
};

using EntryMap = std::unordered_map<std::string, ZipEntry, TransparentStringHash, std::equal_to<>>;

struct InflateGuard {
    z_stream& stream;
    ~InflateGuard() { ::inflateEnd(&stream); }
};

class ZipPackSource final : public PackSource {
public:
    ZipPackSource(
        std::vector<uint8_t>     archiveBytes,
        std::string              name,
        EntryMap                 entries,
        std::vector<std::string> sortedPaths
    )
        : mArchiveBytes(std::move(archiveBytes))
        , mName(std::move(name))
        , mEntries(std::move(entries))
        , mSortedPaths(std::move(sortedPaths)) {}

    [[nodiscard]] std::string const& name() const override { return mName; }

    [[nodiscard]] std::vector<std::string> list(std::string_view prefix) const override {
        auto normPrefix = normalizeZipPath(prefix, true);
        if (!normPrefix) {
            return {};
        }

        std::vector<std::string> out;
        auto it = std::ranges::lower_bound(mSortedPaths, *normPrefix);
        for (; it != mSortedPaths.end() && it->starts_with(*normPrefix); ++it) {
            out.push_back(*it);
        }
        return out;
    }

    [[nodiscard]] bool contains(std::string_view path) const override {
        auto norm = normalizeZipPath(path, false);
        if (!norm) {
            return false;
        }
        return mEntries.contains(*norm);
    }

    [[nodiscard]] std::optional<std::string> read(std::string_view path) const override {
        auto norm = normalizeZipPath(path, false);
        if (!norm) {
            return std::nullopt;
        }

        auto it = mEntries.find(*norm);
        if (it == mEntries.end()) {
            return std::nullopt;
        }
        ZipEntry const& entry = it->second;

        if ((entry.flags & kFlagEncrypted) != 0) {
            return std::nullopt;
        }
        if (entry.uncompressedSize > kMaxEntrySize || entry.compressedSize > kMaxEntrySize) {
            return std::nullopt;
        }
        if (entry.localHeaderOffset > mArchiveBytes.size()
            || mArchiveBytes.size() - entry.localHeaderOffset < kLocalHeaderFixedSize) {
            return std::nullopt;
        }

        uint8_t const* lh = mArchiveBytes.data() + entry.localHeaderOffset;
        if (readU32(lh) != kLocalHeaderSig) {
            return std::nullopt;
        }

        uint16_t const localNameLen  = readU16(lh + 26);
        uint16_t const localExtraLen = readU16(lh + 28);
        uint64_t const headerBytes   = static_cast<uint64_t>(kLocalHeaderFixedSize) + localNameLen + localExtraLen;
        if (headerBytes > mArchiveBytes.size() - entry.localHeaderOffset) {
            return std::nullopt;
        }
        uint64_t const payloadOffset = entry.localHeaderOffset + headerBytes;
        size_t const   availBytes    = mArchiveBytes.size() - static_cast<size_t>(payloadOffset);
        uint8_t const* payloadPtr    = mArchiveBytes.data() + payloadOffset;

        if (entry.method == kMethodStored) {
            if (entry.compressedSize != entry.uncompressedSize || entry.uncompressedSize > availBytes) {
                return std::nullopt;
            }
            std::string out(
                reinterpret_cast<char const*>(payloadPtr),
                static_cast<size_t>(entry.uncompressedSize)
            );
            if (zipCrc32(out) != entry.crc32) {
                return std::nullopt;
            }
            return out;
        }

        if (entry.method == kMethodDeflated) {
            if (entry.compressedSize == 0 || entry.compressedSize > availBytes) {
                return std::nullopt;
            }

            z_stream zs{};
            if (::inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
                return std::nullopt;
            }
            InflateGuard guard{zs};

            zs.next_in  = const_cast<Bytef*>(reinterpret_cast<Bytef const*>(payloadPtr));
            zs.avail_in = static_cast<uInt>(entry.compressedSize);

            std::string out(static_cast<size_t>(entry.uncompressedSize), '\0');
            if (entry.uncompressedSize == 0) {
                Bytef scratch = 0;
                zs.next_out   = &scratch;
                zs.avail_out  = 1;
                int const ret = ::inflate(&zs, Z_FINISH);
                if (ret != Z_STREAM_END || zs.total_out != 0) {
                    return std::nullopt;
                }
            } else {
                zs.next_out   = reinterpret_cast<Bytef*>(out.data());
                zs.avail_out  = static_cast<uInt>(out.size());
                int const ret = ::inflate(&zs, Z_FINISH);
                if (ret != Z_STREAM_END || zs.total_out != entry.uncompressedSize) {
                    return std::nullopt;
                }
            }

            if (zipCrc32(out) != entry.crc32) {
                return std::nullopt;
            }
            return out;
        }

        return std::nullopt;
    }

private:
    std::vector<uint8_t>     mArchiveBytes;
    std::string              mName;
    EntryMap                 mEntries;
    std::vector<std::string> mSortedPaths;
};

[[nodiscard]] bool parseZip64Extra(
    uint8_t const* extra,
    size_t         extraLen,
    uint64_t&      uncompSize,
    uint64_t&      compSize,
    uint64_t&      localOffset,
    uint32_t&      diskStart
) {
    size_t pos = 0;
    while (pos + 4 <= extraLen) {
        uint16_t const tag      = readU16(extra + pos);
        uint16_t const dataSize = readU16(extra + pos + 2);
        pos += 4;
        if (pos + dataSize > extraLen) {
            return false;
        }

        if (tag == kZip64ExtraId) {
            size_t cur = 0;
            if (uncompSize == 0xFFFFFFFFu) {
                if (cur + 8 > dataSize) return false;
                uncompSize = readU64(extra + pos + cur);
                cur += 8;
            }
            if (compSize == 0xFFFFFFFFu) {
                if (cur + 8 > dataSize) return false;
                compSize = readU64(extra + pos + cur);
                cur += 8;
            }
            if (localOffset == 0xFFFFFFFFu) {
                if (cur + 8 > dataSize) return false;
                localOffset = readU64(extra + pos + cur);
                cur += 8;
            }
            if (diskStart == 0xFFFFu) {
                if (cur + 4 > dataSize) return false;
                diskStart = readU32(extra + pos + cur);
                cur += 4;
            }
        }

        pos += dataSize;
    }
    return pos == extraLen;
}

} // namespace

std::unique_ptr<PackSource> openZipPack(std::filesystem::path const& archivePath) {
    std::vector<uint8_t> archiveBytes;
    {
        std::ifstream file(archivePath, std::ios::binary | std::ios::ate);
        if (!file) {
            return nullptr;
        }

        std::streampos const endPos = file.tellg();
        if (endPos < static_cast<std::streamoff>(kEocdFixedSize)) {
            return nullptr;
        }
        uint64_t const rawSize = static_cast<uint64_t>(endPos);
        if (rawSize > kMaxArchiveBytes) {
            return nullptr;
        }

        archiveBytes.resize(static_cast<size_t>(rawSize));
        file.seekg(0, std::ios::beg);
        if (!file) {
            return nullptr;
        }
        file.read(reinterpret_cast<char*>(archiveBytes.data()), static_cast<std::streamsize>(archiveBytes.size()));
        if (!file || static_cast<size_t>(file.gcount()) != archiveBytes.size()) {
            return nullptr;
        }
    }

    uint64_t const fileSize  = archiveBytes.size();
    uint64_t const tailSize  = std::min<uint64_t>(fileSize, kMaxZipCommentSize + kEocdFixedSize);
    uint64_t const tailStart = fileSize - tailSize;
    uint8_t const* tailPtr   = archiveBytes.data() + tailStart;

    std::optional<size_t> eocdTailPos;
    for (size_t pos = static_cast<size_t>(tailSize) - kEocdFixedSize;; --pos) {
        if (readU32(tailPtr + pos) == kEocdSig) {
            uint16_t const commentLen = readU16(tailPtr + pos + 20);
            if (pos + kEocdFixedSize + commentLen == tailSize) {
                eocdTailPos = pos;
                break;
            }
        }
        if (pos == 0) {
            break;
        }
    }
    if (!eocdTailPos) {
        return nullptr;
    }

    uint64_t const eocdOffset = tailStart + *eocdTailPos;
    uint8_t const* eocd       = tailPtr + *eocdTailPos;

    uint16_t const diskNum        = readU16(eocd + 4);
    uint16_t const cdStartDisk    = readU16(eocd + 6);
    uint16_t const diskEntries    = readU16(eocd + 8);
    uint16_t const totalEntries16 = readU16(eocd + 10);
    uint32_t const cdSize32       = readU32(eocd + 12);
    uint32_t const cdOffset32     = readU32(eocd + 16);

    uint64_t totalEntries = totalEntries16;
    uint64_t cdSize       = cdSize32;
    uint64_t cdOffset     = cdOffset32;
    bool     hasZip64     = false;

    if (eocdOffset >= kZip64LocatorSize) {
        uint8_t const* loc = archiveBytes.data() + (eocdOffset - kZip64LocatorSize);
        if (readU32(loc) == kZip64EocdLocatorSig) {
            uint32_t const zip64Disk       = readU32(loc + 4);
            uint64_t const zip64EocdOffset = readU64(loc + 8);
            uint32_t const totalDisks      = readU32(loc + 16);
            if (zip64Disk != 0 || totalDisks != 1) {
                return nullptr;
            }
            if (zip64EocdOffset > eocdOffset - kZip64LocatorSize
                || (eocdOffset - kZip64LocatorSize - zip64EocdOffset) < kZip64EocdFixedSize) {
                return nullptr;
            }

            uint8_t const* z64 = archiveBytes.data() + zip64EocdOffset;
            if (readU32(z64) != kZip64EocdSig) {
                return nullptr;
            }

            uint64_t const z64RecordSize = readU64(z64 + 4);
            if (z64RecordSize < 44) {
                return nullptr;
            }
            uint32_t const zDisk         = readU32(z64 + 16);
            uint32_t const zCdDisk       = readU32(z64 + 20);
            uint64_t const zDiskEntries  = readU64(z64 + 24);
            uint64_t const zTotalEntries = readU64(z64 + 32);
            uint64_t const zCdSize       = readU64(z64 + 40);
            uint64_t const zCdOffset     = readU64(z64 + 48);

            if (zDisk != 0 || zCdDisk != 0 || zDiskEntries != zTotalEntries) {
                return nullptr;
            }
            totalEntries = zTotalEntries;
            cdSize       = zCdSize;
            cdOffset     = zCdOffset;
            hasZip64     = true;
        }
    }

    if (!hasZip64) {
        if (diskNum != 0 || cdStartDisk != 0 || diskEntries != totalEntries16) {
            return nullptr;
        }
        if (totalEntries16 == 0xFFFFu || cdSize32 == 0xFFFFFFFFu || cdOffset32 == 0xFFFFFFFFu) {
            return nullptr;
        }
    }

    if (cdSize > kMaxCentralDirSize || cdOffset > fileSize || cdSize > fileSize - cdOffset) {
        return nullptr;
    }
    if (totalEntries > cdSize / kCentralDirFixedSize) {
        return nullptr;
    }

    uint8_t const* cdPtr = archiveBytes.data() + cdOffset;

    EntryMap entries;
    entries.reserve(static_cast<size_t>(totalEntries));

    size_t offset = 0;
    for (uint64_t i = 0; i < totalEntries; ++i) {
        if (offset + kCentralDirFixedSize > cdSize) {
            return nullptr;
        }
        uint8_t const* rec = cdPtr + offset;
        if (readU32(rec) != kCentralDirSig) {
            return nullptr;
        }

        uint16_t const flags      = readU16(rec + 8);
        uint16_t const method     = readU16(rec + 10);
        uint32_t const crc        = readU32(rec + 16);
        uint64_t       compSize   = readU32(rec + 20);
        uint64_t       uncompSize = readU32(rec + 24);
        uint16_t const nameLen    = readU16(rec + 28);
        uint16_t const extraLen   = readU16(rec + 30);
        uint16_t const commentLen = readU16(rec + 32);
        uint32_t       diskStart  = readU16(rec + 34);
        uint64_t       localOff   = readU32(rec + 42);

        size_t const recordLen = kCentralDirFixedSize + nameLen + extraLen + commentLen;
        if (offset + recordLen > cdSize) {
            return nullptr;
        }

        if (extraLen > 0) {
            if (!parseZip64Extra(rec + kCentralDirFixedSize + nameLen, extraLen, uncompSize, compSize, localOff, diskStart)) {
                return nullptr;
            }
        }

        if (diskStart != 0) {
            return nullptr;
        }
        if (localOff > fileSize || fileSize - localOff < kLocalHeaderFixedSize) {
            return nullptr;
        }

        std::string_view rawName(reinterpret_cast<char const*>(rec + kCentralDirFixedSize), nameLen);
        if (auto normPath = normalizeZipPath(rawName, false)) {
            entries.insert_or_assign(
                std::move(*normPath),
                ZipEntry{
                    .localHeaderOffset = localOff,
                    .compressedSize    = compSize,
                    .uncompressedSize  = uncompSize,
                    .crc32             = crc,
                    .method            = method,
                    .flags             = flags,
                }
            );
        }

        offset += recordLen;
    }

    if (offset != cdSize) {
        return nullptr;
    }

    std::vector<std::string> sortedPaths;
    sortedPaths.reserve(entries.size());
    for (auto const& [path, _] : entries) {
        sortedPaths.push_back(path);
    }
    std::ranges::sort(sortedPaths);

    return std::make_unique<ZipPackSource>(
        std::move(archiveBytes),
        toUtf8String(archivePath.filename()),
        std::move(entries),
        std::move(sortedPaths)
    );
}

} // namespace tacz::pack
