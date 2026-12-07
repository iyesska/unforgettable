#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace uf::platform {

struct DriveInfo {
    std::wstring root;
    std::wstring label;
    std::wstring display_name;
    std::wstring file_system;
    std::uint64_t total_bytes = 0;
    std::uint64_t free_bytes = 0;
    UINT drive_type = 0;
};

std::vector<DriveInfo> enumerate_drives();

/// Free space of the volume containing a canonical path. Returns false for
/// locations that cannot report free space (some network shares).
bool free_space_for_path(const std::wstring& canonical_path, std::uint64_t& free_bytes,
                         std::uint64_t& total_bytes);

} // namespace uf::platform
