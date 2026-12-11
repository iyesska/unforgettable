#include "test_framework.h"

#include "core/filesystem/path_utils.h"

#include <windows.h>
#include <shellapi.h>

using namespace uf::core;

UF_TEST(normalize_handles_slashes_and_trailing_separator) {
    const std::wstring path = normalize_path(L"  C:/Windows/System32/  ");
    UF_CHECK(path == L"C:\\Windows\\System32");
}

UF_TEST(normalize_preserves_drive_root) {
    UF_CHECK(normalize_path(L"C:\\") == L"C:\\");
    UF_CHECK(normalize_path(L"c:/") == L"c:\\");
    UF_CHECK(normalize_path(L"C:") == L"C:\\");
}

UF_TEST(normalize_strips_outer_quotes) {
    UF_CHECK(normalize_path(L"\"C:\\Windows\"") == L"C:\\Windows");
}

UF_TEST(normalize_resolves_relative_segments) {
    UF_CHECK(normalize_path(L"C:\\Windows\\System32\\..\\Temp") == L"C:\\Windows\\Temp");
}

UF_TEST(normalize_resolves_relative_input_against_a_base) {
    UF_CHECK(normalize_path(L"System32", L"C:\\Windows") == L"C:\\Windows\\System32");
    UF_CHECK(normalize_path(L"System32/", L"C:\\Windows/") == L"C:\\Windows\\System32");
    UF_CHECK(normalize_path(L"..", L"C:\\Windows") == L"C:\\");
    UF_CHECK(normalize_path(L"\\Temp", L"D:\\Data") == L"D:\\Temp");
    UF_CHECK(normalize_path(L"Sub/Child", L"D:\\Data") == L"D:\\Data\\Sub\\Child");
    UF_CHECK(normalize_path(L"C:\\Windows", L"D:\\Data") == L"C:\\Windows");
}

UF_TEST(normalize_expands_environment_variables) {
    SetEnvironmentVariableW(L"UNFORGETTABLE_TEST_DIR", L"C:\\Windows");
    const std::wstring path = normalize_path(L"%UNFORGETTABLE_TEST_DIR%\\System32");
    UF_CHECK(path == L"C:\\Windows\\System32");
    SetEnvironmentVariableW(L"UNFORGETTABLE_TEST_DIR", nullptr);
}

UF_TEST(parent_of_nested_directory) {
    UF_CHECK(parent_path(L"C:\\Users\\Public") == L"C:\\Users");
    UF_CHECK(parent_path(L"C:\\Users") == L"C:\\");
    UF_CHECK(parent_path(L"C:\\") == L"C:\\");
}

UF_TEST(file_name_and_root_detection) {
    UF_CHECK(file_name(L"C:\\Users\\Public") == L"Public");
    UF_CHECK(is_root_path(L"C:\\"));
    UF_CHECK(is_root_path(L"\\\\server\\share\\"));
    UF_CHECK(!is_root_path(L"C:\\Users"));
}

UF_TEST(volume_root_is_stable) {
    UF_CHECK(volume_root_for_path(L"C:\\Users\\Public") == L"C:\\");
    UF_CHECK(volume_root_for_path(L"C:\\") == L"C:\\");
}

UF_TEST(join_path_avoids_duplicate_separator) {
    UF_CHECK(join_path(L"C:\\Users", L"Public") == L"C:\\Users\\Public");
    UF_CHECK(join_path(L"C:\\Users\\", L"Public") == L"C:\\Users\\Public");
    UF_CHECK(join_path(L"C:\\", L"Users") == L"C:\\Users");
}

UF_TEST(quote_path_argument_keeps_a_root_separator) {
    int count = 0;
    LPWSTR* arguments =
        CommandLineToArgvW((L"app.exe " + quote_path_argument(L"C:\\")).c_str(), &count);
    UF_CHECK(arguments != nullptr && count == 2);
    if (arguments != nullptr && count == 2) {
        UF_CHECK(std::wstring(arguments[1]) == L"C:\\");
    }
    LocalFree(arguments);

    arguments = CommandLineToArgvW(
        (L"app.exe " + quote_path_argument(L"C:\\Windows\\")).c_str(), &count);
    UF_CHECK(arguments != nullptr && count == 2);
    if (arguments != nullptr && count == 2) {
        UF_CHECK(std::wstring(arguments[1]) == L"C:\\Windows\\");
    }
    LocalFree(arguments);
}

UF_TEST(paths_equal_is_case_insensitive_and_ignores_trailing_slash) {
    UF_CHECK(paths_equal(L"C:\\Users\\Public", L"c:\\users\\public\\"));
    UF_CHECK(!paths_equal(L"C:\\Users\\Public", L"C:\\Users\\Public2"));
    UF_CHECK(!paths_equal(L"", L"C:\\"));
}

UF_TEST(remap_path_follows_a_renamed_folder) {
    UF_CHECK(remap_path(L"C:\\Work\\Old", L"C:\\Work\\Old", L"C:\\Work\\New") ==
             L"C:\\Work\\New");
    UF_CHECK(remap_path(L"C:\\Work\\Old\\a.txt", L"C:\\Work\\Old", L"C:\\Work\\New") ==
             L"C:\\Work\\New\\a.txt");
    UF_CHECK(remap_path(L"c:\\work\\old\\Sub", L"C:\\Work\\Old", L"C:\\Work\\New") ==
             L"C:\\Work\\New\\Sub");
    UF_CHECK(remap_path(L"C:\\Work\\Older\\a.txt", L"C:\\Work\\Old", L"C:\\Work\\New") ==
             L"C:\\Work\\Older\\a.txt");
    UF_CHECK(remap_path(L"D:\\Elsewhere", L"C:\\Work\\Old", L"C:\\Work\\New") ==
             L"D:\\Elsewhere");
    UF_CHECK(remap_path(L"C:\\Work\\New", L"C:\\Work\\Old", L"C:\\Work\\New") ==
             L"C:\\Work\\New");
}

UF_TEST(remap_path_handles_a_drive_root) {
    UF_CHECK(remap_path(L"C:\\", L"C:\\", L"D:\\Data") == L"D:\\Data");
    UF_CHECK(remap_path(L"C:\\Users", L"C:\\", L"D:\\Data") == L"D:\\Data\\Users");
    UF_CHECK(remap_path(L"C:\\Users", L"C:\\", L"D:\\Data\\") == L"D:\\Data\\Users");
}

UF_TEST(extended_path_prefix) {
    UF_CHECK(to_extended_path(L"C:\\Windows") == L"\\\\?\\C:\\Windows");
    UF_CHECK(to_extended_path(L"\\\\server\\share") == L"\\\\?\\UNC\\server\\share");
    UF_CHECK(to_extended_path(L"\\\\?\\C:\\Windows") == L"\\\\?\\C:\\Windows");
}

UF_TEST(breadcrumbs_split_nested_path) {
    const auto segments = breadcrumb_segments(L"C:\\Users\\Public\\Documents");
    UF_REQUIRE(segments.size() == 4);
    UF_CHECK(segments[0].label == L"C:");
    UF_CHECK(segments[0].path == L"C:\\");
    UF_CHECK(segments[1].label == L"Users");
    UF_CHECK(segments[1].path == L"C:\\Users");
    UF_CHECK(segments[3].label == L"Documents");
    UF_CHECK(segments[3].path == L"C:\\Users\\Public\\Documents");
}

UF_TEST(breadcrumbs_for_drive_root) {
    const auto segments = breadcrumb_segments(L"C:\\");
    UF_REQUIRE(segments.size() == 1);
    UF_CHECK(segments[0].path == L"C:\\");
}

UF_TEST(breadcrumbs_for_unc_path) {
    const auto segments = breadcrumb_segments(L"\\\\server\\share\\folder");
    UF_REQUIRE(segments.size() >= 2);
    UF_CHECK(segments.back().label == L"folder");
}

UF_TEST(completion_query_splits_the_leaf_prefix) {
    const auto nested = completion_query(L"C:\\Users\\Public\\Doc");
    UF_CHECK(nested.directory == L"C:\\Users\\Public");
    UF_CHECK(nested.prefix == L"Doc");

    const auto relative = completion_query(L"Doc", L"C:\\Users\\Public");
    UF_CHECK(relative.directory == L"C:\\Users\\Public");
    UF_CHECK(relative.prefix == L"Doc");
}

UF_TEST(completion_query_offers_children_after_a_separator) {
    const auto with_separator = completion_query(L"C:\\Users\\Public\\");
    UF_CHECK(with_separator.directory == L"C:\\Users\\Public");
    UF_CHECK(with_separator.prefix.empty());

    const auto forward = completion_query(L"C:/Users/Public/");
    UF_CHECK(forward.directory == L"C:\\Users\\Public");
    UF_CHECK(forward.prefix.empty());

    const auto drive = completion_query(L"C:\\");
    UF_CHECK(drive.directory == L"C:\\");
    UF_CHECK(drive.prefix.empty());
}

UF_TEST(completion_query_accepts_quotes_and_environment_variables) {
    SetEnvironmentVariableW(L"UNFORGETTABLE_COMPLETION_DIR", L"C:\\Windows");
    const auto quoted = completion_query(L"\"C:\\Windows\\Sys\"");
    UF_CHECK(quoted.directory == L"C:\\Windows");
    UF_CHECK(quoted.prefix == L"Sys");

    const auto expanded = completion_query(L"%UNFORGETTABLE_COMPLETION_DIR%\\Sys");
    UF_CHECK(expanded.directory == L"C:\\Windows");
    UF_CHECK(expanded.prefix == L"Sys");
    SetEnvironmentVariableW(L"UNFORGETTABLE_COMPLETION_DIR", nullptr);
}

UF_TEST(completion_query_rejects_empty_input) {
    const auto empty = completion_query(L"");
    UF_CHECK(empty.directory.empty());
    UF_CHECK(empty.prefix.empty());
}
