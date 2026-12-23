#pragma once

#include <filesystem>
#include <memory>

#include "pack/GunPackLoader.h"

namespace tacz::pack {

// Opens a read-only `.zip` gun pack archive.
// Parses the Central Directory on construction and closes the file handle immediately
// so the archive is never locked on disk; each `read()` opens a short-lived stream.
// Returns `nullptr` if the file does not exist, is not a valid ZIP archive, or
// fails Central Directory validation.
[[nodiscard]] std::unique_ptr<PackSource> openZipPack(std::filesystem::path const& archivePath);

} // namespace tacz::pack
