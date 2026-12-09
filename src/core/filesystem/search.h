#pragma once

#include "core/filesystem/file_entry.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace uf::core {

struct SearchOptions {
    bool include_hidden = false;
    bool include_system = false;
    /// Also scan the text of common document and source extensions up to
    /// kMaxContentBytes. Names always match; contents are only read for files
    /// whose path did not match.
    bool search_contents = false;
    std::size_t max_results = 10000;
};

/// Largest file the optional content search reads, in bytes.
constexpr std::uint64_t kMaxContentBytes = 16U * 1024U * 1024U;

struct SearchResult {
    /// Matches with their path relative to the search root in `name`.
    std::vector<FileEntry> entries;
    std::size_t visited_directories = 0;
    bool canceled = false;
    bool truncated = false;
    DWORD error_code = ERROR_SUCCESS;
    std::wstring error_message;
    std::uint64_t elapsed_microseconds = 0;
};

/// True when `name` (or `relative`, for multi-term queries and queries with a
/// path separator) contains every whitespace-separated term in `query`. Used by
/// the filesystem walk and by archive enumeration so both match identically.
bool MatchesSearchQuery(std::wstring_view name, std::wstring_view relative,
                        std::wstring_view query);

/// True when a file name has an extension or well-known name that the optional
/// content search indexes.
[[nodiscard]] bool LooksLikeTextFileName(std::wstring_view name);

/// Decodes UTF-8, ANSI or UTF-16 content and checks every query term. Returns
/// false for empty or binary input.
bool TextContentMatches(const std::vector<char>& bytes, std::wstring_view query);

/// Recursively searches a directory tree for names or relative paths matching
/// every whitespace-separated term in `query`. Reparse points are listed but
/// never followed. This function performs blocking I/O and must be called on a
/// worker thread.
SearchResult SearchDirectoryTree(const std::wstring& root, const std::wstring& query,
                                 const SearchOptions& options,
                                 const std::function<bool()>& is_canceled = {});

} // namespace uf::core
