#include "platform/windows/archive.h"

#include "core/filesystem/path_utils.h"
#include "core/text/localization.h"
#include "platform/windows/shell_icon.h"

#include <propsys.h>
#include <propkey.h>
#include <shobjidl.h>
#include <shlguid.h>
#include <wrl/client.h>

#include <cstdint>
#include <chrono>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace uf::platform {
namespace {

using Microsoft::WRL::ComPtr;

constexpr std::size_t kZipExtensionLength = 4;

bool has_zip_extension(std::wstring_view name) {
    if (name.size() <= kZipExtensionLength) {
        return false;
    }
    return CompareStringOrdinal(name.data() + name.size() - kZipExtensionLength,
                                static_cast<int>(kZipExtensionLength), L".zip",
                                static_cast<int>(kZipExtensionLength), TRUE) == CSTR_EQUAL;
}

bool is_existing_file(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(core::to_extended_path(path).c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::uint64_t filetime_to_ticks(const FILETIME& value) {
    ULARGE_INTEGER ticks{};
    ticks.LowPart = value.dwLowDateTime;
    ticks.HighPart = value.dwHighDateTime;
    return ticks.QuadPart;
}

bool shell_item_name(IShellItem* item, std::wstring& name) {
    const SIGDN formats[] = { SIGDN_PARENTRELATIVEEDITING, SIGDN_PARENTRELATIVE,
                              SIGDN_NORMALDISPLAY };
    for (const SIGDN format : formats) {
        PWSTR raw = nullptr;
        if (FAILED(item->GetDisplayName(format, &raw)) || raw == nullptr) {
            continue;
        }
        name.assign(raw);
        CoTaskMemFree(raw);
        if (name.empty()) {
            continue;
        }
        const std::size_t slash = name.find_last_of(L'\\');
        if (slash != std::wstring::npos) {
            name.erase(0, slash + 1);
        }
        if (!name.empty()) {
            return true;
        }
    }
    return false;
}

std::wstring child_relative_path(const std::wstring& parent, std::wstring_view name) {
    if (parent.empty()) {
        return std::wstring(name);
    }
    std::wstring result = parent;
    result.push_back(L'\\');
    result.append(name);
    return result;
}

} // namespace

ArchiveLocation locate_archive(const std::wstring& path) {
    if (path.empty()) {
        return {};
    }

    const std::wstring root = core::volume_root_for_path(path);
    if (root.empty()) {
        return {};
    }

    std::size_t position = root.size();
    while (position < path.size()) {
        while (position < path.size() && path[position] == L'\\') {
            ++position;
        }
        if (position >= path.size()) {
            break;
        }
        const std::size_t next = path.find(L'\\', position);
        const std::size_t end = next == std::wstring::npos ? path.size() : next;
        const std::wstring prefix = path.substr(0, end);
        if (has_zip_extension(prefix) && is_existing_file(prefix)) {
            ArchiveLocation location;
            location.archive = prefix;
            std::size_t inner = end;
            while (inner < path.size() && path[inner] == L'\\') {
                ++inner;
            }
            if (inner < path.size()) {
                location.internal = path.substr(inner);
            }
            return location;
        }
        position = end;
    }
    return {};
}

bool enumerate_archive(const std::wstring& virtual_path, std::vector<core::FileEntry>& entries,
                       std::wstring& error, const std::function<bool()>& is_canceled) {
    entries.clear();
    error.clear();

    if (virtual_path.empty()) {
        error = core::tr(L"The archive path is empty.");
        return false;
    }

    ComPtr<IShellItem> folder;
    HRESULT result = SHCreateItemFromParsingName(virtual_path.c_str(), nullptr,
                                                 IID_PPV_ARGS(folder.GetAddressOf()));
    if (FAILED(result) || folder == nullptr) {
        error = core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP file.");
        return false;
    }

    ComPtr<IEnumShellItems> children;
    result = folder->BindToHandler(nullptr, BHID_EnumItems,
                                   IID_PPV_ARGS(children.GetAddressOf()));
    if (FAILED(result) || children == nullptr) {
        error = core::tr(L"This folder isn't inside the archive.");
        return false;
    }

    entries.reserve(256);
    std::unordered_map<std::wstring, int> file_icons;
    file_icons.reserve(32);

    std::size_t checked = 0;
    for (;;) {
        if ((++checked & 63U) == 0U && is_canceled && is_canceled()) {
            return true;
        }

        ComPtr<IShellItem> child;
        const HRESULT next = children->Next(1, child.GetAddressOf(), nullptr);
        if (next == S_FALSE) {
            break;
        }
        if (FAILED(next)) {
            error = core::tr(L"The archive couldn't be read completely.");
            return false;
        }
        if (child == nullptr) {
            break;
        }

        core::FileEntry entry;
        if (!shell_item_name(child.Get(), entry.name)) {
            continue;
        }

        SFGAOF flags = 0;
        if (SUCCEEDED(child->GetAttributes(SFGAO_FOLDER, &flags)) &&
            (flags & SFGAO_FOLDER) != 0) {
            entry.is_directory = true;
        }

        ComPtr<IShellItem2> properties;
        if (SUCCEEDED(child.As(&properties)) && properties != nullptr) {
            ULONG attributes = 0;
            if (SUCCEEDED(properties->GetUInt32(PKEY_FileAttributes, &attributes))) {
                entry.attributes = attributes;
            }
            FILETIME modified{};
            if (SUCCEEDED(properties->GetFileTime(PKEY_DateModified, &modified))) {
                entry.last_write_ticks = filetime_to_ticks(modified);
            }
            UINT64 size = 0;
            if (!entry.is_directory && SUCCEEDED(properties->GetUInt64(PKEY_Size, &size))) {
                entry.size = size;
            }
        }
        if ((entry.attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            entry.is_directory = true;
        }

        if (entry.is_directory) {
            entry.attributes |= FILE_ATTRIBUTE_DIRECTORY;
            entry.size = 0;
            entry.icon_index = -1;
        } else {
            entry.attributes &= ~static_cast<DWORD>(FILE_ATTRIBUTE_DIRECTORY);
            const std::wstring extension = entry.extension_lower();
            const auto cached = file_icons.find(extension);
            if (cached != file_icons.end()) {
                entry.icon_index = cached->second;
            } else {
                entry.icon_index =
                    shell_icon_index(entry.name, false, entry.attributes);
                if (file_icons.size() < 256) {
                    file_icons.emplace(extension, entry.icon_index);
                }
            }
        }

        entries.push_back(std::move(entry));
    }

    return true;
}

core::SearchResult SearchArchiveTree(const std::wstring& virtual_root, const std::wstring& query,
                                     const core::SearchOptions& options,
                                     const std::function<bool()>& is_canceled) {
    using clock = std::chrono::steady_clock;
    const auto started = clock::now();

    core::SearchResult result;
    if (virtual_root.empty() || !locate_archive(virtual_root).valid()) {
        result.error_code = ERROR_INVALID_PARAMETER;
        result.error_message = core::tr(L"The archive path is empty.");
        return result;
    }
    if (query.find_first_not_of(L" \t\r\n") == std::wstring::npos) {
        return result;
    }

    struct PendingDirectory {
        std::wstring virtual_path;
        std::wstring relative_path;
    };

    std::vector<PendingDirectory> pending;
    pending.push_back({ virtual_root, {} });
    std::size_t checked = 0;

    while (!pending.empty() && !result.truncated && !result.canceled) {
        if (is_canceled && is_canceled()) {
            result.canceled = true;
            break;
        }

        const PendingDirectory directory = std::move(pending.back());
        pending.pop_back();
        ++result.visited_directories;

        std::vector<core::FileEntry> entries;
        std::wstring error;
        const bool enumerated =
            enumerate_archive(directory.virtual_path, entries, error, is_canceled);
        if (is_canceled && is_canceled()) {
            result.canceled = true;
            break;
        }
        if (!enumerated) {
            if (directory.relative_path.empty()) {
                result.error_code = ERROR_READ_FAULT;
                result.error_message = std::move(error);
                break;
            }
            continue;
        }

        for (core::FileEntry& entry : entries) {
            if ((++checked & 63U) == 0U && is_canceled && is_canceled()) {
                result.canceled = true;
                break;
            }
            if ((!options.include_hidden && entry.is_hidden()) ||
                (!options.include_system && entry.is_system())) {
                continue;
            }

            const std::wstring name = entry.name;
            const bool is_directory = entry.is_directory;
            const std::wstring relative = child_relative_path(directory.relative_path, name);
            if (core::MatchesSearchQuery(name, relative, query)) {
                entry.name = relative;
                result.entries.push_back(std::move(entry));
                if (result.entries.size() >= options.max_results) {
                    result.truncated = true;
                    break;
                }
            }
            if (is_directory) {
                pending.push_back(
                    { core::join_path(directory.virtual_path, name), relative });
            }
        }
    }

    result.elapsed_microseconds = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(clock::now() - started)
            .count());
    return result;
}

} // namespace uf::platform
