#include "platform/windows/drives.h"
#include "core/filesystem/path_utils.h"
#include "core/text/localization.h"

#include <windows.h>

#include <algorithm>
#include <array>

namespace uf::platform {
namespace {

int type_priority(UINT type) {
    switch (type) {
    case DRIVE_FIXED:
        return 0;
    case DRIVE_REMOVABLE:
        return 1;
    case DRIVE_REMOTE:
        return 2;
    case DRIVE_CDROM:
        return 3;
    default:
        return 4;
    }
}

std::wstring fallback_label(UINT type) {
    switch (type) {
    case DRIVE_REMOVABLE:
        return core::tr(L"Removable Disk");
    case DRIVE_REMOTE:
        return core::tr(L"Network Drive");
    case DRIVE_CDROM:
        return core::tr(L"Disc Drive");
    case DRIVE_RAMDISK:
        return core::tr(L"RAM Disk");
    case DRIVE_FIXED:
    default:
        return core::tr(L"Local Disk");
    }
}

std::wstring drive_letter_label(const std::wstring& root) {
    if (root.size() >= 2 && root[1] == L':') {
        return root.substr(0, 2);
    }
    return root;
}

} // namespace

std::vector<DriveInfo> enumerate_drives() {
    std::vector<DriveInfo> drives;

    std::wstring buffer(1024, L'\0');
    const DWORD length = GetLogicalDriveStringsW(static_cast<DWORD>(buffer.size() - 1), buffer.data());
    if (length == 0 || length >= buffer.size()) {
        return drives;
    }
    buffer.resize(length);

    std::size_t position = 0;
    while (position < buffer.size()) {
        std::wstring root = buffer.c_str() + position;
        position += root.size() + 1;
        if (root.empty()) {
            continue;
        }

        const UINT type = GetDriveTypeW(root.c_str());
        if (type == DRIVE_UNKNOWN || type == DRIVE_NO_ROOT_DIR) {
            continue;
        }

        std::wstring label(256, L'\0');
        std::wstring file_system(64, L'\0');
        DWORD serial = 0;
        DWORD maximum_component = 0;
        DWORD flags = 0;
        const BOOL info_ok = GetVolumeInformationW(root.c_str(), label.data(),
                                                   static_cast<DWORD>(label.size()), &serial,
                                                   &maximum_component, &flags, file_system.data(),
                                                   static_cast<DWORD>(file_system.size()));
        if (!info_ok && type == DRIVE_CDROM) {
            continue; // Empty optical drive.
        }

        if (info_ok) {
            label.resize(std::wcslen(label.c_str()));
            file_system.resize(std::wcslen(file_system.c_str()));
        } else {
            label.clear();
            file_system.clear();
        }

        ULARGE_INTEGER free_bytes{};
        ULARGE_INTEGER total_bytes{};
        ULARGE_INTEGER total_free{};
        if (GetDiskFreeSpaceExW(root.c_str(), &free_bytes, &total_bytes, &total_free) == FALSE) {
            free_bytes.QuadPart = 0;
            total_bytes.QuadPart = 0;
        }

        DriveInfo drive;
        drive.root = root;
        drive.drive_type = type;
        drive.label = label.empty() ? fallback_label(type) : label;
        drive.file_system = file_system;
        drive.total_bytes = total_bytes.QuadPart;
        drive.free_bytes = free_bytes.QuadPart;
        drive.display_name = drive.label + L" (" + drive_letter_label(root) + L")";
        drives.push_back(std::move(drive));
    }

    std::sort(drives.begin(), drives.end(), [](const DriveInfo& left, const DriveInfo& right) {
        const int left_priority = type_priority(left.drive_type);
        const int right_priority = type_priority(right.drive_type);
        if (left_priority != right_priority) {
            return left_priority < right_priority;
        }
        return left.root < right.root;
    });

    return drives;
}

bool free_space_for_path(const std::wstring& canonical_path, std::uint64_t& free_bytes,
                         std::uint64_t& total_bytes) {
    const std::wstring root = uf::core::volume_root_for_path(canonical_path);
    if (root.empty()) {
        return false;
    }
    ULARGE_INTEGER free_available{};
    ULARGE_INTEGER total{};
    ULARGE_INTEGER total_free{};
    if (GetDiskFreeSpaceExW(root.c_str(), &free_available, &total, &total_free) == FALSE) {
        return false;
    }
    free_bytes = free_available.QuadPart;
    total_bytes = total.QuadPart;
    return true;
}

} // namespace uf::platform
