#pragma once

#include "core/filesystem/file_entry.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace uf::core {

struct SearchOptions {
    bool include_hidden = false;
    bool include_system = false;
    /// Also scan the text of common document and source extensions. Names
    /// always match; contents are only read for files whose path did not match.
    /// Text is streamed, so files of any size can be scanned in bounded memory.
    bool search_contents = false;
};

struct SearchResult {
    /// Matches with their path relative to the search root in `name`. Every
    /// match is kept; there is no result cap.
    std::vector<FileEntry> entries;
    std::size_t visited_directories = 0;
    bool canceled = false;
    DWORD error_code = ERROR_SUCCESS;
    std::wstring error_message;
    std::uint64_t elapsed_microseconds = 0;
};

/// True when `name` (or `relative`, for multi-term queries and queries with a
/// path separator) matches every whitespace-separated term in `query`. Terms
/// containing `*` or `?` are whole-string wildcards; other terms are
/// case-insensitive substrings. Used by the filesystem walk and by archive
/// enumeration so both match identically.
bool MatchesSearchQuery(std::wstring_view name, std::wstring_view relative,
                        std::wstring_view query);

/// Where a content search hit first appears in decoded text.
struct ContentMatch {
    /// Character offset of the first occurrence of any query term, or
    /// std::wstring::npos when no term appears in the text.
    std::size_t offset = std::wstring::npos;
    /// One-based line that contains the match; zero when there is no match.
    std::size_t line = 0;
    /// The query term that matched, exactly as typed.
    std::wstring term;
};

/// Finds the earliest case-insensitive occurrence of any whitespace-separated
/// query term. Used by Quick Look to reveal the line that made a content search
/// match.
[[nodiscard]] ContentMatch FindContentMatch(std::wstring_view text, std::wstring_view query);

/// True when a file name has an extension or well-known name that the optional
/// content search indexes.
[[nodiscard]] bool LooksLikeTextFileName(std::wstring_view name);

/// Decodes UTF-8, ANSI or UTF-16 content and checks every query term. Returns
/// false for empty or binary input.
bool TextContentMatches(const std::vector<char>& bytes, std::wstring_view query);

/// Incremental text matcher used by the content search. It accepts raw file
/// chunks in order, detects a UTF-16 BOM or otherwise chooses between UTF-8 and
/// the active ANSI code page, and keeps only a decoder tail plus one term's
/// worth of text, so arbitrarily large files are scanned in bounded memory.
/// Feed returns true as soon as every term has been found. binary() turns true
/// when the input proves not to be text, which lets callers stop reading.
class TextContentScanner {
public:
    explicit TextContentScanner(std::wstring_view query);

    bool Feed(const char* data, std::size_t size);
    bool Finish();

    [[nodiscard]] bool binary() const noexcept {
        return binary_;
    }

private:
    enum class Encoding {
        Unknown,
        Utf8,
        Utf16Le,
        Utf16Be,
        Ansi,
    };

    void detect_encoding(bool finish);
    void process_pending(bool finish);
    void consume(std::wstring text);
    [[nodiscard]] bool all_found() const noexcept;

    std::vector<std::wstring> terms_;
    std::vector<bool> found_;
    std::string pending_;
    std::wstring tail_;
    std::size_t overlap_ = 0;
    Encoding encoding_ = Encoding::Unknown;
    bool binary_ = false;
    bool finished_ = false;
    bool saw_text_ = false;
};

/// Recursively searches a directory tree for names or relative paths matching
/// every whitespace-separated term in `query`. Reparse points are listed but
/// never followed. This function performs blocking I/O and must be called on a
/// worker thread.
SearchResult SearchDirectoryTree(const std::wstring& root, const std::wstring& query,
                                 const SearchOptions& options,
                                 const std::function<bool()>& is_canceled = {});

} // namespace uf::core
