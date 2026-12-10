#include "core/filesystem/directory_size.h"

#include "test_framework.h"
#include "test_helpers.h"

#include <windows.h>

#include <cstdint>
#include <string>

using namespace uf::core;
using uf::test::TempDirectory;

UF_TEST(directory_size_counts_nested_files_and_folders) {
    TempDirectory temp;
    UF_REQUIRE(temp.write_file(L"alpha.txt", "hello"));
    UF_REQUIRE(temp.make_directory(L"sub"));
    UF_REQUIRE(temp.write_file(L"sub\\beta.bin", std::string(123, 'x')));
    UF_REQUIRE(temp.make_directory(L"sub\\deep"));
    UF_REQUIRE(temp.write_file(L"sub\\deep\\gamma.txt", "xyz"));

    const DirectorySize size = calculate_directory_size(temp.path());
    UF_CHECK(size.error_code == ERROR_SUCCESS);
    UF_CHECK(!size.canceled);
    UF_CHECK(size.bytes == 5U + 123U + 3U);
    UF_CHECK(size.file_count == 3U);
    UF_CHECK(size.directory_count == 2U);
}

UF_TEST(directory_size_reports_an_empty_folder) {
    TempDirectory temp;

    const DirectorySize size = calculate_directory_size(temp.path());
    UF_CHECK(size.error_code == ERROR_SUCCESS);
    UF_CHECK(size.bytes == 0U);
    UF_CHECK(size.file_count == 0U);
    UF_CHECK(size.directory_count == 0U);
}

UF_TEST(directory_size_stops_when_canceled) {
    TempDirectory temp;
    UF_REQUIRE(temp.write_file(L"alpha.txt", "hello"));
    UF_REQUIRE(temp.make_directory(L"sub"));
    UF_REQUIRE(temp.write_file(L"sub\\beta.txt", "world"));

    const DirectorySize size = calculate_directory_size(temp.path(), [] { return true; });
    UF_CHECK(size.canceled);
    UF_CHECK(size.bytes == 0U);
    UF_CHECK(size.file_count == 0U);
    UF_CHECK(size.directory_count == 0U);
}

UF_TEST(directory_size_reports_a_missing_root) {
    TempDirectory temp;

    const DirectorySize size = calculate_directory_size(temp.child(L"missing"));
    UF_CHECK(size.error_code != ERROR_SUCCESS);
    UF_CHECK(!size.canceled);
}
