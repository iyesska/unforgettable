#include "test_framework.h"
#include "test_helpers.h"

#include "core/filesystem/directory_enumerator.h"
#include "core/filesystem/path_utils.h"

#include <windows.h>

#include <algorithm>
#include <string>

using namespace uf::core;
using uf::test::TempDirectory;

namespace {

const FileEntry* find_entry(const EnumerationResult& result, const std::wstring& name) {
    const auto it = std::find_if(result.entries.begin(), result.entries.end(),
                                 [&](const FileEntry& entry) { return entry.name == name; });
    return it == result.entries.end() ? nullptr : &*it;
}

} // namespace

UF_TEST(enumerate_real_directory) {
    TempDirectory temp;
    UF_REQUIRE(temp.write_file(L"alpha.txt", std::string(12, 'a')));
    UF_REQUIRE(temp.write_file(L"caf\u00e9_\u6587\u4ef6.txt", "unicode"));
    UF_REQUIRE(temp.make_directory(L"Subfolder"));

    const EnumerationResult result =
        DirectoryEnumerator::Enumerate(temp.path(), EnumerationOptions{});

    UF_CHECK(result.error_code == ERROR_SUCCESS);
    UF_CHECK(result.error_message.empty());
    UF_CHECK(!result.canceled);
    UF_CHECK(result.entries.size() == 3);

    const FileEntry* alpha = find_entry(result, L"alpha.txt");
    UF_REQUIRE(alpha != nullptr);
    UF_CHECK(!alpha->is_directory);
    UF_CHECK(alpha->size == 12);

    const FileEntry* unicode = find_entry(result, L"caf\u00e9_\u6587\u4ef6.txt");
    UF_REQUIRE(unicode != nullptr);
    UF_CHECK(!unicode->is_directory);

    const FileEntry* folder = find_entry(result, L"Subfolder");
    UF_REQUIRE(folder != nullptr);
    UF_CHECK(folder->is_directory);
}

UF_TEST(enumerate_hides_hidden_and_system_by_default) {
    TempDirectory temp;
    UF_REQUIRE(temp.write_file(L"visible.txt", "visible"));
    UF_REQUIRE(temp.write_file(L"hidden.txt", "hidden"));
    UF_REQUIRE(temp.set_attributes(L"hidden.txt", FILE_ATTRIBUTE_HIDDEN));
    UF_REQUIRE(temp.write_file(L"system.dat", "system"));
    UF_REQUIRE(temp.set_attributes(L"system.dat", FILE_ATTRIBUTE_SYSTEM));

    const auto visible = DirectoryEnumerator::Enumerate(temp.path(), EnumerationOptions{});
    UF_CHECK(visible.entries.size() == 1);
    UF_CHECK(find_entry(visible, L"visible.txt") != nullptr);

    EnumerationOptions with_hidden;
    with_hidden.include_hidden = true;
    const auto hidden = DirectoryEnumerator::Enumerate(temp.path(), with_hidden);
    UF_CHECK(hidden.entries.size() == 2);
    UF_CHECK(find_entry(hidden, L"hidden.txt") != nullptr);
    UF_CHECK(find_entry(hidden, L"system.dat") == nullptr);

    EnumerationOptions everything;
    everything.include_hidden = true;
    everything.include_system = true;
    const auto all = DirectoryEnumerator::Enumerate(temp.path(), everything);
    UF_CHECK(all.entries.size() == 3);
    UF_CHECK(find_entry(all, L"system.dat") != nullptr);
}

UF_TEST(enumerate_missing_directory_returns_error) {
    TempDirectory temp;
    const std::wstring missing = temp.child(L"does-not-exist");
    const auto result = DirectoryEnumerator::Enumerate(missing, EnumerationOptions{});
    UF_CHECK(result.error_code != ERROR_SUCCESS);
    UF_CHECK(!result.error_message.empty());
    UF_CHECK(result.entries.empty());
}

UF_TEST(enumerate_can_be_cancelled) {
    TempDirectory temp;
    for (int index = 0; index < 120; ++index) {
        UF_REQUIRE(temp.write_file(L"file-" + std::to_wstring(index) + L".dat", "x"));
    }
    int calls = 0;
    const auto result = DirectoryEnumerator::Enumerate(temp.path(), EnumerationOptions{}, [&] {
        ++calls;
        return true;
    });
    UF_CHECK(result.canceled);
    UF_CHECK(calls > 0);
}

UF_TEST(enumerate_requires_canonical_non_empty_path) {
    const auto result = DirectoryEnumerator::Enumerate(L"", EnumerationOptions{});
    UF_CHECK(result.error_code == ERROR_INVALID_PARAMETER);
    UF_CHECK(!result.error_message.empty());
}
