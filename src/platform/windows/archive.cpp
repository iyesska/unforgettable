#include "platform/windows/archive.h"

#include "core/filesystem/path_utils.h"
#include "core/text/localization.h"
#include "platform/windows/shell_icon.h"
#include "platform/windows/win32_error.h"
#include "platform/windows/zip_archive.h"
#include "platform/windows/zip_reader.h"

#include <propsys.h>
#include <propkey.h>
#include <shellapi.h>
#include <shldisp.h>
#include <shlguid.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <chrono>
#include <filesystem>
#include <map>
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

std::vector<std::wstring> split_archive_internal(std::wstring_view path) {
    std::vector<std::wstring> parts;
    std::wstring current;
    for (const wchar_t character : path) {
        if (character == L'\\' || character == L'/') {
            if (!current.empty()) {
                parts.push_back(std::move(current));
                current.clear();
            }
        } else {
            current.push_back(character);
        }
    }
    if (!current.empty()) {
        parts.push_back(std::move(current));
    }
    return parts;
}

std::wstring join_archive_internal(std::wstring_view prefix, std::wstring_view name) {
    if (prefix.empty()) {
        return std::wstring(name);
    }
    std::wstring result(prefix);
    result.push_back(L'/');
    result.append(name);
    return result;
}

/// True when at least one entry lives below `path`, which makes `path` an
/// implicit directory even without its own central-directory record.
bool has_internal_prefix(const ZipReader& reader, const std::wstring& path) {
    if (path.empty()) {
        return true;
    }
    for (const ZipReaderEntry& entry : reader.entries()) {
        if (entry.name.size() <= path.size() || entry.name[path.size()] != L'/') {
            continue;
        }
        if (CompareStringOrdinal(entry.name.c_str(), static_cast<int>(path.size()),
                                 path.c_str(), static_cast<int>(path.size()),
                                 TRUE) == CSTR_EQUAL) {
            return true;
        }
    }
    return false;
}

struct CaseInsensitiveLess {
    bool operator()(const std::wstring& left, const std::wstring& right) const {
        return CompareStringOrdinal(left.c_str(), static_cast<int>(left.size()),
                                    right.c_str(), static_cast<int>(right.size()),
                                    TRUE) == CSTR_LESS_THAN;
    }
};

std::wstring make_nested_archive_temp_path() {
    static std::atomic<unsigned long> counter{ 0 };
    std::error_code code;
    std::filesystem::path directory = std::filesystem::temp_directory_path(code);
    if (code) {
        return {};
    }
    directory /= L"Unforgettable";
    std::filesystem::create_directories(directory, code);
    if (code) {
        return {};
    }
    directory /= L"nested-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                 std::to_wstring(GetTickCount64()) + L"-" +
                 std::to_wstring(counter.fetch_add(1)) + L".zip";
    return directory.wstring();
}

bool stream_entry_to_file(const ZipReader& parent, const ZipReaderEntry& entry,
                          const std::wstring& path, std::wstring& error) {
    HANDLE file = CreateFileW(core::to_extended_path(path).c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_SEQUENTIAL_SCAN,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        error = core::tr(L"The temporary file could not be created.");
        return false;
    }

    DWORD write_error = ERROR_SUCCESS;
    const auto write = [&](const std::uint8_t* data, std::size_t size) {
        std::size_t written = 0;
        while (written < size) {
            const DWORD chunk = static_cast<DWORD>(
                std::min<std::size_t>(size - written, 1024U * 1024U));
            DWORD count = 0;
            if (WriteFile(file, data + written, chunk, &count, nullptr) == FALSE ||
                count == 0) {
                write_error = GetLastError();
                if (write_error == ERROR_SUCCESS) {
                    write_error = ERROR_WRITE_FAULT;
                }
                return false;
            }
            written += count;
        }
        return true;
    };

    std::wstring read_error;
    const bool streamed = parent.stream_entry(entry, write, read_error);
    CloseHandle(file);
    if (!streamed) {
        error = write_error != ERROR_SUCCESS ? format_win32_error(write_error)
                                             : std::move(read_error);
        DeleteFileW(core::to_extended_path(path).c_str());
        return false;
    }
    return true;
}

enum class ZipChainMode { Folder, File };

bool open_nested_archive(const ZipReader& parent, const ZipReaderEntry& entry,
                         std::shared_ptr<const ZipReader>& reader, std::wstring& error) {
    if (entry.method == 0 && (entry.flags & 0x0001U) == 0) {
        reader = parent.open_stored_child(entry, error);
        if (reader != nullptr) {
            return true;
        }
        error.clear();
    }

    // Deflated archives are decompressed to a temporary file. This keeps the
    // memory cost independent of the archive size, and the reader deletes the
    // file when the last reference to it goes away.
    const std::wstring temp_path = make_nested_archive_temp_path();
    if (temp_path.empty()) {
        error = core::tr(L"The temporary file could not be created.");
        return false;
    }
    if (!stream_entry_to_file(parent, entry, temp_path, error)) {
        return false;
    }
    reader = ZipReader::open_file(temp_path, error, true);
    if (reader == nullptr) {
        DeleteFileW(core::to_extended_path(temp_path).c_str());
        return false;
    }
    return true;
}

/// Walks an archive path segment by segment, opening archives nested inside
/// other archives along the way. In File mode the last segment must be a file;
/// in Folder mode a trailing `.zip` file is opened and its root is listed.
bool open_zip_chain(const ArchiveLocation& location, ZipChainMode mode,
                    std::shared_ptr<const ZipReader>& reader, std::wstring& target,
                    bool& nested, std::wstring& error) {
    reader = ZipReader::open_file(location.archive, error);
    if (reader == nullptr) {
        return false;
    }

    nested = false;
    target.clear();
    const std::vector<std::wstring> parts = split_archive_internal(location.internal);
    for (std::size_t index = 0; index < parts.size(); ++index) {
        const bool last = index + 1 == parts.size();
        const std::wstring candidate = join_archive_internal(target, parts[index]);
        const ZipReaderEntry* entry = reader->find_entry(candidate);

        if (last && mode == ZipChainMode::File) {
            if (entry == nullptr || entry->is_directory) {
                error = core::tr(L"This file isn't inside the archive.");
                return false;
            }
            target = entry->name;
            return true;
        }

        if (entry != nullptr && entry->is_directory) {
            target = entry->name;
            if (last) {
                return true;
            }
            continue;
        }

        if (entry == nullptr && has_internal_prefix(*reader, candidate)) {
            target = candidate;
            if (last) {
                return true;
            }
            continue;
        }

        if (entry != nullptr && has_zip_extension(entry->name)) {
            if (!open_nested_archive(*reader, *entry, reader, error)) {
                return false;
            }
            nested = true;
            target.clear();
            if (last) {
                return true;
            }
            continue;
        }

        error = core::tr(L"This folder isn't inside the archive.");
        return false;
    }
    return true;
}

/// Lists the direct children of a folder in an already-open archive.
bool enumerate_zip_folder(const ArchiveLocation& location, std::vector<core::FileEntry>& entries,
                          bool& nested, std::wstring& error,
                          const std::function<bool()>& is_canceled) {
    std::shared_ptr<const ZipReader> reader;
    std::wstring folder;
    if (!open_zip_chain(location, ZipChainMode::Folder, reader, folder, nested, error)) {
        return false;
    }

    const std::wstring root = folder.empty() ? std::wstring{} : folder + L"/";
    std::map<std::wstring, core::FileEntry, CaseInsensitiveLess> children;
    std::size_t checked = 0;
    for (const ZipReaderEntry& item : reader->entries()) {
        if ((++checked & 255U) == 0U && is_canceled && is_canceled()) {
            break;
        }
        if (!root.empty()) {
            if (item.name.size() <= root.size() ||
                CompareStringOrdinal(item.name.c_str(), static_cast<int>(root.size()),
                                     root.c_str(), static_cast<int>(root.size()),
                                     TRUE) != CSTR_EQUAL) {
                continue;
            }
        }

        const std::wstring_view remainder(item.name.data() + root.size(),
                                          item.name.size() - root.size());
        if (remainder.empty()) {
            continue;
        }
        const std::size_t slash = remainder.find(L'/');
        if (slash != std::wstring_view::npos) {
            const std::wstring name(remainder.substr(0, slash));
            auto [position, inserted] = children.try_emplace(name);
            if (inserted) {
                core::FileEntry& directory = position->second;
                directory.name = name;
                directory.is_directory = true;
                directory.attributes = FILE_ATTRIBUTE_DIRECTORY;
                directory.icon_index = -1;
            }
            continue;
        }

        const std::wstring name(remainder);
        if (children.contains(name)) {
            continue;
        }
        core::FileEntry entry;
        entry.name = name;
        entry.is_directory = item.is_directory;
        entry.size = item.is_directory ? 0 : item.size;
        entry.last_write_ticks = item.modified_ticks;
        entry.attributes = item.external_attributes & 0xFFU;
        if (entry.attributes == 0) {
            entry.attributes = FILE_ATTRIBUTE_NORMAL;
        }
        if (entry.is_directory) {
            entry.attributes |= FILE_ATTRIBUTE_DIRECTORY;
            entry.size = 0;
            entry.icon_index = -1;
        }
        children.emplace(name, std::move(entry));
    }

    entries.clear();
    entries.reserve(children.size());
    std::unordered_map<std::wstring, int> file_icons;
    for (auto& [name, entry] : children) {
        if (!entry.is_directory) {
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

struct ResolvedZipItem {
    std::shared_ptr<const ZipReader> reader;
    std::wstring path;
    bool is_directory = false;
};

/// Resolves a path inside an archive without opening the last segment, so both
/// files and folders stored in nested archives can be extracted.
bool resolve_zip_item(const std::wstring& virtual_path, ResolvedZipItem& item,
                      std::wstring& error) {
    const ArchiveLocation location = locate_archive(virtual_path);
    if (!location.valid() || location.internal.empty()) {
        error = core::tr(L"This file isn't inside the archive.");
        return false;
    }

    item.reader = ZipReader::open_file(location.archive, error);
    if (item.reader == nullptr) {
        return false;
    }
    item.path.clear();
    item.is_directory = false;

    const std::vector<std::wstring> parts = split_archive_internal(location.internal);
    for (std::size_t index = 0; index < parts.size(); ++index) {
        const bool last = index + 1 == parts.size();
        const std::wstring candidate = join_archive_internal(item.path, parts[index]);
        const ZipReaderEntry* entry = item.reader->find_entry(candidate);
        if (last) {
            if (entry != nullptr) {
                item.path = entry->name;
                item.is_directory = entry->is_directory;
                return true;
            }
            if (has_internal_prefix(*item.reader, candidate)) {
                item.path = candidate;
                item.is_directory = true;
                return true;
            }
            error = core::tr(L"This file isn't inside the archive.");
            return false;
        }
        if (entry != nullptr && entry->is_directory) {
            item.path = entry->name;
            continue;
        }
        if (entry == nullptr && has_internal_prefix(*item.reader, candidate)) {
            item.path = candidate;
            continue;
        }
        if (entry != nullptr && has_zip_extension(entry->name)) {
            if (!open_nested_archive(*item.reader, *entry, item.reader, error)) {
                return false;
            }
            item.path.clear();
            continue;
        }
        error = core::tr(L"This file isn't inside the archive.");
        return false;
    }
    return true;
}

/// Joins a ZIP-relative path to a destination, rejecting traversal attempts.
std::wstring join_extracted_path(const std::wstring& base, std::wstring_view relative) {
    std::wstring result = base;
    std::size_t start = 0;
    while (start < relative.size()) {
        std::size_t end = relative.find(L'/', start);
        if (end == std::wstring_view::npos) {
            end = relative.size();
        }
        const std::wstring_view part = relative.substr(start, end - start);
        if (!part.empty() && part != L".") {
            if (part == L".." || part.find(L':') != std::wstring_view::npos) {
                return {};
            }
            if (!result.empty() && result.back() != L'\\') {
                result.push_back(L'\\');
            }
            result.append(part);
        }
        start = end + 1;
    }
    return result;
}

HRESULT ensure_directory(const std::wstring& path) {
    if (path.empty()) {
        return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    }
    const DWORD attributes = GetFileAttributesW(core::to_extended_path(path).c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES) {
        return (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0
                   ? S_OK
                   : HRESULT_FROM_WIN32(ERROR_FILE_EXISTS);
    }
    std::error_code code;
    std::filesystem::create_directories(std::filesystem::path(path), code);
    if (code) {
        return HRESULT_FROM_WIN32(ERROR_CANNOT_MAKE);
    }
    return S_OK;
}

HRESULT write_zip_entry(const ZipReader& reader, const ZipReaderEntry& entry,
                        const std::wstring& path, std::wstring& error) {
    const bool stored = entry.method == 0 && (entry.flags & 0x0001U) == 0;
    const std::wstring extended = core::to_extended_path(path);
    if (GetFileAttributesW(extended.c_str()) != INVALID_FILE_ATTRIBUTES) {
        error = core::tr(L"\"{}\" already exists.", { core::file_name(path) });
        return HRESULT_FROM_WIN32(ERROR_FILE_EXISTS);
    }

    HANDLE file = CreateFileW(extended.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return HRESULT_FROM_WIN32(GetLastError());
    }

    HRESULT result = S_OK;
    DWORD write_error = ERROR_SUCCESS;
    const auto write_bytes = [&](const std::uint8_t* data, std::size_t size) {
        std::size_t written = 0;
        while (written < size) {
            const DWORD chunk = static_cast<DWORD>(
                std::min<std::size_t>(size - written, 1024U * 1024U));
            DWORD count = 0;
            if (WriteFile(file, data + written, chunk, &count, nullptr) == FALSE ||
                count == 0) {
                write_error = GetLastError();
                if (write_error == ERROR_SUCCESS) {
                    write_error = ERROR_WRITE_FAULT;
                }
                return false;
            }
            written += count;
        }
        return true;
    };

    if (stored) {
        std::wstring copy_error;
        if (!reader.stream_stored_entry(entry, write_bytes, copy_error)) {
            if (write_error != ERROR_SUCCESS) {
                error = format_win32_error(write_error);
                result = HRESULT_FROM_WIN32(write_error);
            } else {
                error = std::move(copy_error);
                result = HRESULT_FROM_WIN32(ERROR_READ_FAULT);
            }
        }
    } else {
        std::wstring read_error;
        if (!reader.stream_entry(entry, write_bytes, read_error)) {
            if (write_error != ERROR_SUCCESS) {
                error = format_win32_error(write_error);
                result = HRESULT_FROM_WIN32(write_error);
            } else {
                error = std::move(read_error);
                result = HRESULT_FROM_WIN32(ERROR_READ_FAULT);
            }
        }
    }
    if (SUCCEEDED(result) && entry.modified_ticks != 0) {
        ULARGE_INTEGER ticks{};
        ticks.QuadPart = entry.modified_ticks;
        FILETIME modified{ ticks.LowPart, ticks.HighPart };
        SetFileTime(file, nullptr, nullptr, &modified);
    }
    CloseHandle(file);
    if (FAILED(result)) {
        DeleteFileW(extended.c_str());
        if (error.empty()) {
            error = format_hresult(result);
        }
    }
    return result;
}

HRESULT extract_zip_tree(const ZipReader& reader, const std::wstring& folder,
                         const std::wstring& destination, std::wstring& error) {
    HRESULT result = ensure_directory(destination);
    if (FAILED(result)) {
        error = format_hresult(result);
        return result;
    }

    const std::wstring root = folder.empty() ? std::wstring{} : folder + L"/";
    for (const ZipReaderEntry& entry : reader.entries()) {
        std::wstring_view relative;
        if (root.empty()) {
            relative = entry.name;
        } else if (entry.name.size() > root.size() &&
                   CompareStringOrdinal(entry.name.c_str(), static_cast<int>(root.size()),
                                        root.c_str(), static_cast<int>(root.size()),
                                        TRUE) == CSTR_EQUAL) {
            relative = std::wstring_view(entry.name).substr(root.size());
        } else {
            continue;
        }
        if (relative.empty()) {
            continue;
        }

        const std::wstring target = join_extracted_path(destination, relative);
        if (target.empty()) {
            error = core::tr(L"An item in the archive has a path that can't be extracted.");
            return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
        }

        if (entry.is_directory) {
            result = ensure_directory(target);
        } else {
            result = ensure_directory(core::parent_path(target));
            if (SUCCEEDED(result)) {
                result = write_zip_entry(reader, entry, target, error);
            }
        }
        if (FAILED(result)) {
            if (error.empty()) {
                error = format_hresult(result);
            }
            return result;
        }
    }
    return S_OK;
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
    bytes.clear();
    if (max_bytes == 0) {
        return false;
    }
    const ArchiveLocation location = locate_archive(virtual_path);
    if (!location.valid() || location.internal.empty()) {
        return false;
    }

    std::shared_ptr<const ZipReader> reader;
    std::wstring target;
    bool nested = false;
    std::wstring error;
    if (open_zip_chain(location, ZipChainMode::File, reader, target, nested, error)) {
        const ZipReaderEntry* entry = reader->find_entry(target);
        if (entry != nullptr && !entry->is_directory && entry->size <= max_bytes &&
            reader->read_entry(*entry, bytes, max_bytes, error) && !bytes.empty()) {
            return true;
        }
        if (nested) {
            return false;
        }
    } else if (nested) {
        return false;
    }
    return read_archive_stream(virtual_path, max_bytes, bytes);
}

namespace {

bool stream_archive_text(const std::wstring& virtual_path, std::wstring_view query,
                         const std::function<bool()>& is_canceled, bool& matched) {
    matched = false;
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

    core::TextContentScanner scanner(query);
    std::array<char, 64U * 1024U> buffer{};
    bool read_any = false;
    while (!scanner.binary()) {
        if (is_canceled && is_canceled()) {
            return false;
        }
        ULONG read = 0;
        if (FAILED(stream->Read(buffer.data(), static_cast<ULONG>(buffer.size()), &read)) ||
            read == 0) {
            break;
        }
        read_any = true;
        if (scanner.Feed(buffer.data(), read)) {
            matched = true;
            return true;
        }
    }
    if (!read_any) {
        return false;
    }
    matched = scanner.Finish();
    return true;
}

bool archive_text_matches(const std::wstring& virtual_path, std::wstring_view query,
                          const std::function<bool()>& is_canceled) {
    bool matched = false;
    if (stream_archive_text(virtual_path, query, is_canceled, matched)) {
        return matched;
    }
    if (is_canceled && is_canceled()) {
        return false;
    }

    // Nested archives can be opaque to the shell namespace. The in-process
    // reader decompresses the entry through the streaming inflater, so this
    // fallback also uses bounded memory.
    const ArchiveLocation location = locate_archive(virtual_path);
    if (!location.valid() || location.internal.empty()) {
        return false;
    }
    std::shared_ptr<const ZipReader> reader;
    std::wstring target;
    bool nested = false;
    std::wstring error;
    if (!open_zip_chain(location, ZipChainMode::File, reader, target, nested, error)) {
        return false;
    }
    const ZipReaderEntry* entry = reader->find_entry(target);
    if (entry == nullptr || entry->is_directory) {
        return false;
    }

    core::TextContentScanner scanner(query);
    bool found = false;
    const bool streamed = reader->stream_entry(
        *entry,
        [&](const std::uint8_t* data, std::size_t size) {
            if (is_canceled && is_canceled()) {
                return false;
            }
            if (scanner.Feed(reinterpret_cast<const char*>(data), size)) {
                found = true;
                return false;
            }
            return !scanner.binary();
        },
        error);
    if (found) {
        return true;
    }
    if (scanner.binary()) {
        return false;
    }
    return streamed && scanner.Finish();
}

} // namespace

bool is_nested_archive_path(const std::wstring& path) {
    const ArchiveLocation location = locate_archive(path);
    if (!location.valid()) {
        return false;
    }
    const std::vector<std::wstring> parts = split_archive_internal(location.internal);
    if (parts.size() < 2) {
        return false;
    }

    std::wstring error;
    std::shared_ptr<const ZipReader> reader = ZipReader::open_file(location.archive, error);
    if (reader == nullptr) {
        return false;
    }

    std::wstring prefix;
    for (std::size_t index = 0; index + 1 < parts.size(); ++index) {
        const std::wstring candidate = join_archive_internal(prefix, parts[index]);
        const ZipReaderEntry* entry = reader->find_entry(candidate);
        if (entry != nullptr && entry->is_directory) {
            prefix = entry->name;
            continue;
        }
        if (entry == nullptr && has_internal_prefix(*reader, candidate)) {
            prefix = candidate;
            continue;
        }
        if (entry != nullptr && has_zip_extension(entry->name)) {
            return true;
        }
        return false;
    }
    return false;
}

HRESULT extract_nested_archive_items(const std::vector<std::wstring>& items,
                                     const std::wstring& destination, std::wstring& error) {
    error.clear();
    if (items.empty() || destination.empty()) {
        return E_INVALIDARG;
    }
    const DWORD attributes =
        GetFileAttributesW(core::to_extended_path(destination).c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES ||
        (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        error = core::tr(L"The destination folder is no longer there.");
        return HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
    }

    for (const std::wstring& item : items) {
        ResolvedZipItem resolved;
        if (!resolve_zip_item(item, resolved, error)) {
            return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
        }
        std::wstring name;
        const ArchiveLocation location = locate_archive(item);
        if (location.valid() && !location.internal.empty()) {
            const std::vector<std::wstring> parts = split_archive_internal(location.internal);
            if (!parts.empty()) {
                name = parts.back();
            }
        }
        if (name.empty()) {
            error = core::tr(L"The item could not be extracted.");
            return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
        }
        const std::wstring target = core::join_path(destination, name);

        HRESULT result = S_OK;
        if (resolved.is_directory) {
            if (GetFileAttributesW(core::to_extended_path(target).c_str()) !=
                INVALID_FILE_ATTRIBUTES) {
                error = core::tr(L"\"{}\" already exists.", { name });
                return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
            }
            result = extract_zip_tree(*resolved.reader, resolved.path, target, error);
        } else {
            const ZipReaderEntry* entry = resolved.reader->find_entry(resolved.path);
            if (entry == nullptr || entry->is_directory) {
                error = core::tr(L"This file isn't inside the archive.");
                return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
            }
            result = write_zip_entry(*resolved.reader, *entry, target, error);
        }
        if (FAILED(result)) {
            return result;
        }
    }
    return S_OK;
}

HRESULT extract_nested_archive(const std::wstring& archive, const std::wstring& destination,
                               std::wstring& error) {
    error.clear();
    const ArchiveLocation location = locate_archive(archive);
    if (!location.valid()) {
        error = core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP file.");
        return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
    }

    std::shared_ptr<const ZipReader> reader;
    std::wstring root;
    bool nested = false;
    if (!open_zip_chain(location, ZipChainMode::Folder, reader, root, nested, error)) {
        return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }
    return extract_zip_tree(*reader, root, destination, error);
}

namespace {

bool archive_entry_is_file(const std::wstring& virtual_path) {
    ResolvedZipItem item;
    std::wstring error;
    return resolve_zip_item(virtual_path, item, error) && !item.is_directory;
}

std::wstring join_archive_parts(const std::vector<std::wstring>& parts) {
    std::wstring result;
    for (const std::wstring& part : parts) {
        result = join_archive_internal(result, part);
    }
    return result;
}

std::wstring make_mutation_temp_directory() {
    static std::atomic<unsigned long> counter{ 0 };
    std::error_code code;
    std::filesystem::path directory = std::filesystem::temp_directory_path(code);
    if (code) {
        return {};
    }
    directory /= L"Unforgettable";
    directory /= L"mutation-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                 std::to_wstring(GetTickCount64()) + L"-" +
                 std::to_wstring(counter.fetch_add(1));
    std::filesystem::create_directories(directory, code);
    if (code) {
        return {};
    }
    return directory.wstring();
}

using ArchiveMutation =
    std::function<HRESULT(const std::wstring& archive, const std::wstring& internal,
                          std::wstring& error)>;

/// Applies `apply` to the innermost archive that contains `parts`. Every archive
/// stored inside another archive is extracted to a temporary file, mutated and
/// written back, so the same operation works at any nesting depth.
HRESULT mutate_nested_archive(const std::wstring& real_archive,
                              const std::vector<std::wstring>& parts, bool include_last,
                              const ArchiveMutation& apply, std::wstring& error) {
    const std::size_t limit =
        include_last || parts.empty() ? parts.size() : parts.size() - 1;
    std::wstring prefix;
    std::size_t boundary = SIZE_MAX;
    for (std::size_t index = 0; index < limit; ++index) {
        prefix = join_archive_internal(prefix, parts[index]);
        if (!has_zip_extension(parts[index])) {
            continue;
        }
        if (archive_entry_is_file(core::join_path(real_archive, prefix))) {
            boundary = index;
            break;
        }
    }

    if (boundary == SIZE_MAX) {
        return apply(real_archive, join_archive_parts(parts), error);
    }

    const std::wstring temp_directory = make_mutation_temp_directory();
    if (temp_directory.empty()) {
        error = core::tr(L"The temporary folder could not be created.");
        return HRESULT_FROM_WIN32(ERROR_CANNOT_MAKE);
    }

    const std::wstring container = core::join_path(real_archive, prefix);
    HRESULT result = extract_nested_archive_items({ container }, temp_directory, error);
    if (SUCCEEDED(result)) {
        const std::wstring extracted = core::join_path(temp_directory, parts[boundary]);
        const std::vector<std::wstring> rest(parts.begin() + boundary + 1, parts.end());
        result = mutate_nested_archive(extracted, rest, include_last, apply, error);
        if (SUCCEEDED(result)) {
            result = replace_zip_entry(real_archive, prefix, extracted);
            if (FAILED(result) && error.empty()) {
                error = format_hresult(result);
            }
        }
    }

    std::error_code code;
    std::filesystem::remove_all(temp_directory, code);
    return result;
}

std::wstring renamed_internal_path(const std::wstring& internal,
                                   const std::wstring& new_name) {
    const std::vector<std::wstring> parts = split_archive_internal(internal);
    if (parts.empty()) {
        return new_name;
    }
    std::wstring parent;
    for (std::size_t index = 0; index + 1 < parts.size(); ++index) {
        parent = join_archive_internal(parent, parts[index]);
    }
    return join_archive_internal(parent, new_name);
}

} // namespace

HRESULT archive_rename_item(const std::wstring& virtual_path, const std::wstring& new_name,
                            std::wstring& error) {
    error.clear();
    if (virtual_path.empty() || new_name.empty()) {
        error = core::tr(L"The item could not be renamed.");
        return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    }
    const ArchiveLocation location = locate_archive(virtual_path);
    const std::wstring parent = core::parent_path(virtual_path);
    const std::wstring old_name = core::file_name(virtual_path);
    if (!location.valid() || location.internal.empty() || parent.empty() || old_name.empty()) {
        error = core::tr(L"The item could not be renamed.");
        return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    }
    if (old_name == new_name) {
        return S_OK;
    }

    std::vector<core::FileEntry> entries;
    std::wstring enumerate_error;
    if (!enumerate_archive(parent, entries, enumerate_error)) {
        error = enumerate_error.empty()
                    ? core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP "
                               L"file.")
                    : std::move(enumerate_error);
        return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }

    bool old_found = false;
    for (const core::FileEntry& entry : entries) {
        if (same_name(entry.name, old_name)) {
            old_found = true;
        } else if (same_name(entry.name, new_name)) {
            error = core::tr(L"\"{}\" already exists.", { new_name });
            return HRESULT_FROM_WIN32(ERROR_FILE_EXISTS);
        }
    }
    if (!old_found) {
        error = core::tr(L"The item is no longer there.");
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }

    const std::vector<std::wstring> parts = split_archive_internal(location.internal);
    return mutate_nested_archive(
        location.archive, parts, false,
        [&](const std::wstring& archive, const std::wstring& internal,
            std::wstring& mutate_error) {
            const HRESULT result =
                rename_zip_entry(archive, internal, renamed_internal_path(internal, new_name));
            if (FAILED(result)) {
                mutate_error = format_hresult(result);
            }
            return result;
        },
        error);
}

HRESULT archive_delete_items(const std::vector<std::wstring>& paths, std::wstring& error) {
    error.clear();
    if (paths.empty()) {
        error = core::tr(L"There are no items to process.");
        return E_INVALIDARG;
    }

    struct Group {
        std::wstring archive;
        std::vector<std::wstring> names;
    };
    std::vector<Group> groups;
    std::vector<std::wstring> nested;
    for (const std::wstring& path : paths) {
        const ArchiveLocation location = locate_archive(path);
        if (!location.valid() || location.internal.empty()) {
            error = core::tr(L"The item could not be deleted.");
            return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
        }
        if (is_nested_archive_path(path)) {
            nested.push_back(path);
            continue;
        }
        const auto found =
            std::find_if(groups.begin(), groups.end(), [&](const Group& group) {
                return core::paths_equal(group.archive, location.archive);
            });
        if (found == groups.end()) {
            groups.push_back({ location.archive, { location.internal } });
        } else {
            found->names.push_back(location.internal);
        }
    }

    for (const std::wstring& path : nested) {
        const ArchiveLocation location = locate_archive(path);
        const std::vector<std::wstring> parts = split_archive_internal(location.internal);
        const HRESULT result = mutate_nested_archive(
            location.archive, parts, false,
            [](const std::wstring& archive, const std::wstring& internal,
               std::wstring& mutate_error) {
                const HRESULT removed = remove_zip_entries(archive, { internal });
                if (FAILED(removed)) {
                    mutate_error = format_hresult(removed);
                }
                return removed;
            },
            error);
        if (FAILED(result)) {
            return result;
        }
    }

    for (const Group& group : groups) {
        const HRESULT result = remove_zip_entries(group.archive, group.names);
        if (FAILED(result)) {
            error = format_hresult(result);
            return result;
        }
    }
    return S_OK;
}

HRESULT archive_paste_items(const std::wstring& virtual_folder,
                            const std::vector<std::wstring>& paths, std::wstring& error) {
    error.clear();
    if (virtual_folder.empty()) {
        error = core::tr(L"The archive path is empty.");
        return E_INVALIDARG;
    }
    if (paths.empty()) {
        error = core::tr(L"There are no items to process.");
        return E_INVALIDARG;
    }
    const ArchiveLocation location = locate_archive(virtual_folder);
    if (!location.valid()) {
        error = core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP file.");
        return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
    }

    const std::vector<std::wstring> parts =
        location.internal.empty() ? std::vector<std::wstring>{}
                                  : split_archive_internal(location.internal);
    return mutate_nested_archive(
        location.archive, parts, true,
        [&](const std::wstring& archive, const std::wstring& internal,
            std::wstring& mutate_error) {
            std::wstring folder = archive;
            if (!internal.empty()) {
                folder = core::join_path(folder, internal);
            }
            const HRESULT result = copy_into_archive(folder, paths);
            if (FAILED(result)) {
                mutate_error = format_hresult(result);
            }
            return result;
        },
        error);
}

HRESULT archive_create_item(const std::wstring& virtual_folder, const std::wstring& name,
                            bool directory, std::wstring& error) {
    error.clear();
    if (virtual_folder.empty() || name.empty() || name == L"." || name == L".." ||
        name.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos) {
        error = core::tr(L"The item could not be created.");
        return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    }
    const ArchiveLocation location = locate_archive(virtual_folder);
    if (!location.valid()) {
        error = core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP file.");
        return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
    }

    std::vector<core::FileEntry> entries;
    std::wstring enumerate_error;
    if (!enumerate_archive(virtual_folder, entries, enumerate_error)) {
        error = enumerate_error.empty()
                    ? core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP "
                               L"file.")
                    : std::move(enumerate_error);
        return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }
    for (const core::FileEntry& entry : entries) {
        if (same_name(entry.name, name)) {
            error = core::tr(L"\"{}\" already exists.", { name });
            return HRESULT_FROM_WIN32(ERROR_FILE_EXISTS);
        }
    }

    const std::vector<std::wstring> parts = split_archive_internal(location.internal);
    return mutate_nested_archive(
        location.archive, parts, true,
        [&](const std::wstring& archive, const std::wstring& internal,
            std::wstring& mutate_error) {
            const std::wstring entry = join_archive_internal(internal, name);
            const HRESULT result = add_zip_entry(archive, entry, L"", directory);
            if (FAILED(result) && mutate_error.empty()) {
                mutate_error = format_hresult(result);
            }
            return result;
        },
        error);
}

HRESULT archive_update_item_content(const std::wstring& virtual_path,
                                    const std::wstring& source_file, std::wstring& error) {
    error.clear();
    if (virtual_path.empty() || source_file.empty()) {
        error = core::tr(L"The item could not be saved into the archive.");
        return E_INVALIDARG;
    }
    if (GetFileAttributesW(core::to_extended_path(source_file).c_str()) ==
        INVALID_FILE_ATTRIBUTES) {
        error = core::tr(L"The item is no longer there.");
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }

    const ArchiveLocation location = locate_archive(virtual_path);
    if (!location.valid() || location.internal.empty()) {
        error = core::tr(L"This file isn't inside the archive.");
        return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    }
    if (!archive_entry_is_file(virtual_path)) {
        error = core::tr(L"This file isn't inside the archive.");
        return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }

    const std::vector<std::wstring> parts = split_archive_internal(location.internal);
    return mutate_nested_archive(
        location.archive, parts, false,
        [&](const std::wstring& archive, const std::wstring& internal,
            std::wstring& mutate_error) {
            const HRESULT result = replace_zip_entry(archive, internal, source_file);
            if (FAILED(result)) {
                mutate_error = result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)
                                   ? core::tr(L"The item is no longer there.")
                                   : format_hresult(result);
            }
            return result;
        },
        error);
}

HRESULT create_zip_from_items(const std::wstring& archive_path,
                              const std::vector<std::wstring>& paths, std::wstring& error) {
    error.clear();
    if (archive_path.empty() || paths.empty()) {
        error = core::tr(L"There are no items to process.");
        return E_INVALIDARG;
    }

    for (const std::wstring& path : paths) {
        if (path.empty()) {
            error = core::tr(L"The item could not be compressed.");
            return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
        }
        const ArchiveLocation location = locate_archive(path);
        if (location.valid() && !location.internal.empty()) {
            error = core::tr(L"Archive items can't be compressed directly.");
            return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        }
        if (GetFileAttributesW(core::to_extended_path(path).c_str()) ==
            INVALID_FILE_ATTRIBUTES) {
            error = core::tr(L"The item is no longer there.");
            return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        }
    }

    HRESULT result = create_empty_zip(archive_path);
    if (FAILED(result)) {
        if (result == HRESULT_FROM_WIN32(ERROR_FILE_EXISTS)) {
            error = core::tr(L"\"{}\" already exists.", { core::file_name(archive_path) });
        } else {
            error = format_hresult(result);
        }
        return result;
    }

    // The Windows shell only creates a ZIP structure inside a zero-byte file.
    // Leaving the empty archive header in place makes CopyHere silently do
    // nothing, so truncate the placeholder before handing it to the shell.
    HANDLE stub = CreateFileW(core::to_extended_path(archive_path).c_str(), GENERIC_WRITE, 0,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (stub == INVALID_HANDLE_VALUE || SetEndOfFile(stub) == FALSE) {
        const DWORD truncate_error = GetLastError();
        if (stub != INVALID_HANDLE_VALUE) {
            CloseHandle(stub);
        }
        DeleteFileW(core::to_extended_path(archive_path).c_str());
        const DWORD reported = truncate_error == ERROR_SUCCESS ? ERROR_WRITE_FAULT : truncate_error;
        error = format_win32_error(reported);
        return HRESULT_FROM_WIN32(reported);
    }
    CloseHandle(stub);

    result = copy_into_archive(archive_path, paths);
    if (FAILED(result)) {
        DeleteFileW(core::to_extended_path(archive_path).c_str());
        if (error.empty()) {
            error = format_hresult(result);
        }
    }
    return result;
}

HRESULT archive_compress_items(const std::wstring& virtual_folder,
                               const std::vector<std::wstring>& items,
                               const std::wstring& archive_name, std::wstring& error) {
    error.clear();
    if (virtual_folder.empty() || items.empty() || archive_name.empty()) {
        error = core::tr(L"There are no items to process.");
        return E_INVALIDARG;
    }
    if (archive_name == L"." || archive_name == L".." ||
        archive_name.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos) {
        error = core::tr(L"The item could not be created.");
        return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    }
    if (!locate_archive(virtual_folder).valid()) {
        error = core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP file.");
        return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
    }

    std::vector<core::FileEntry> entries;
    std::wstring enumerate_error;
    if (!enumerate_archive(virtual_folder, entries, enumerate_error)) {
        error = enumerate_error.empty()
                    ? core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP "
                               L"file.")
                    : std::move(enumerate_error);
        return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }
    for (const core::FileEntry& entry : entries) {
        if (same_name(entry.name, archive_name)) {
            error = core::tr(L"\"{}\" already exists.", { archive_name });
            return HRESULT_FROM_WIN32(ERROR_FILE_EXISTS);
        }
    }

    const std::wstring directory = make_mutation_temp_directory();
    if (directory.empty()) {
        error = core::tr(L"The temporary folder could not be created.");
        return HRESULT_FROM_WIN32(ERROR_CANNOT_MAKE);
    }

    HRESULT result = extract_nested_archive_items(items, directory, error);
    if (SUCCEEDED(result)) {
        std::vector<std::wstring> extracted;
        extracted.reserve(items.size());
        for (const std::wstring& item : items) {
            const std::wstring name = core::file_name(item);
            if (name.empty()) {
                error = core::tr(L"The item could not be compressed.");
                result = HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
                break;
            }
            extracted.push_back(core::join_path(directory, name));
        }
        if (SUCCEEDED(result)) {
            const std::wstring archive = core::join_path(directory, archive_name);
            result = create_zip_from_items(archive, extracted, error);
            if (SUCCEEDED(result)) {
                result = archive_paste_items(virtual_folder, { archive }, error);
            }
        }
    }

    std::error_code code;
    std::filesystem::remove_all(directory, code);
    return result;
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

bool is_zip_archive_path(const std::wstring& path) {
    return has_zip_extension(core::file_name(path)) && locate_archive(path).valid();
}

bool enumerate_archive_shell(const std::wstring& virtual_path,
                             std::vector<core::FileEntry>& entries, std::wstring& error,
                             const std::function<bool()>& is_canceled) {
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

bool enumerate_archive(const std::wstring& virtual_path, std::vector<core::FileEntry>& entries,
                       std::wstring& error, const std::function<bool()>& is_canceled) {
    entries.clear();
    error.clear();
    if (virtual_path.empty()) {
        error = core::tr(L"The archive path is empty.");
        return false;
    }

    const ArchiveLocation location = locate_archive(virtual_path);
    if (!location.valid()) {
        error = core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP file.");
        return false;
    }

    std::wstring zip_error;
    bool nested = false;
    std::vector<core::FileEntry> zip_entries;
    if (enumerate_zip_folder(location, zip_entries, nested, zip_error, is_canceled)) {
        entries = std::move(zip_entries);
        return true;
    }
    if (is_canceled && is_canceled()) {
        return true;
    }
    if (nested) {
        error = std::move(zip_error);
        return false;
    }

    if (enumerate_archive_shell(virtual_path, entries, error, is_canceled)) {
        return true;
    }
    if (!zip_error.empty()) {
        error = std::move(zip_error);
    }
    return false;
}

core::DirectorySize calculate_archive_directory_size(
    const std::wstring& virtual_root, const std::function<bool()>& is_canceled) {
    core::DirectorySize total;
    if (virtual_root.empty() || !locate_archive(virtual_root).valid()) {
        total.error_code = ERROR_PATH_NOT_FOUND;
        return total;
    }

    std::vector<std::wstring> pending;
    pending.push_back(virtual_root);
    bool root_opened = false;

    while (!pending.empty()) {
        if (is_canceled && is_canceled()) {
            total.canceled = true;
            return total;
        }

        std::wstring directory = std::move(pending.back());
        pending.pop_back();

        std::vector<core::FileEntry> entries;
        std::wstring error;
        if (!enumerate_archive(directory, entries, error, is_canceled)) {
            if (is_canceled && is_canceled()) {
                total.canceled = true;
                return total;
            }
            if (!root_opened) {
                total.error_code = ERROR_READ_FAULT;
                return total;
            }
            continue;
        }
        root_opened = true;

        for (const core::FileEntry& entry : entries) {
            if (entry.is_directory) {
                ++total.directory_count;
                pending.push_back(core::join_path(directory, entry.name));
            } else {
                ++total.file_count;
                total.bytes += entry.size;
            }
        }
    }

    return total;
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

    while (!pending.empty() && !result.canceled) {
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
            if (!matched && search_contents && !is_directory && entry.size > 0 &&
                core::LooksLikeTextFileName(name)) {
                matched = archive_text_matches(core::join_path(directory.virtual_path, name),
                                               query, is_canceled);
                if (is_canceled && is_canceled()) {
                    result.canceled = true;
                    break;
                }
            }
            if (matched) {
                entry.name = relative;
                result.entries.push_back(std::move(entry));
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
    if (is_nested_archive_path(virtual_folder)) {
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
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

    const auto entry_present = [](const std::vector<core::FileEntry>& current,
                                  const ExpectedArchiveItem& item) {
        for (const core::FileEntry& entry : current) {
            if (!same_name(entry.name, item.name)) {
                continue;
            }
            return item.is_directory || !item.size_known || entry.size == item.size;
        }
        return false;
    };

    for (std::size_t index = 0; index < paths.size(); ++index) {
        VARIANT item_argument;
        VariantInit(&item_argument);
        item_argument.vt = VT_BSTR;
        item_argument.bstrVal = SysAllocString(paths[index].c_str());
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

        // CopyHere is asynchronous. Adding a second item before the first one
        // has initialized a fresh archive makes the shell drop it, so wait for
        // each item before starting the next copy. Large items keep the archive
        // growing, so progress resets the timeout instead of capping the total
        // time at a fixed value.
        ArchiveStamp last_stamp = archive_stamp(location.archive);
        auto last_progress = std::chrono::steady_clock::now();
        bool copied = false;
        while (std::chrono::steady_clock::now() - last_progress <
               std::chrono::seconds(300)) {
            pump_pending_messages();
            std::vector<core::FileEntry> current;
            std::wstring current_error;
            if (enumerate_archive(virtual_folder, current, current_error) &&
                entry_present(current, expected[index])) {
                copied = true;
                break;
            }
            const ArchiveStamp stamp = archive_stamp(location.archive);
            if (!(stamp == last_stamp)) {
                last_stamp = stamp;
                last_progress = std::chrono::steady_clock::now();
            }
            Sleep(100);
        }
        if (!copied) {
            VariantClear(&options);
            return HRESULT_FROM_WIN32(WAIT_TIMEOUT);
        }
    }
    VariantClear(&options);

    ArchiveStamp previous_stamp{};
    auto last_progress = std::chrono::steady_clock::now();
    int stable_checks = 0;
    while (std::chrono::steady_clock::now() - last_progress <
           std::chrono::seconds(300)) {
        pump_pending_messages();

        bool complete = true;
        std::vector<core::FileEntry> current;
        std::wstring current_error;
        if (!enumerate_archive(virtual_folder, current, current_error)) {
            complete = false;
        } else {
            for (const ExpectedArchiveItem& item : expected) {
                if (!entry_present(current, item)) {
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
        if (!(stamp == previous_stamp)) {
            last_progress = std::chrono::steady_clock::now();
        }
        previous_stamp = stamp;
        Sleep(200);
    }

    return HRESULT_FROM_WIN32(WAIT_TIMEOUT);
}

} // namespace uf::platform
