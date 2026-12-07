#include "core/filesystem/format_utils.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace uf::core {
namespace {

SYSTEMTIME local_system_time(std::uint64_t ticks) {
    FILETIME utc{};
    utc.dwLowDateTime = static_cast<DWORD>(ticks & 0xFFFFFFFFULL);
    utc.dwHighDateTime = static_cast<DWORD>(ticks >> 32U);
    FILETIME local{};
    SYSTEMTIME st{};
    if (FileTimeToLocalFileTime(&utc, &local) && FileTimeToSystemTime(&local, &st)) {
        return st;
    }
    return {};
}

// Days since 1970-01-01 for a Gregorian date. Comparing day numbers avoids
// timezone and DST errors when deciding between "Today" and "Yesterday".
std::int64_t civil_day_number(int year, unsigned month, unsigned day) {
    year -= month <= 2 ? 1 : 0;
    const int era = (year >= 0 ? year : year - 399) / 400;
    const unsigned year_of_era = static_cast<unsigned>(year - era * 400);
    const unsigned day_of_year =
        (153U * (month + (month > 2 ? -3 : 9)) + 2U) / 5U + day - 1U;
    const unsigned day_of_era =
        year_of_era * 365U + year_of_era / 4U - year_of_era / 100U + day_of_year;
    return static_cast<std::int64_t>(era) * 146097 + static_cast<std::int64_t>(day_of_era) -
           719468;
}

// The interface is written in English, so dates follow it rather than the
// system locale. Anything else produces lines like "Yesterday, 01:05 p.m."
// next to English column headers.
std::wstring format_time(const SYSTEMTIME& st) {
    wchar_t buffer[64]{};
    int count = GetTimeFormatEx(L"en-US", TIME_NOSECONDS, &st, L"h:mm tt", buffer,
                                static_cast<int>(std::size(buffer)) - 1);
    if (count <= 0) {
        return L"--:--";
    }
    // GetTimeFormatEx includes the terminating null in its return value.
    return std::wstring(buffer);
}

std::wstring format_date(const SYSTEMTIME& st) {
    wchar_t buffer[128]{};
    int count = GetDateFormatEx(L"en-US", 0, &st, L"MMM d, yyyy", buffer,
                                static_cast<int>(std::size(buffer)) - 1, nullptr);
    if (count <= 0) {
        return L"--";
    }
    // GetDateFormatEx includes the terminating null in its return value.
    return std::wstring(buffer);
}

} // namespace

std::wstring format_file_size(std::uint64_t bytes) {
    constexpr std::array<const wchar_t*, 6> units{ L"B", L"KB", L"MB", L"GB", L"TB", L"PB" };
    if (bytes < 1024ULL) {
        return std::to_wstring(bytes) + L" B";
    }

    double value = static_cast<double>(bytes);
    std::size_t unit = 0;
    while (value >= 1024.0 && unit + 1 < units.size()) {
        value /= 1024.0;
        ++unit;
    }

    const int decimals = value < 10.0 ? 1 : 0;
    wchar_t buffer[64]{};
    swprintf_s(buffer, L"%.*f %s", decimals, value, units[unit]);
    return buffer;
}

std::wstring format_item_count(std::size_t count) {
    return std::to_wstring(count) + (count == 1 ? L" item" : L" items");
}

std::wstring format_filetime(std::uint64_t filetime_ticks) {
    if (filetime_ticks == 0) {
        return L"\u2014";
    }

    const SYSTEMTIME st = local_system_time(filetime_ticks);
    if (st.wYear == 0) {
        return L"\u2014";
    }

    SYSTEMTIME now{};
    GetLocalTime(&now);

    const std::int64_t day_difference =
        civil_day_number(now.wYear, now.wMonth, now.wDay) -
        civil_day_number(st.wYear, st.wMonth, st.wDay);

    if (day_difference == 0) {
        return L"Today, " + format_time(st);
    }
    if (day_difference == 1) {
        return L"Yesterday, " + format_time(st);
    }

    return format_date(st) + L", " + format_time(st);
}

std::wstring format_percent(double value) {
    if (!std::isfinite(value) || value < 0.0) {
        value = 0.0;
    }
    if (value < 0.05) {
        value = 0.0;
    }
    wchar_t buffer[32]{};
    swprintf_s(buffer, L"%.1f%%", value);
    return buffer;
}

std::wstring lowercase_ascii(std::wstring_view input) {
    std::wstring result(input);
    std::ranges::transform(result, result.begin(), [](wchar_t ch) {
        return (ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch - L'A' + L'a') : ch;
    });
    return result;
}

} // namespace uf::core
