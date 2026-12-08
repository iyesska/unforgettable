#include "platform/windows/archive.h"

#include "core/filesystem/path_utils.h"
#include "core/text/localization.h"
#include "platform/windows/shell_icon.h"

#include <propsys.h>
#include <propkey.h>
#include <shellapi.h>
#include <shldisp.h>
#include <shlguid.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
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

bool same_name(std::wstring_view left, std::wstring_view right) {
    if (left.size() != right.size()) {
        return false;
    }
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()), right.data(),
                                static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

struct ArchiveStamp {
    ULONGLONG size = 0;
    ULONGLONG write_ticks = 0;

    [[nodiscard]] bool operator==(const ArchiveStamp&) const = default;
};

ArchiveStamp archive_stamp(const std::wstring& archive) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (GetFileAttributesExW(core::to_extended_path(archive).c_str(), GetFileExInfoStandard,
                             &data) == FALSE) {
        return {};
    }
    ULARGE_INTEGER size{};
    size.LowPart = data.nFileSizeLow;
    size.HighPart = data.nFileSizeHigh;
    ULARGE_INTEGER write{};
    write.LowPart = data.ftLastWriteTime.dwLowDateTime;
    write.HighPart = data.ftLastWriteTime.dwHighDateTime;
    return { size.QuadPart, write.QuadPart };
}

bool read_archive_stream(const std::wstring& virtual_path, std::size_t max_bytes,
                         std::vector<std::uint8_t>& bytes) {
    bytes.clear();
    if (max_bytes == 0) {
        return false;
    }
    ComPtr<IShellItem> item;
    if (FAILED(SHCreateItemFromParsingName(virtual_path.c_str(), nullptr,
                                           IID_PPV_ARGS(item.GetAddressOf()))) ||
        item == nullptr) {
        return false;
    }

    ComPtr<IStream> stream;
    if (FAILED(item->BindToHandler(nullptr, BHID_Stream,
                                   IID_PPV_ARGS(stream.GetAddressOf()))) ||
        stream == nullptr) {
        return false;
    }

    std::size_t read_size = max_bytes;
    STATSTG stat{};
    if (SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME))) {
        if (stat.cbSize.QuadPart == 0 ||
            stat.cbSize.QuadPart > static_cast<ULONGLONG>(max_bytes)) {
            return false;
        }
        read_size = static_cast<std::size_t>(stat.cbSize.QuadPart);
    }

    bytes.resize(read_size);
    std::size_t total = 0;
    while (total < bytes.size()) {
        ULONG read = 0;
        const ULONG request = static_cast<ULONG>(
            std::min<std::size_t>(bytes.size() - total, 64U * 1024U));
        if (FAILED(stream->Read(bytes.data() + total, request, &read)) || read == 0) {
            break;
        }
        total += read;
    }
    bytes.resize(total);
    return !bytes.empty();
}

bool read_archive_text(const std::wstring& virtual_path, std::vector<char>& bytes) {
    std::vector<std::uint8_t> data;
    if (!read_archive_stream(virtual_path, core::kMaxContentBytes, data)) {
        bytes.clear();
        return false;
    }
    const char* start = reinterpret_cast<const char*>(data.data());
    bytes.assign(start, start + data.size());
    return true;
}

void pump_pending_messages() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != FALSE) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

struct ExpectedArchiveItem {
    std::wstring name;
    std::uint64_t size = 0;
    bool is_directory = false;
    bool size_known = false;
};

} // namespace

bool read_archive_bytes(const std::wstring& virtual_path, std::size_t max_bytes,
                        std::vector<std::uint8_t>& bytes) {
    return read_archive_stream(virtual_path, max_bytes, bytes);
}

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
    const bool search_contents =
        options.search_contents && query.find_first_of(L"\\/") == std::wstring::npos;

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
            bool matched = core::MatchesSearchQuery(name, relative, query);
            if (!matched && search_contents && !is_directory &&
                (entry.size == 0 || entry.size <= core::kMaxContentBytes) &&
                core::LooksLikeTextFileName(name)) {
                std::vector<char> bytes;
                if (read_archive_text(core::join_path(directory.virtual_path, name), bytes)) {
                    matched = core::TextContentMatches(bytes, query);
                }
                if (is_canceled && is_canceled()) {
                    result.canceled = true;
                    break;
                }
            }
            if (matched) {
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

HRESULT copy_into_archive(const std::wstring& virtual_folder,
                          const std::vector<std::wstring>& paths) {
    if (virtual_folder.empty() || paths.empty()) {
        return E_INVALIDARG;
    }

    const ArchiveLocation location = locate_archive(virtual_folder);
    if (!location.valid()) {
        return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
    }

    std::vector<core::FileEntry> existing;
    std::wstring enumerate_error;
    if (!enumerate_archive(virtual_folder, existing, enumerate_error)) {
        return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }

    std::vector<ExpectedArchiveItem> expected;
    expected.reserve(paths.size());
    for (const std::wstring& path : paths) {
        const std::wstring extended = core::to_extended_path(path);
        const DWORD attributes = GetFileAttributesW(extended.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        }

        ExpectedArchiveItem item;
        item.name = core::file_name(path);
        item.is_directory = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (item.name.empty()) {
            return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
        }

        if (!item.is_directory) {
            WIN32_FILE_ATTRIBUTE_DATA data{};
            if (GetFileAttributesExW(extended.c_str(), GetFileExInfoStandard, &data) != FALSE) {
                ULARGE_INTEGER size{};
                size.LowPart = data.nFileSizeLow;
                size.HighPart = data.nFileSizeHigh;
                item.size = size.QuadPart;
                item.size_known = true;
            }
        }

        for (const core::FileEntry& entry : existing) {
            if (same_name(entry.name, item.name)) {
                return HRESULT_FROM_WIN32(ERROR_FILE_EXISTS);
            }
        }
        for (const ExpectedArchiveItem& planned : expected) {
            if (same_name(planned.name, item.name)) {
                return HRESULT_FROM_WIN32(ERROR_FILE_EXISTS);
            }
        }
        expected.push_back(std::move(item));
    }

    ComPtr<IShellDispatch> shell;
    HRESULT result = CoCreateInstance(CLSID_Shell, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(shell.GetAddressOf()));
    if (FAILED(result) || shell == nullptr) {
        return FAILED(result) ? result : E_FAIL;
    }

    VARIANT folder_argument;
    VariantInit(&folder_argument);
    folder_argument.vt = VT_BSTR;
    folder_argument.bstrVal = SysAllocString(virtual_folder.c_str());
    if (folder_argument.bstrVal == nullptr) {
        VariantClear(&folder_argument);
        return E_OUTOFMEMORY;
    }

    ComPtr<Folder> folder;
    result = shell->NameSpace(folder_argument, folder.GetAddressOf());
    VariantClear(&folder_argument);
    if (FAILED(result) || folder == nullptr) {
        return FAILED(result) ? result : HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }

    VARIANT options;
    VariantInit(&options);
    options.vt = VT_I4;
    options.lVal = FOF_SILENT | FOF_NOCONFIRMATION | FOF_NOCONFIRMMKDIR | FOF_NOERRORUI;

    for (const std::wstring& path : paths) {
        VARIANT item_argument;
        VariantInit(&item_argument);
        item_argument.vt = VT_BSTR;
        item_argument.bstrVal = SysAllocString(path.c_str());
        if (item_argument.bstrVal == nullptr) {
            VariantClear(&item_argument);
            VariantClear(&options);
            return E_OUTOFMEMORY;
        }
        result = folder->CopyHere(item_argument, options);
        VariantClear(&item_argument);
        if (FAILED(result)) {
            VariantClear(&options);
            return result;
        }
    }
    VariantClear(&options);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    ArchiveStamp previous_stamp{};
    int stable_checks = 0;
    while (std::chrono::steady_clock::now() < deadline) {
        pump_pending_messages();

        bool complete = true;
        std::vector<core::FileEntry> current;
        std::wstring current_error;
        if (!enumerate_archive(virtual_folder, current, current_error)) {
            complete = false;
        } else {
            for (const ExpectedArchiveItem& item : expected) {
                bool found = false;
                for (const core::FileEntry& entry : current) {
                    if (!same_name(entry.name, item.name)) {
                        continue;
                    }
                    found = true;
                    if (!item.is_directory && item.size_known && entry.size != item.size) {
                        found = false;
                    }
                    break;
                }
                if (!found) {
                    complete = false;
                    break;
                }
            }
        }

        const ArchiveStamp stamp = archive_stamp(location.archive);
        if (complete && stamp == previous_stamp) {
            if (++stable_checks >= 10) {
                return S_OK;
            }
        } else {
            stable_checks = 0;
        }
        previous_stamp = stamp;
        Sleep(200);
    }

    return HRESULT_FROM_WIN32(WAIT_TIMEOUT);
}

} // namespace uf::platform
