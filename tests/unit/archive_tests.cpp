#include "test_framework.h"
#include "test_helpers.h"

#include "platform/windows/archive.h"

using namespace uf::platform;
using uf::test::TempDirectory;

UF_TEST(archive_location_finds_zip_and_internal_path) {
    TempDirectory temp;
    UF_CHECK(temp.write_file(L"bundle.zip", "PK"));

    const ArchiveLocation location =
        locate_archive(temp.child(L"bundle.zip\\docs\\guide.txt"));
    UF_CHECK(location.valid());
    UF_CHECK(location.archive == temp.child(L"bundle.zip"));
    UF_CHECK(location.internal == L"docs\\guide.txt");
}

UF_TEST(archive_location_accepts_the_archive_root) {
    TempDirectory temp;
    UF_CHECK(temp.write_file(L"Mixed.ZIP", "PK"));

    const ArchiveLocation location = locate_archive(temp.child(L"Mixed.ZIP"));
    UF_CHECK(location.valid());
    UF_CHECK(location.archive == temp.child(L"Mixed.ZIP"));
    UF_CHECK(location.internal.empty());
}

UF_TEST(archive_location_ignores_real_folders_named_zip) {
    TempDirectory temp;
    UF_CHECK(temp.make_directory(L"folder.zip"));

    UF_CHECK(!locate_archive(temp.child(L"folder.zip\\inner")).valid());
}

UF_TEST(archive_location_requires_a_zip_extension) {
    TempDirectory temp;
    UF_CHECK(temp.write_file(L"bundle.rar", "RAR"));

    UF_CHECK(!locate_archive(temp.child(L"bundle.rar\\docs")).valid());
}
