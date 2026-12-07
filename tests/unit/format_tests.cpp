#include "core/filesystem/format_utils.h"

#include "test_framework.h"

#include <windows.h>

#include <cstdint>
#include <string>

namespace {

std::uint64_t local_filetime(WORD year, WORD month, WORD day, WORD hour, WORD minute) {
    SYSTEMTIME local{};
    local.wYear = year;
    local.wMonth = month;
    local.wDay = day;
    local.wHour = hour;
    local.wMinute = minute;

    SYSTEMTIME utc{};
    FILETIME file_time{};
    if (TzSpecificLocalTimeToSystemTime(nullptr, &local, &utc) == FALSE ||
        SystemTimeToFileTime(&utc, &file_time) == FALSE) {
        return 0;
    }

    ULARGE_INTEGER ticks{};
    ticks.LowPart = file_time.dwLowDateTime;
    ticks.HighPart = file_time.dwHighDateTime;
    return ticks.QuadPart;
}

} // namespace

UF_TEST(file_size_formatting) {
    UF_CHECK(uf::core::format_file_size(0) == L"0 B");
    UF_CHECK(uf::core::format_file_size(1023) == L"1023 B");
    UF_CHECK(uf::core::format_file_size(1024) == L"1.0 KB");
    UF_CHECK(uf::core::format_file_size(1536) == L"1.5 KB");
    UF_CHECK(uf::core::format_file_size(1024ULL * 1024ULL) == L"1.0 MB");
    UF_CHECK(uf::core::format_file_size(10ULL * 1024ULL * 1024ULL) == L"10 MB");
}

UF_TEST(item_count_formatting) {
    UF_CHECK(uf::core::format_item_count(0) == L"0 items");
    UF_CHECK(uf::core::format_item_count(1) == L"1 item");
    UF_CHECK(uf::core::format_item_count(12) == L"12 items");
}

UF_TEST(percentage_formatting_is_clamped) {
    UF_CHECK(uf::core::format_percent(-4.0) == L"0.0%");
    UF_CHECK(uf::core::format_percent(0.0) == L"0.0%");
    UF_CHECK(uf::core::format_percent(12.34) == L"12.3%");
    UF_CHECK(uf::core::format_percent(100.0) == L"100.0%");
}

UF_TEST(filetime_zero_is_an_em_dash) {
    UF_CHECK(uf::core::format_filetime(0) == L"\u2014");
}

UF_TEST(filetime_dates_are_english) {
    const std::uint64_t ticks = local_filetime(2020, 1, 2, 15, 4);
    UF_REQUIRE(ticks != 0);
    const std::wstring text = uf::core::format_filetime(ticks);
    UF_CHECK(text == L"Jan 2, 2020, 3:04 PM");
}
