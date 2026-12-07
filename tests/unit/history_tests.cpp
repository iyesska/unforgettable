#include "test_framework.h"

#include "core/navigation/navigation_history.h"

using namespace uf::core;

UF_TEST(history_starts_with_one_location) {
    NavigationHistory history;
    history.Reset(L"C:\\");
    UF_CHECK(history.EntryCount() == 1);
    UF_CHECK(history.Current() == L"C:\\");
    UF_CHECK(!history.CanGoBack());
    UF_CHECK(!history.CanGoForward());
}

UF_TEST(history_push_and_back) {
    NavigationHistory history;
    history.Reset(L"C:\\");
    UF_CHECK(history.Push(L"C:\\Users"));
    UF_CHECK(history.Push(L"C:\\Users\\Public"));
    UF_CHECK(history.CanGoBack());
    UF_CHECK(!history.CanGoForward());

    auto back = history.Back();
    UF_REQUIRE(back.has_value());
    UF_CHECK(*back == L"C:\\Users");
    UF_CHECK(history.Current() == L"C:\\Users");
    UF_CHECK(history.CanGoForward());

    auto forward = history.Forward();
    UF_REQUIRE(forward.has_value());
    UF_CHECK(*forward == L"C:\\Users\\Public");
}

UF_TEST(history_duplicate_push_is_ignored) {
    NavigationHistory history;
    history.Reset(L"C:\\");
    UF_CHECK(!history.Push(L"C:\\"));
    UF_CHECK(!history.Push(L"c:\\"));
    UF_CHECK(history.EntryCount() == 1);
}

UF_TEST(history_truncates_forward_branch) {
    NavigationHistory history;
    history.Reset(L"C:\\");
    history.Push(L"C:\\One");
    history.Push(L"C:\\Two");
    UF_REQUIRE(history.Back().has_value());
    UF_CHECK(history.CanGoForward());

    UF_CHECK(history.Push(L"C:\\Three"));
    UF_CHECK(!history.CanGoForward());
    UF_CHECK(history.EntryCount() == 3);
    UF_CHECK(history.Current() == L"C:\\Three");

    UF_CHECK(history.Back().value() == L"C:\\One");
}
