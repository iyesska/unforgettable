#include "core/filesystem/search.h"

#include "core/filesystem/filter.h"
#include "core/filesystem/path_utils.h"
#include "core/text/localization.h"
#include "platform/windows/shell_icon.h"
#include "platform/windows/win32_error.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

namespace uf::core {
namespace {

constexpr std::wstring_view kTextExtensions[] = {
    L".txt",       L".md",        L".markdown", L".mdx",       L".log",       L".csv",
    L".tsv",       L".json",      L".jsonl",    L".jsonc",     L".xml",       L".html",      L".htm",
    L".css",       L".scss",      L".sass",     L".less",      L".js",        L".mjs",
    L".cjs",       L".jsx",       L".ts",       L".tsx",       L".vue",       L".svelte",
    L".astro",     L".c",         L".h",        L".hpp",       L".cpp",       L".cc",
    L".cxx",       L".hxx",       L".cs",       L".java",      L".kt",        L".kts",
    L".py",        L".rb",        L".php",      L".go",        L".rs",        L".swift",
    L".dart",      L".lua",       L".pl",       L".pm",        L".t",         L".ex",
    L".exs",       L".erl",       L".hrl",      L".scala",     L".sc",        L".clj",
    L".cljs",      L".cljc",      L".edn",      L".hs",        L".lhs",       L".ml",
    L".mli",       L".fs",        L".fsx",      L".fsi",       L".vb",        L".asm",
    L".s",         L".m",         L".mm",       L".r",         L".jl",        L".tex",
    L".sty",       L".cls",       L".bib",      L".rst",       L".adoc",      L".asciidoc",
    L".sql",       L".graphql",   L".gql",      L".proto",     L".thrift",    L".ini",
    L".toml",      L".yaml",      L".yml",      L".ps1",       L".psm1",      L".psd1",
    L".bat",       L".cmd",       L".sh",       L".bash",      L".zsh",       L".fish",
    L".properties", L".gradle",   L".cmake",    L".mk",        L".conf",      L".config",
    L".cfg",       L".env",      L".editorconfig", L".gitignore", L".gitattributes", L".gitmodules",
    L".dockerignore", L".npmrc",  L".yarnrc",   L".prettierrc", L".eslintrc", L".babelrc",
    L".xaml",      L".axaml",     L".resx",     L".resw",      L".plist",     L".strings",
    L".po",        L".pot",       L".desktop",  L".service",   L".diff",      L".patch",
    L".srt",       L".vtt",       L".ass",      L".ssa",       L".reg",       L".inf",
    L".csproj",    L".vbproj",    L".fsproj",   L".vcxproj",   L".props",     L".targets",
    L".sln",       L".slnx",      L".filters",  L".nuspec",    L".manifest",  L".svg"
};

constexpr std::wstring_view kTextNames[] = {
    L"makefile",  L"license",   L"licence",   L"readme",     L"changelog", L"dockerfile",
    L"copying",   L"authors",   L"notice",    L"todo",       L"version",   L"install",
    L"news",      L"contributing", L"security", L"gemfile",  L"rakefile",  L"procfile",
    L"brewfile",  L"podfile",   L"vagrantfile", L"jenkinsfile"
};

constexpr std::size_t kReadChunkBytes = 1024U * 1024U;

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

bool is_space(wchar_t character) {
    return character == L' ' || character == L'\t' || character == L'\r' || character == L'\n';
}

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
    const std::size_t slash = lowered.find_last_of(L"\\/");
    const std::wstring_view file_name =
        slash == std::wstring::npos ? std::wstring_view(lowered)
                                    : std::wstring_view(lowered).substr(slash + 1);
    const std::size_t dot = file_name.find_last_of(L'.');
    if (dot != std::wstring_view::npos && dot + 1 < file_name.size()) {
        const std::wstring_view extension = file_name.substr(dot);
        for (const std::wstring_view candidate : kTextExtensions) {
            if (extension == candidate) {
                return true;
            }
        }
    }
    for (const std::wstring_view candidate : kTextNames) {
        if (file_name == candidate) {
            return true;
        }
    }
    return false;
}

/// Simple lowercase mapping used by the content matcher. Both the query terms
/// and every decoded chunk are mapped the same way, so an exact wide-string
/// search is equivalent to a case-insensitive comparison.
std::wstring lowercase_text(std::wstring_view text) {
    if (text.empty()) {
        return {};
    }
    const int length = static_cast<int>(text.size());
    const int mapped = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, text.data(), length,
                                     nullptr, 0, nullptr, nullptr, 0);
    if (mapped <= 0) {
        return std::wstring(text);
    }
    std::wstring result(static_cast<std::size_t>(mapped), L'\0');
    const int written = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, text.data(), length,
                                      result.data(), mapped, nullptr, nullptr, 0);
    if (written != mapped) {
        return std::wstring(text);
    }
    return result;
}

/// True when `bytes` is valid UTF-8, allowing an incomplete sequence at the
/// end because the next chunk may finish it.
bool valid_utf8_prefix(std::string_view bytes) {
    std::size_t index = 0;
    while (index < bytes.size()) {
        const auto lead = static_cast<unsigned char>(bytes[index]);
        if (lead < 0x80U) {
            ++index;
            continue;
        }
        std::size_t length = 0;
        if ((lead & 0xE0U) == 0xC0U) {
            if (lead < 0xC2U) {
                return false;
            }
            length = 2;
        } else if ((lead & 0xF0U) == 0xE0U) {
            length = 3;
        } else if ((lead & 0xF8U) == 0xF0U) {
            if (lead > 0xF4U) {
                return false;
            }
            length = 4;
        } else {
            return false;
        }
        if (index + length > bytes.size()) {
            return true;
        }
        const auto second = static_cast<unsigned char>(bytes[index + 1]);
        for (std::size_t step = 1; step < length; ++step) {
            if ((static_cast<unsigned char>(bytes[index + step]) & 0xC0U) != 0x80U) {
                return false;
            }
        }
        if (length == 3 && lead == 0xE0U && second < 0xA0U) {
            return false;
        }
        if (length == 3 && lead == 0xEDU && second >= 0xA0U) {
            return false;
        }
        if (length == 4 && lead == 0xF0U && second < 0x90U) {
            return false;
        }
        if (length == 4 && lead == 0xF4U && second >= 0x90U) {
            return false;
        }
        index += length;
    }
    return true;
}

/// Number of leading bytes that form complete UTF-8 sequences. A malformed
/// lead byte is treated as one byte so MultiByteToWideChar can replace it.
std::size_t complete_utf8_prefix(std::string_view bytes) {
    std::size_t index = 0;
    while (index < bytes.size()) {
        const auto lead = static_cast<unsigned char>(bytes[index]);
        if (lead < 0x80U) {
            ++index;
            continue;
        }
        std::size_t length = 0;
        if ((lead & 0xE0U) == 0xC0U) {
            length = 2;
        } else if ((lead & 0xF0U) == 0xE0U) {
            length = 3;
        } else if ((lead & 0xF8U) == 0xF0U) {
            length = 4;
        } else {
            ++index;
            continue;
        }
        if (index + length > bytes.size()) {
            return index;
        }
        bool valid = true;
        for (std::size_t step = 1; step < length; ++step) {
            if ((static_cast<unsigned char>(bytes[index + step]) & 0xC0U) != 0x80U) {
                valid = false;
                break;
            }
        }
        if (!valid) {
            ++index;
            continue;
        }
        index += length;
    }
    return index;
}

std::wstring decode_bytes(const char* data, std::size_t size, UINT code_page) {
    if (size == 0) {
        return {};
    }
    const int byte_count = static_cast<int>(size);
    int count = MultiByteToWideChar(code_page, 0, data, byte_count, nullptr, 0);
    if (count <= 0) {
        return {};
    }
    std::wstring text(static_cast<std::size_t>(count), L'\0');
    count = MultiByteToWideChar(code_page, 0, data, byte_count, text.data(), count);
    if (count <= 0) {
        return {};
    }
    text.resize(static_cast<std::size_t>(count));
    return text;
}

std::wstring decode_utf16(std::string_view bytes, bool big_endian) {
    const std::size_t count = bytes.size() / 2;
    std::wstring text(count, L'\0');
    for (std::size_t index = 0; index < count; ++index) {
        const auto first = static_cast<unsigned char>(bytes[index * 2]);
        const auto second = static_cast<unsigned char>(bytes[index * 2 + 1]);
        const std::uint16_t unit =
            big_endian ? static_cast<std::uint16_t>((first << 8U) | second)
                       : static_cast<std::uint16_t>((second << 8U) | first);
        text[index] = static_cast<wchar_t>(unit);
    }
    return text;
}

bool content_matches(const std::wstring& path, std::wstring_view query,
                     const std::function<bool()>& is_canceled) {
    FileHandle file;
    file.value = CreateFileW(to_extended_path(path).c_str(), GENERIC_READ,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                             OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file.value == INVALID_HANDLE_VALUE) {
        return false;
    }

    TextContentScanner scanner(query);
    std::vector<char> buffer(kReadChunkBytes);
    while (!scanner.binary()) {
        if (is_canceled && is_canceled()) {
            return false;
        }
        DWORD read = 0;
        if (ReadFile(file.value, buffer.data(), static_cast<DWORD>(buffer.size()), &read,
                     nullptr) == FALSE ||
            read == 0) {
            break;
        }
        if (scanner.Feed(buffer.data(), read)) {
            return true;
        }
    }
    return scanner.Finish();
}

bool has_multiple_terms(std::wstring_view query) {
    bool seen_term = false;
    bool in_term = false;
    for (const wchar_t character : query) {
        if (is_space(character)) {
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

ContentMatch FindContentMatch(std::wstring_view text, std::wstring_view query) {
    ContentMatch match;
    if (text.empty() || query.empty()) {
        return match;
    }
    std::size_t position = 0;
    while (position < query.size()) {
        while (position < query.size() && is_space(query[position])) {
            ++position;
        }
        const std::size_t start = position;
        while (position < query.size() && !is_space(query[position])) {
            ++position;
        }
        if (start == position) {
            continue;
        }
        const std::wstring_view term = query.substr(start, position - start);
        const int found = FindStringOrdinal(
            FIND_FROMSTART, text.data(), static_cast<int>(text.size()), term.data(),
            static_cast<int>(term.size()), TRUE);
        if (found >= 0 &&
            (match.offset == std::wstring::npos ||
             static_cast<std::size_t>(found) < match.offset)) {
            match.offset = static_cast<std::size_t>(found);
            match.term = std::wstring(term);
        }
    }
    if (match.offset == std::wstring::npos) {
        return match;
    }
    match.line = 1 + static_cast<std::size_t>(
                         std::count(text.begin(), text.begin() + match.offset, L'\n'));
    return match;
}

bool LooksLikeTextFileName(std::wstring_view name) {
    return looks_like_text(name);
}

TextContentScanner::TextContentScanner(std::wstring_view query) {
    std::size_t position = 0;
    while (position < query.size()) {
        while (position < query.size() && is_space(query[position])) {
            ++position;
        }
        const std::size_t start = position;
        while (position < query.size() && !is_space(query[position])) {
            ++position;
        }
        if (start == position) {
            continue;
        }
        std::wstring term = lowercase_text(query.substr(start, position - start));
        if (term.size() > 1) {
            overlap_ = std::max(overlap_, term.size() - 1);
        }
        terms_.push_back(std::move(term));
        found_.push_back(false);
    }
}

bool TextContentScanner::all_found() const noexcept {
    return std::all_of(found_.begin(), found_.end(), [](bool value) { return value; });
}

bool TextContentScanner::Feed(const char* data, std::size_t size) {
    if (binary_) {
        return false;
    }
    if (all_found()) {
        return true;
    }
    if (data != nullptr && size > 0) {
        pending_.append(data, size);
    }
    process_pending(false);
    return !binary_ && all_found();
}

bool TextContentScanner::Finish() {
    if (finished_) {
        return !binary_ && saw_text_ && all_found();
    }
    finished_ = true;
    if (binary_) {
        return false;
    }
    if (encoding_ == Encoding::Unknown) {
        detect_encoding(true);
    }
    if ((encoding_ == Encoding::Utf16Le || encoding_ == Encoding::Utf16Be) &&
        pending_.size() % 2 != 0) {
        binary_ = true;
        return false;
    }
    process_pending(true);
    return !binary_ && saw_text_ && all_found();
}

void TextContentScanner::detect_encoding(bool finish) {
    if (pending_.size() >= 2) {
        const auto first = static_cast<unsigned char>(pending_[0]);
        const auto second = static_cast<unsigned char>(pending_[1]);
        if (first == 0xFFU && second == 0xFEU) {
            encoding_ = Encoding::Utf16Le;
            pending_.erase(0, 2);
            return;
        }
        if (first == 0xFEU && second == 0xFFU) {
            encoding_ = Encoding::Utf16Be;
            pending_.erase(0, 2);
            return;
        }
        if (pending_.size() >= 3) {
            if (first == 0xEFU && second == 0xBBU &&
                static_cast<unsigned char>(pending_[2]) == 0xBFU) {
                encoding_ = Encoding::Utf8;
                pending_.erase(0, 3);
                return;
            }
        } else if (!finish && first == 0xEFU && second == 0xBBU) {
            return;
        }
    } else if (!finish && pending_.size() == 1) {
        const auto first = static_cast<unsigned char>(pending_[0]);
        if (first == 0xFFU || first == 0xFEU || first == 0xEFU) {
            return;
        }
    }

    if (pending_.empty()) {
        return;
    }
    if (std::memchr(pending_.data(), 0, pending_.size()) != nullptr) {
        binary_ = true;
        pending_.clear();
        return;
    }
    encoding_ = valid_utf8_prefix(pending_) ? Encoding::Utf8 : Encoding::Ansi;
}

void TextContentScanner::process_pending(bool finish) {
    if (binary_) {
        return;
    }
    if (encoding_ == Encoding::Unknown) {
        detect_encoding(finish);
        if (binary_ || encoding_ == Encoding::Unknown) {
            return;
        }
    }
    if (pending_.empty()) {
        return;
    }
    if ((encoding_ == Encoding::Utf8 || encoding_ == Encoding::Ansi) &&
        std::memchr(pending_.data(), 0, pending_.size()) != nullptr) {
        binary_ = true;
        pending_.clear();
        return;
    }

    if (encoding_ == Encoding::Utf8) {
        const std::size_t usable = finish ? pending_.size() : complete_utf8_prefix(pending_);
        if (usable == 0) {
            return;
        }
        std::wstring text = decode_bytes(pending_.data(), usable, CP_UTF8);
        pending_.erase(0, usable);
        consume(std::move(text));
        return;
    }
    if (encoding_ == Encoding::Ansi) {
        std::size_t usable = pending_.size();
        if (!finish && usable > 0 &&
            IsDBCSLeadByteEx(CP_ACP, static_cast<BYTE>(pending_.back())) != FALSE) {
            --usable;
        }
        if (usable == 0) {
            return;
        }
        std::wstring text = decode_bytes(pending_.data(), usable, CP_ACP);
        pending_.erase(0, usable);
        consume(std::move(text));
        return;
    }

    const std::size_t usable = pending_.size() - (finish ? 0 : pending_.size() % 2);
    if (usable == 0) {
        return;
    }
    std::wstring text = decode_utf16(
        std::string_view(pending_.data(), usable), encoding_ == Encoding::Utf16Be);
    pending_.erase(0, usable);
    consume(std::move(text));
}

void TextContentScanner::consume(std::wstring text) {
    if (binary_ || text.empty()) {
        return;
    }
    saw_text_ = true;
    std::wstring lowered = lowercase_text(text);
    if (lowered.empty()) {
        lowered = std::move(text);
    }

    std::wstring combined;
    std::wstring_view haystack = lowered;
    if (!tail_.empty()) {
        combined.reserve(tail_.size() + lowered.size());
        combined.append(tail_);
        combined.append(lowered);
        haystack = combined;
    }
    for (std::size_t index = 0; index < terms_.size(); ++index) {
        if (!found_[index] && haystack.find(terms_[index]) != std::wstring_view::npos) {
            found_[index] = true;
        }
    }
    if (all_found()) {
        pending_.clear();
        tail_.clear();
        return;
    }
    if (overlap_ > 0) {
        if (lowered.size() >= overlap_) {
            tail_.assign(lowered.data() + lowered.size() - overlap_, overlap_);
        } else {
            tail_.append(lowered);
            if (tail_.size() > overlap_) {
                tail_.erase(0, tail_.size() - overlap_);
            }
        }
    }
}

bool TextContentMatches(const std::vector<char>& bytes, std::wstring_view query) {
    TextContentScanner scanner(query);
    if (!bytes.empty()) {
        scanner.Feed(bytes.data(), bytes.size());
    }
    return scanner.Finish();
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

    while (!pending.empty() && !result.canceled) {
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
                matched = content_matches(full_path, query, is_canceled);
                if (is_canceled && is_canceled()) {
                    result.canceled = true;
                    break;
                }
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
