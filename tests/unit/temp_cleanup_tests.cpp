#include "platform/windows/file_operations.h"

#include "test_framework.h"
#include "test_helpers.h"

#include <filesystem>
#include <string>

namespace {

// 0xFFFFFFFF is never a valid process id, so OpenProcess fails with
// ERROR_INVALID_PARAMETER and the cleanup treats the folder as abandoned.
constexpr wchar_t kDeadPid[] = L"4294967295";

bool exists(const std::wstring& path) {
    std::error_code error;
    return std::filesystem::exists(path, error) && !error;
}

} // namespace

UF_TEST(temp_cleanup_removes_folders_from_dead_processes) {
    uf::test::TempDirectory temp;
    UF_REQUIRE(temp.make_directory(L"Unforgettable"));

    const std::wstring edit_name =
        std::wstring(L"edit-") + kDeadPid + L"-1000-0";
    const std::wstring drag_name =
        std::wstring(L"drag-") + kDeadPid + L"-1000-0";
    const std::wstring live_name =
        L"edit-" + std::to_wstring(GetCurrentProcessId()) + L"-1-0";
    const std::wstring invalid_name = L"edit-not-a-pid-1-0";
    const std::wstring unrelated_name =
        std::wstring(L"other-") + kDeadPid + L"-1-0";

    for (const std::wstring& name : { edit_name, drag_name, live_name, invalid_name,
                                      unrelated_name }) {
        UF_REQUIRE(temp.make_directory(L"Unforgettable\\" + name));
    }

    uf::platform::cleanup_stale_temporary_folders(temp.path());

    UF_CHECK(!exists(temp.child(L"Unforgettable\\" + edit_name)));
    UF_CHECK(!exists(temp.child(L"Unforgettable\\" + drag_name)));
    UF_CHECK(exists(temp.child(L"Unforgettable\\" + live_name)));
    UF_CHECK(exists(temp.child(L"Unforgettable\\" + invalid_name)));
    UF_CHECK(exists(temp.child(L"Unforgettable\\" + unrelated_name)));
}

UF_TEST(temp_cleanup_ignores_a_missing_root) {
    uf::test::TempDirectory temp;
    uf::platform::cleanup_stale_temporary_folders(temp.path());
    uf::platform::cleanup_stale_temporary_folders(L"");
    UF_CHECK(temp.make_directory(L"Unforgettable"));
}
