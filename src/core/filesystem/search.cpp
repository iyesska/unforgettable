#include "core/filesystem/search.h"

#include "core/filesystem/filter.h"
#include "core/filesystem/path_utils.h"
#include "core/text/localization.h"
#include "platform/windows/shell_icon.h"
#include "platform/windows/win32_error.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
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

            if (matches_query(name, relative, query, match_relative)) {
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
