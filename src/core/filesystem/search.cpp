#include "core/filesystem/search.h"

#include "core/filesystem/filter.h"
#include "core/filesystem/path_utils.h"
#include "core/text/localization.h"
#include "platform/windows/shell_icon.h"
#include "platform/windows/win32_error.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

namespace uf::core {
namespace {

constexpr std::wstring_view kTextExtensions[] = {
    L".txt",     L".md",    L".markdown", L".mdx",    L".log",   L".csv",
    L".tsv",     L".json",  L".jsonl",    L".xml",    L".html",  L".htm",
    L".css",     L".scss",  L".js",       L".mjs",    L".cjs",   L".jsx",
    L".ts",      L".tsx",   L".vue",      L".svelte", L".c",     L".h",
    L".hpp",     L".cpp",   L".cc",       L".cxx",    L".cs",    L".java",
    L".kt",      L".py",    L".rb",       L".php",    L".go",    L".rs",
    L".swift",   L".sql",   L".ini",      L".toml",   L".yaml",  L".yml",
    L".ps1",     L".bat",   L".cmd",      L".sh",     L".properties",
    L".gradle",  L".cmake", L".conf",     L".config", L".env",   L".editorconfig",
    L".gitignore", L".gitattributes", L".svg"
};

constexpr std::wstring_view kTextNames[] = {
    L"makefile", L"license", L"readme", L"changelog", L"dockerfile", L"copying"
};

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

struct FileHandle {
    HANDLE value = INVALID_HANDLE_VALUE;
    ~FileHandle() {
        if (value != INVALID_HANDLE_VALUE) {
            CloseHandle(value);
        }
    }
    FileHandle(const FileHandle&) = delete;
    FileHandle& operator=(const FileHandle&) = delete;
    FileHandle() = default;
};

struct PendingDirectory {
    std::wstring full_path;
    std::wstring relative_path;
};

std::uint64_t filetime_to_ticks(const FILETIME& value) {
    ULARGE_INTEGER ticks{};
    ticks.LowPart = value.dwLowDateTime;
    ticks.HighPart = value.dwHighDateTime;
    return ticks.QuadPart;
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

bool excluded(const WIN32_FIND_DATAW& data, const SearchOptions& options) {
    if (!options.include_hidden && (data.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != 0) {
        return true;
    }
    if (!options.include_system && (data.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM) != 0) {
        return true;
    }
    return false;
}

std::wstring ascii_lower(std::wstring_view value) {
    std::wstring lowered(value);
    for (wchar_t& character : lowered) {
        if (character >= L'A' && character <= L'Z') {
            character = static_cast<wchar_t>(character - L'A' + L'a');
        }
    }
    return lowered;
}

bool looks_like_text(std::wstring_view name) {
    const std::wstring lowered = ascii_lower(name);
    const std::size_t dot = lowered.find_last_of(L'.');
    if (dot != std::wstring::npos && dot + 1 < lowered.size()) {
        const std::wstring_view extension(lowered.data() + dot, lowered.size() - dot);
        for (const std::wstring_view candidate : kTextExtensions) {
            if (extension == candidate) {
                return true;
            }
        }
    }
    for (const std::wstring_view candidate : kTextNames) {
        if (lowered == candidate) {
            return true;
        }
    }
    return false;
}

bool decode_text(const std::vector<char>& bytes, std::wstring& text) {
    if (bytes.empty()) {
        return false;
    }
    const unsigned char* data = reinterpret_cast<const unsigned char*>(bytes.data());
    const std::size_t size = bytes.size();

    const auto decode_utf16 = [&](bool big_endian, std::size_t offset) {
        if (size <= offset || ((size - offset) % 2U) != 0U) {
            return false;
        }
        const std::size_t count = (size - offset) / 2U;
        text.resize(count);
        for (std::size_t index = 0; index < count; ++index) {
            const unsigned char first = data[offset + index * 2U];
            const unsigned char second = data[offset + index * 2U + 1U];
            const std::uint16_t unit = big_endian
                                           ? static_cast<std::uint16_t>((first << 8U) | second)
                                           : static_cast<std::uint16_t>((second << 8U) | first);
            text[index] = static_cast<wchar_t>(unit);
        }
        return true;
    };

    if (size >= 2U && data[0] == 0xFFU && data[1] == 0xFEU) {
        return decode_utf16(false, 2U);
    }
    if (size >= 2U && data[0] == 0xFEU && data[1] == 0xFFU) {
        return decode_utf16(true, 2U);
    }

    std::size_t offset = 0;
    if (size >= 3U && data[0] == 0xEFU && data[1] == 0xBBU && data[2] == 0xBFU) {
        offset = 3U;
    }
    if (offset >= size || std::memchr(data + offset, 0, size - offset) != nullptr) {
        return false;
    }

    const int byte_count = static_cast<int>(size - offset);
    int wide_count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                         reinterpret_cast<LPCCH>(data + offset), byte_count, nullptr,
                                         0);
    UINT code_page = CP_UTF8;
    if (wide_count <= 0) {
        code_page = CP_ACP;
        wide_count = MultiByteToWideChar(code_page, 0, reinterpret_cast<LPCCH>(data + offset),
                                         byte_count, nullptr, 0);
    }
    if (wide_count <= 0) {
        return false;
    }
    text.resize(static_cast<std::size_t>(wide_count));
    return MultiByteToWideChar(code_page, 0, reinterpret_cast<LPCCH>(data + offset), byte_count,
                               text.data(), wide_count) == wide_count;
}

bool content_matches(const std::wstring& path, std::wstring_view query) {
    FileHandle file;
    file.value = CreateFileW(to_extended_path(path).c_str(), GENERIC_READ,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                             OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file.value == INVALID_HANDLE_VALUE) {
        return false;
    }

    LARGE_INTEGER size{};
    if (GetFileSizeEx(file.value, &size) == FALSE || size.QuadPart <= 0 ||
        static_cast<std::uint64_t>(size.QuadPart) > kMaxContentBytes) {
        return false;
    }

    std::vector<char> bytes(static_cast<std::size_t>(size.QuadPart));
    std::size_t total = 0;
    while (total < bytes.size()) {
        const DWORD request =
            static_cast<DWORD>(std::min<std::size_t>(bytes.size() - total, 1024U * 1024U));
        DWORD read = 0;
        if (ReadFile(file.value, bytes.data() + total, request, &read, nullptr) == FALSE ||
            read == 0) {
            break;
        }
        total += read;
    }
    if (total < bytes.size()) {
        bytes.resize(total);
    }
    if (bytes.empty()) {
        return false;
    }

    return TextContentMatches(bytes, query);
}

bool has_multiple_terms(std::wstring_view query) {
    bool seen_term = false;
    bool in_term = false;
    for (const wchar_t character : query) {
        const bool space = character == L' ' || character == L'\t' || character == L'\r' ||
                           character == L'\n';
        if (space) {
            in_term = false;
        } else {
            if (!in_term && seen_term) {
                return true;
            }
            seen_term = true;
            in_term = true;
        }
    }
    return false;
}

bool has_path_separator(std::wstring_view query) {
    return query.find_first_of(L"\\/") != std::wstring_view::npos;
}

bool matches_query(std::wstring_view name, std::wstring_view relative, std::wstring_view query,
                   bool match_relative) {
    if (matches_filter(name, query)) {
        return true;
    }
    return match_relative && matches_filter(relative, query);
}

bool matches_query(std::wstring_view name, std::wstring_view relative, std::wstring_view query) {
    return matches_query(name, relative, query,
                         has_multiple_terms(query) || has_path_separator(query));
}

} // namespace

bool MatchesSearchQuery(std::wstring_view name, std::wstring_view relative,
                        std::wstring_view query) {
    return matches_query(name, relative, query);
}

bool LooksLikeTextFileName(std::wstring_view name) {
    return looks_like_text(name);
}

bool TextContentMatches(const std::vector<char>& bytes, std::wstring_view query) {
    std::wstring text;
    return decode_text(bytes, text) && matches_filter(text, query);
}

SearchResult SearchDirectoryTree(const std::wstring& root, const std::wstring& query,
                                 const SearchOptions& options,
                                 const std::function<bool()>& is_canceled) {
    using clock = std::chrono::steady_clock;
    const auto started = clock::now();

    SearchResult result;
    if (root.empty()) {
        result.error_code = ERROR_INVALID_PARAMETER;
        result.error_message = core::tr(L"The folder path is empty.");
        return result;
    }
    if (query.find_first_not_of(L" \t\r\n") == std::wstring::npos) {
        return result;
    }

    std::vector<PendingDirectory> pending;
    pending.push_back({ root, {} });
    std::size_t checked = 0;
    const bool multiple_terms = has_multiple_terms(query);
    const bool match_relative = multiple_terms || has_path_separator(query);
    const bool search_contents = options.search_contents && !has_path_separator(query);

    while (!pending.empty() && !result.truncated && !result.canceled) {
        if (is_canceled && is_canceled()) {
            result.canceled = true;
            break;
        }

        const PendingDirectory directory = std::move(pending.back());
        pending.pop_back();
        ++result.visited_directories;

        std::wstring pattern = to_extended_path(directory.full_path);
        if (!pattern.empty() && pattern.back() != L'\\') {
            pattern.push_back(L'\\');
        }
        pattern.push_back(L'*');

        WIN32_FIND_DATAW data{};
        FindHandle handle;
        handle.value = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &data,
                                        FindExSearchNameMatch, nullptr,
                                        FIND_FIRST_EX_LARGE_FETCH);
        if (handle.value == INVALID_HANDLE_VALUE) {
            if (directory.relative_path.empty()) {
                result.error_code = GetLastError();
                result.error_message = platform::format_win32_error(result.error_code);
                break;
            }
            continue;
        }

        do {
            if ((++checked & 63U) == 0U && is_canceled && is_canceled()) {
                result.canceled = true;
                break;
            }

            const std::wstring_view name(data.cFileName);
            if (name == L"." || name == L".." || excluded(data, options)) {
                continue;
            }

            const DWORD attributes = data.dwFileAttributes;
            const bool is_directory = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            const bool is_reparse = (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
            const std::wstring relative = child_relative_path(directory.relative_path, name);
            const std::wstring full_path = join_path(directory.full_path, std::wstring(name));

            bool matched = matches_query(name, relative, query, match_relative);
            if (!matched && search_contents && !is_directory && !is_reparse &&
                looks_like_text(name)) {
                matched = content_matches(full_path, query);
            }
            if (matched) {
                FileEntry entry;
                entry.name = relative;
                entry.attributes = attributes;
                entry.is_directory = is_directory;
                entry.last_write_ticks = filetime_to_ticks(data.ftLastWriteTime);
                if (!is_directory) {
                    entry.size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32U) |
                                 static_cast<std::uint64_t>(data.nFileSizeLow);
                }
                entry.icon_index =
                    platform::shell_icon_index(full_path, is_directory, attributes);
                result.entries.push_back(std::move(entry));
                if (result.entries.size() >= options.max_results) {
                    result.truncated = true;
                    break;
                }
            }

            if (is_directory && !is_reparse) {
                pending.push_back({ full_path, relative });
            }
        } while (FindNextFileW(handle.value, &data) != FALSE);
    }

    result.elapsed_microseconds = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(clock::now() - started)
            .count());
    return result;
}

} // namespace uf::core
