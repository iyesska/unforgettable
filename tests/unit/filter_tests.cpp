#include "core/filesystem/filter.h"

#include "test_framework.h"

using uf::core::matches_filter;
using uf::core::matches_prefix;

UF_TEST(filter_empty_query_matches_everything) {
    UF_CHECK(matches_filter(L"anything.txt", L""));
    UF_CHECK(matches_filter(L"anything.txt", L"   "));
    UF_CHECK(matches_filter(L"", L""));
}

UF_TEST(filter_matches_substring) {
    UF_CHECK(matches_filter(L"Project Report.txt", L"report"));
    UF_CHECK(matches_filter(L"Project Report.txt", L"ject Rep"));
    UF_CHECK(matches_filter(L"Project Report.txt", L".txt"));
    UF_CHECK(!matches_filter(L"Project Report.txt", L"invoice"));
    UF_CHECK(!matches_filter(L"short", L"longer-than-name"));
}

UF_TEST(filter_is_case_insensitive) {
    UF_CHECK(matches_filter(L"Project Report.TXT", L"project"));
    UF_CHECK(matches_filter(L"project report.txt", L"REPORT"));
    UF_CHECK(matches_filter(L"MiXeD.txt", L"mixed"));
}

UF_TEST(filter_requires_every_term) {
    UF_CHECK(matches_filter(L"Project Report 2026.txt", L"pro rep 2026"));
    UF_CHECK(!matches_filter(L"Project Report 2026.txt", L"pro invoice"));
    UF_CHECK(matches_filter(L"alpha beta.txt", L"  alpha   beta  "));
}

UF_TEST(filter_supports_wildcards) {
    UF_CHECK(matches_filter(L"notes.txt", L"*.txt"));
    UF_CHECK(matches_filter(L"NOTES.TXT", L"*.txt"));
    UF_CHECK(!matches_filter(L"notes.md", L"*.txt"));
    UF_CHECK(matches_filter(L"report-1.pdf", L"report-?.pdf"));
    UF_CHECK(!matches_filter(L"report-10.pdf", L"report-?.pdf"));
    UF_CHECK(matches_filter(L"alpha beta.txt", L"*.txt *beta*"));
    UF_CHECK(!matches_filter(L"alpha beta.txt", L"*.md *beta*"));
    UF_CHECK(matches_filter(L"anything", L"*"));
    UF_CHECK(matches_filter(L"", L"*"));
    UF_CHECK(matches_filter(L"archive.tar.gz", L"*.gz"));
    UF_CHECK(!matches_filter(L"archive.tar.gz", L"*.tar"));
}

UF_TEST(filter_matches_names_with_spaces) {
    UF_CHECK(matches_filter(L"my holiday photo.jpg", L"holiday photo"));
    UF_CHECK(!matches_filter(L"my holiday photo.jpg", L"holiday video"));
}

UF_TEST(filter_does_not_match_across_name_boundaries) {
    UF_CHECK(!matches_filter(L"alpha.txt", L"alpha missing"));
    UF_CHECK(!matches_filter(L"beta.txt", L"alpha beta"));
}

UF_TEST(prefix_matches_from_the_start) {
    UF_CHECK(matches_prefix(L"toolbar.cpp", L"to"));
    UF_CHECK(matches_prefix(L"toolbar.cpp", L"TOOLBAR.CPP"));
    UF_CHECK(matches_prefix(L"toolbar.cpp", L""));
    UF_CHECK(!matches_prefix(L"toolbar.cpp", L"bar"));
    UF_CHECK(!matches_prefix(L"toolbar.cpp", L"toolbars"));
    UF_CHECK(!matches_prefix(L"", L"a"));
}
