#include "core/filesystem/directory_enumerator.h"
#include "core/filesystem/path_utils.h"
#include "core/text/localization.h"
#include "platform/windows/network.h"
#include "platform/windows/shell_icon.h"
#include "platform/windows/win32_error.h"

#include <windows.h>
#include <lmerr.h>

#include <chrono>
#include <unordered_map>
#include <utility>

namespace uf::core {
namespace {

struct FindHandle {
    HANDLE value = INVALID_HANDLE_VALUE;
    ~FindHandle() {
        if (value != INVALID_HANDLE_VALUE) {
            FindClose(value);
        }
    }
    FindHandle(const FindHandle&) = delete;
    FindHandle& operator=(const FindHandle&) = delete;
    FindHandle() = default;
};

std::uint64_t filetime_to_ticks(const FILETIME& value) {
    ULARGE_INTEGER ticks{};
    ticks.LowPart = value.dwLowDateTime;
    ticks.HighPart = value.dwHighDateTime;
    return ticks.QuadPart;
}

bool cancellation_requested(const std::function<bool()>& is_canceled) {
    return is_canceled && is_canceled();
}

} // namespace

EnumerationResult DirectoryEnumerator::Enumerate(const std::wstring& canonical_path,
                                                 const EnumerationOptions& options,
                                                 const std::function<bool()>& is_canceled) {
    using clock = std::chrono::steady_clock;
    const auto started = clock::now();

    EnumerationResult result;
    result.entries.reserve(256);

    if (canonical_path.empty()) {
        result.error_code = ERROR_INVALID_PARAMETER;
        result.error_message = core::tr(L"The folder path is empty.");
        return result;
    }

    if (platform::is_network_server_path(canonical_path)) {
        std::vector<platform::NetworkShare> shares;
        DWORD error_code = platform::enumerate_network_shares(canonical_path, shares);
        if (error_code >= NERR_BASE) {
            error_code = ERROR_BAD_NETPATH;
        }
        if (error_code != NO_ERROR) {
            result.error_code = error_code;
            result.error_message = platform::format_win32_error(error_code);
            result.elapsed_microseconds = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(clock::now() - started)
                    .count());
            return result;
        }

        for (const platform::NetworkShare& share : shares) {
            FileEntry entry;
            entry.name = share.name;
            entry.attributes = FILE_ATTRIBUTE_DIRECTORY;
            entry.is_directory = true;
            entry.icon_index =
                platform::shell_icon_index(join_path(canonical_path, entry.name), true,
                                           entry.attributes);
            result.entries.push_back(std::move(entry));
        }

        result.elapsed_microseconds = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(clock::now() - started).count());
        return result;
    }

    std::wstring pattern = to_extended_path(canonical_path);
    if (!pattern.empty() && pattern.back() != L'\\') {
        pattern.push_back(L'\\');
    }
    pattern.push_back(L'*');

    WIN32_FIND_DATAW data{};
    FindHandle handle;
    handle.value = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch,
                                    nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (handle.value == INVALID_HANDLE_VALUE) {
        result.error_code = GetLastError();
        result.error_message = platform::format_win32_error(result.error_code);
        result.elapsed_microseconds = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(clock::now() - started).count());
        return result;
    }

    std::size_t checked = 0;
    std::unordered_map<std::wstring, int> file_icons;
    file_icons.reserve(32);
    do {
        if ((++checked & 63U) == 0U && cancellation_requested(is_canceled)) {
            result.canceled = true;
            break;
        }

        std::wstring_view name(data.cFileName);
        if (name == L"." || name == L"..") {
            continue;
        }

        const DWORD attributes = data.dwFileAttributes;
        if (!options.include_hidden && (attributes & FILE_ATTRIBUTE_HIDDEN) != 0) {
            continue;
        }
        if (!options.include_system && (attributes & FILE_ATTRIBUTE_SYSTEM) != 0) {
            continue;
        }

        FileEntry entry;
        entry.name.assign(name);
        entry.attributes = attributes;
        entry.is_directory = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        entry.last_write_ticks = filetime_to_ticks(data.ftLastWriteTime);
        if (!entry.is_directory) {
            entry.size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32U) |
                         static_cast<std::uint64_t>(data.nFileSizeLow);
            std::wstring extension = entry.extension_lower();
            const auto cached = file_icons.find(extension);
            if (cached != file_icons.end()) {
                entry.icon_index = cached->second;
            } else {
                entry.icon_index = platform::shell_icon_index(entry.name, false, attributes);
                if (file_icons.size() < 256) {
                    file_icons.emplace(std::move(extension), entry.icon_index);
                }
            }
        } else {
            entry.icon_index = platform::shell_icon_index(join_path(canonical_path, entry.name),
                                                          true, attributes);
        }
        result.entries.push_back(std::move(entry));
    } while (FindNextFileW(handle.value, &data) != FALSE);

    if (!result.canceled) {
        const DWORD last_error = GetLastError();
        if (last_error != ERROR_NO_MORE_FILES) {
            result.error_code = last_error;
            result.error_message = platform::format_win32_error(last_error);
        }
    }

    result.elapsed_microseconds = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(clock::now() - started).count());
    return result;
}

} // namespace uf::core
