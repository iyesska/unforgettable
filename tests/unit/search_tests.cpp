#include "core/filesystem/search.h"

#include "test_framework.h"
#include "test_helpers.h"

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

using namespace uf::core;
using uf::test::TempDirectory;

namespace {

const FileEntry* find_entry(const SearchResult& result, const std::wstring& name) {
    const auto it = std::find_if(result.entries.begin(), result.entries.end(),
                                 [&](const FileEntry& entry) { return entry.name == name; });
    return it == result.entries.end() ? nullptr : &*it;
}

} // namespace

UF_TEST(search_finds_files_in_subdirectories) {
    TempDirectory temp;
    UF_REQUIRE(temp.write_file(L"alpha.txt", "a"));
    UF_REQUIRE(temp.make_directory(L"sub"));
    UF_REQUIRE(temp.write_file(L"sub\\beta.txt", "b"));
    UF_REQUIRE(temp.make_directory(L"sub\\deep"));
    UF_REQUIRE(temp.write_file(L"sub\\deep\\gamma.txt", "c"));
    UF_REQUIRE(temp.write_file(L"other-alpha.txt", "d"));

    const SearchResult result = SearchDirectoryTree(temp.path(), L"alpha", SearchOptions{});
    UF_CHECK(result.error_code == ERROR_SUCCESS);
    UF_CHECK(!result.canceled);
    UF_CHECK(result.entries.size() == 2);
    UF_CHECK(find_entry(result, L"alpha.txt") != nullptr);
    UF_CHECK(find_entry(result, L"other-alpha.txt") != nullptr);
}

UF_TEST(search_matches_relative_paths_and_terms) {
    TempDirectory temp;
    UF_REQUIRE(temp.make_directory(L"sub"));
    UF_REQUIRE(temp.write_file(L"sub\\beta report.txt", "b"));
    UF_REQUIRE(temp.write_file(L"beta.txt", "c"));

    UF_CHECK(SearchDirectoryTree(temp.path(), L"sub beta", SearchOptions{}).entries.size() == 1);
    UF_CHECK(SearchDirectoryTree(temp.path(), L"SUB REPORT", SearchOptions{}).entries.size() == 1);
    UF_CHECK(SearchDirectoryTree(temp.path(), L"beta", SearchOptions{}).entries.size() == 2);
}

UF_TEST(search_matches_explicit_relative_paths) {
    TempDirectory temp;
    UF_REQUIRE(temp.make_directory(L"docs"));
    UF_REQUIRE(temp.write_file(L"docs\\annual.txt", "a"));
    UF_REQUIRE(temp.write_file(L"annual.txt", "b"));

    const SearchResult result = SearchDirectoryTree(temp.path(), L"docs\\annual", SearchOptions{});
    UF_REQUIRE(result.entries.size() == 1);
    UF_CHECK(result.entries.front().name == L"docs\\annual.txt");
}

UF_TEST(search_includes_matching_directories) {
    TempDirectory temp;
    UF_REQUIRE(temp.make_directory(L"documents"));
    UF_REQUIRE(temp.write_file(L"documents\\notes.txt", "n"));

    const SearchResult result = SearchDirectoryTree(temp.path(), L"documents", SearchOptions{});
    UF_REQUIRE(result.entries.size() == 1);
    UF_CHECK(result.entries.front().is_directory);
    UF_CHECK(result.entries.front().name == L"documents");
}

UF_TEST(search_respects_hidden_and_system_options) {
    TempDirectory temp;
    UF_REQUIRE(temp.make_directory(L"secret"));
    UF_REQUIRE(temp.write_file(L"secret\\hidden-note.txt", "h"));
    UF_REQUIRE(temp.set_attributes(L"secret", FILE_ATTRIBUTE_HIDDEN));
    UF_REQUIRE(temp.write_file(L"system-note.dat", "s"));
    UF_REQUIRE(temp.set_attributes(L"system-note.dat", FILE_ATTRIBUTE_SYSTEM));

    const SearchResult hidden = SearchDirectoryTree(temp.path(), L"note", SearchOptions{});
    UF_CHECK(hidden.entries.empty());

    SearchOptions with_hidden;
    with_hidden.include_hidden = true;
    const SearchResult visible = SearchDirectoryTree(temp.path(), L"note", with_hidden);
    UF_CHECK(visible.entries.size() == 1);
    UF_CHECK(find_entry(visible, L"secret\\hidden-note.txt") != nullptr);

    with_hidden.include_system = true;
    UF_CHECK(SearchDirectoryTree(temp.path(), L"note", with_hidden).entries.size() == 2);
}

UF_TEST(search_returns_every_match) {
    TempDirectory temp;
    for (int index = 0; index < 10001; ++index) {
        UF_REQUIRE(temp.write_file(L"match-" + std::to_wstring(index) + L".txt", "x"));
    }
    const SearchResult result = SearchDirectoryTree(temp.path(), L"match", SearchOptions{});
    UF_CHECK(result.canceled == false);
    UF_CHECK(result.entries.size() == 10001);
}

UF_TEST(search_can_be_canceled) {
    TempDirectory temp;
    for (int index = 0; index < 128; ++index) {
        UF_REQUIRE(temp.write_file(L"file-" + std::to_wstring(index) + L".txt", "x"));
    }
    int calls = 0;
    const SearchResult result =
        SearchDirectoryTree(temp.path(), L"file", SearchOptions{}, [&calls] {
            return ++calls > 2;
        });
    UF_CHECK(result.canceled);
}

UF_TEST(search_missing_root_reports_error) {
    const std::wstring root = L"Z:\\unforgettable-missing-root";
    const SearchResult result = SearchDirectoryTree(root, L"anything", SearchOptions{});
    UF_CHECK(result.error_code != ERROR_SUCCESS);
    UF_CHECK(!result.error_message.empty());
}

UF_TEST(search_matcher_handles_names_and_relative_paths) {
    UF_CHECK(MatchesSearchQuery(L"report.txt", L"docs\\report.txt", L"report"));
    UF_CHECK(MatchesSearchQuery(L"report.txt", L"docs\\report.txt", L"docs report"));
    UF_CHECK(MatchesSearchQuery(L"report.txt", L"docs\\report.txt", L"docs\\report"));
    UF_CHECK(!MatchesSearchQuery(L"report.txt", L"docs\\report.txt", L"annual"));
    UF_CHECK(!MatchesSearchQuery(L"report.txt", L"docs\\report.txt", L"docs missing"));
}

UF_TEST(search_matcher_supports_wildcards) {
    UF_CHECK(MatchesSearchQuery(L"report.txt", L"docs\\report.txt", L"*.txt"));
    UF_CHECK(MatchesSearchQuery(L"REPORT.TXT", L"docs\\REPORT.TXT", L"*.txt"));
    UF_CHECK(!MatchesSearchQuery(L"report.txt", L"docs\\report.txt", L"*.md"));
    UF_CHECK(MatchesSearchQuery(L"report.txt", L"docs\\report.txt", L"docs\\rep*.txt"));
    UF_CHECK(MatchesSearchQuery(L"report-1.txt", L"docs\\report-1.txt", L"report-?.txt"));
}

UF_TEST(content_match_finds_the_first_matching_line) {
    const std::wstring text = L"alpha\r\nBRAVO\r\ngamma target\r\ndelta\r\n";
    const ContentMatch match = FindContentMatch(text, L"target");
    UF_CHECK(match.offset != std::wstring::npos);
    UF_CHECK(match.line == 3);
    UF_CHECK(match.term == L"target");
    UF_CHECK(text.substr(match.offset, match.term.size()) == L"target");

    const ContentMatch case_insensitive = FindContentMatch(text, L"bravo");
    UF_CHECK(case_insensitive.line == 2);
    UF_CHECK(case_insensitive.offset == text.find(L"BRAVO"));

    const ContentMatch earliest = FindContentMatch(text, L"delta gamma");
    UF_CHECK(earliest.line == 3);
    UF_CHECK(earliest.term == L"gamma");

    const ContentMatch missing = FindContentMatch(text, L"epsilon");
    UF_CHECK(missing.offset == std::wstring::npos);
    UF_CHECK(missing.line == 0);
    UF_CHECK(FindContentMatch(L"", L"alpha").line == 0);
    UF_CHECK(FindContentMatch(text, L"   ").line == 0);
}

UF_TEST(search_finds_text_file_contents) {
    TempDirectory temp;
    UF_REQUIRE(temp.write_file(L"notes.txt", "The pineapple report is ready."));
    UF_REQUIRE(temp.write_file(L"other.txt", "Bananas only."));

    const SearchResult names_only = SearchDirectoryTree(temp.path(), L"pineapple", SearchOptions{});
    UF_CHECK(names_only.entries.empty());

    SearchOptions options;
    options.search_contents = true;
    const SearchResult result = SearchDirectoryTree(temp.path(), L"pineapple", options);
    UF_REQUIRE(result.entries.size() == 1);
    UF_CHECK(result.entries.front().name == L"notes.txt");

    UF_CHECK(SearchDirectoryTree(temp.path(), L"pineapple report", options).entries.size() == 1);
}

UF_TEST(search_content_reads_utf16_and_skips_binary) {
    TempDirectory temp;
    std::wstring wide = L"pe\u00f1a report";
    std::string bytes;
    bytes.push_back(static_cast<char>(0xFF));
    bytes.push_back(static_cast<char>(0xFE));
    for (const wchar_t character : wide) {
        const auto unit = static_cast<std::uint16_t>(character);
        bytes.push_back(static_cast<char>(unit & 0xFFU));
        bytes.push_back(static_cast<char>((unit >> 8U) & 0xFFU));
    }
    UF_REQUIRE(temp.write_file(L"unicode.txt", bytes));
    std::string binary = "pineapple";
    binary.push_back('\0');
    binary.append("hidden");
    UF_REQUIRE(temp.write_file(L"binary.txt", binary));

    SearchOptions options;
    options.search_contents = true;
    UF_CHECK(SearchDirectoryTree(temp.path(), L"PE\u00d1A", options).entries.size() == 1);
    UF_CHECK(SearchDirectoryTree(temp.path(), L"hidden", options).entries.empty());
}

UF_TEST(search_content_streams_large_files) {
    TempDirectory temp;
    // The old implementation stopped at 16 MB. Content after that point must
    // still be found because files are now scanned in bounded chunks.
    std::string large(16U * 1024U * 1024U, 'x');
    large.append("pineapple");
    UF_REQUIRE(temp.write_file(L"large.txt", large));

    SearchOptions options;
    options.search_contents = true;
    const SearchResult result = SearchDirectoryTree(temp.path(), L"pineapple", options);
    UF_REQUIRE(result.entries.size() == 1);
    UF_CHECK(result.entries.front().name == L"large.txt");
}

UF_TEST(search_content_scanner_handles_chunk_boundaries) {
    const std::string payload = "prefix pineapple";
    const std::vector<char> bytes(payload.begin(), payload.end());

    TextContentScanner scanner(L"pineapple");
    for (std::size_t index = 0; index + 1 < bytes.size(); ++index) {
        UF_CHECK(!scanner.Feed(&bytes[index], 1));
    }
    UF_CHECK(scanner.Feed(&bytes.back(), 1));
    UF_CHECK(scanner.Finish());
}

UF_TEST(search_content_scanner_handles_utf8_and_utf16_splits) {
    const std::string utf8 = "pe\xC3\xB1" "a";
    TextContentScanner utf8_scanner(L"PE\xD1" "A");
    for (const char byte : utf8) {
        utf8_scanner.Feed(&byte, 1);
    }
    UF_CHECK(utf8_scanner.Finish());

    std::string utf16;
    utf16.push_back(static_cast<char>(0xFF));
    utf16.push_back(static_cast<char>(0xFE));
    for (const wchar_t character : std::wstring(L"hello pineapple")) {
        const auto unit = static_cast<std::uint16_t>(character);
        utf16.push_back(static_cast<char>(unit & 0xFFU));
        utf16.push_back(static_cast<char>((unit >> 8U) & 0xFFU));
    }
    TextContentScanner utf16_scanner(L"pineapple");
    for (const char byte : utf16) {
        utf16_scanner.Feed(&byte, 1);
    }
    UF_CHECK(utf16_scanner.Finish());
}

UF_TEST(search_content_helper_decodes_text_and_rejects_binary) {
    const std::string text = "The pineapple report is ready.";
    const std::vector<char> bytes(text.begin(), text.end());
    UF_CHECK(TextContentMatches(bytes, L"pineapple"));
    UF_CHECK(TextContentMatches(bytes, L"PINEAPPLE report"));
    UF_CHECK(!TextContentMatches(bytes, L"bananas"));

    std::string binary = "pineapple";
    binary.push_back('\0');
    binary.append("hidden");
    const std::vector<char> binary_bytes(binary.begin(), binary.end());
    UF_CHECK(!TextContentMatches(binary_bytes, L"pineapple"));
}

UF_TEST(search_recognizes_text_file_names) {
    UF_CHECK(LooksLikeTextFileName(L"notes.TXT"));
    UF_CHECK(LooksLikeTextFileName(L"README"));
    UF_CHECK(LooksLikeTextFileName(L"src\\main.cpp"));
    UF_CHECK(LooksLikeTextFileName(L"web\\App.vue"));
    UF_CHECK(LooksLikeTextFileName(L"tools\\deploy.ps1"));
    UF_CHECK(LooksLikeTextFileName(L"db\\schema.sql"));
    UF_CHECK(LooksLikeTextFileName(L"repo\\.env"));
    UF_CHECK(LooksLikeTextFileName(L"Gemfile"));
    UF_CHECK(LooksLikeTextFileName(L"my.lib\\README"));
    UF_CHECK(LooksLikeTextFileName(L"v1.2/README"));
    UF_CHECK(!LooksLikeTextFileName(L"photo.png"));
    UF_CHECK(!LooksLikeTextFileName(L"archive.zip"));
}
