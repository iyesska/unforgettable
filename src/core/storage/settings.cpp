#include "core/storage/settings.h"

#include "core/filesystem/path_utils.h"

#include <windows.h>

#include <algorithm>
#include <filesystem>
#include <limits>
#include <vector>

namespace uf::core {
namespace {

constexpr wchar_t kSection[] = L"general";
constexpr int kMaxFolderViews = 64;
constexpr int kMaxColumnWidth = 4096;

std::wstring executable_directory() {
    std::wstring buffer(1024, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return {};
        }
        if (length < buffer.size()) {
            buffer.resize(length);
            break;
        }
        buffer.resize(buffer.size() * 2);
    }
    try {
        return std::filesystem::path(buffer).parent_path().wstring();
    } catch (...) {
        return {};
    }
}

std::wstring read_string(const std::wstring& path, const wchar_t* key, const wchar_t* fallback) {
    std::wstring buffer(32768, L'\0');
    const DWORD copied = GetPrivateProfileStringW(kSection, key, fallback, buffer.data(),
                                                  static_cast<DWORD>(buffer.size()), path.c_str());
    buffer.resize(std::min<std::size_t>(copied, buffer.size()));
    return buffer;
}

bool read_bool(const std::wstring& path, const wchar_t* key, bool fallback) {
    return GetPrivateProfileIntW(kSection, key, fallback ? 1 : 0, path.c_str()) != 0;
}

int read_int(const std::wstring& path, const wchar_t* key, int fallback) {
    return GetPrivateProfileIntW(kSection, key, fallback, path.c_str());
}

void write_value(const std::wstring& path, const wchar_t* key, const std::wstring& value) {
    WritePrivateProfileStringW(kSection, key, value.c_str(), path.c_str());
}

void write_value(const std::wstring& path, const wchar_t* key, const wchar_t* value) {
    WritePrivateProfileStringW(kSection, key, value, path.c_str());
}

std::wstring format_column_widths(const std::array<int, 4>& widths) {
    std::wstring value;
    for (std::size_t index = 0; index < widths.size(); ++index) {
        if (index != 0) {
            value.push_back(L',');
        }
        value += std::to_wstring(std::clamp(widths[index], 0, kMaxColumnWidth));
    }
    return value;
}

std::array<int, 4> parse_column_widths(std::wstring_view value) {
    std::array<int, 4> widths{ 0, 0, 0, 0 };
    std::size_t part = 0;
    std::size_t start = 0;
    while (part < widths.size() && start <= value.size()) {
        const std::size_t comma = value.find(L',', start);
        const std::size_t end = comma == std::wstring_view::npos ? value.size() : comma;
        const std::wstring_view token = value.substr(start, end - start);
        int parsed = 0;
        bool valid = !token.empty();
        for (const wchar_t character : token) {
            if (character < L'0' || character > L'9') {
                valid = false;
                break;
            }
            parsed = parsed * 10 + static_cast<int>(character - L'0');
            if (parsed > kMaxColumnWidth) {
                parsed = kMaxColumnWidth;
            }
        }
        if (valid) {
            widths[part] = parsed;
        }
        ++part;
        if (comma == std::wstring_view::npos) {
            break;
        }
        start = comma + 1;
    }
    return widths;
}

} // namespace

std::wstring_view theme_mode_id(ThemeMode mode) {
    switch (mode) {
    case ThemeMode::System:
        return L"system";
    case ThemeMode::Light:
        return L"light";
    case ThemeMode::Dark:
        return L"dark";
    }
    return L"system";
}

bool theme_mode_from_id(std::wstring_view id, ThemeMode& out) {
    if (id == L"system") {
        out = ThemeMode::System;
        return true;
    }
    if (id == L"light") {
        out = ThemeMode::Light;
        return true;
    }
    if (id == L"dark") {
        out = ThemeMode::Dark;
        return true;
    }
    return false;
}

std::wstring default_settings_path() {
    const std::wstring exe_dir = executable_directory();
    if (!exe_dir.empty()) {
        try {
            const std::filesystem::path base(exe_dir);
            if (std::filesystem::exists(base / L"unforgettable.portable")) {
                return (base / L"data" / L"settings.ini").wstring();
            }
        } catch (...) {
        }
    }

    std::wstring local_app_data(32768, L'\0');
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", local_app_data.data(),
                                                 static_cast<DWORD>(local_app_data.size()));
    if (length > 0 && length < local_app_data.size()) {
        local_app_data.resize(length);
        try {
            return (std::filesystem::path(local_app_data) / L"Unforgettable" / L"settings.ini").wstring();
        } catch (...) {
        }
    }

    if (!exe_dir.empty()) {
        return exe_dir + L"\\data\\settings.ini";
    }
    return L"settings.ini";
}

AppSettings load_settings(const std::wstring& path) {
    AppSettings settings;
    try {
        if (path.empty() || !std::filesystem::exists(path)) {
            return settings;
        }
    } catch (...) {
        return settings;
    }

    theme_mode_from_id(read_string(path, L"theme", L"system"), settings.theme);
    language_from_id(read_string(path, L"language", L"system"), settings.language);
    settings.show_hidden = read_bool(path, L"show_hidden", false);
    settings.show_system = read_bool(path, L"show_system", false);
    settings.search_contents = read_bool(path, L"search_contents", false);
    settings.show_type_column = read_bool(path, L"show_type_column", true);
    settings.show_date_column = read_bool(path, L"show_date_column", true);
    settings.show_size_column = read_bool(path, L"show_size_column", true);
    settings.sort.ascending = read_bool(path, L"sort_ascending", true);
    settings.sort.folders_first = read_bool(path, L"folders_first", true);

    SortKey key = SortKey::Name;
    if (sort_key_from_id(read_string(path, L"sort_key", L"name"), key)) {
        settings.sort.key = key;
    }

    settings.last_path = read_string(path, L"last_path", L"");
    const int tab_count = std::clamp(read_int(path, L"tab_count", 0), 0, 32);
    settings.open_tabs.reserve(static_cast<std::size_t>(tab_count));
    for (int index = 0; index < tab_count; ++index) {
        const std::wstring tab_key = L"tab_" + std::to_wstring(index);
        std::wstring tab_path = read_string(path, tab_key.c_str(), L"");
        if (!tab_path.empty()) {
            settings.open_tabs.push_back(std::move(tab_path));
        }
    }
    settings.active_tab = std::max(0, read_int(path, L"active_tab", 0));

    const int favorite_count =
        std::clamp(read_int(path, L"favorite_count", 0), 0, 32);
    settings.favorites.reserve(static_cast<std::size_t>(favorite_count));
    for (int index = 0; index < favorite_count; ++index) {
        const std::wstring favorite_key = L"favorite_" + std::to_wstring(index);
        std::wstring favorite = read_string(path, favorite_key.c_str(), L"");
        if (!favorite.empty()) {
            settings.favorites.push_back(std::move(favorite));
        }
    }

    const int view_count =
        std::clamp(read_int(path, L"view_count", 0), 0, kMaxFolderViews);
    settings.folder_views.reserve(static_cast<std::size_t>(view_count));
    for (int index = 0; index < view_count; ++index) {
        const std::wstring prefix = L"view_" + std::to_wstring(index);
        std::wstring view_path = read_string(path, (prefix + L"_path").c_str(), L"");
        if (view_path.empty()) {
            continue;
        }
        FolderView view;
        view.path = std::move(view_path);
        view.column_widths =
            parse_column_widths(read_string(path, (prefix + L"_widths").c_str(), L""));
        settings.folder_views.push_back(std::move(view));
    }

    settings.window_width_dip = std::max(0, read_int(path, L"window_width", 0));
    settings.window_height_dip = std::max(0, read_int(path, L"window_height", 0));
    settings.sidebar_width_dip = std::clamp(read_int(path, L"sidebar_width", 0), 0, 720);
    settings.sidebar_visible = read_bool(path, L"sidebar_visible", true);
    settings.split_ratio_percent =
        std::clamp(read_int(path, L"split_ratio", 50), 20, 80);
    settings.split_visible = read_bool(path, L"split_visible", false);
    settings.split_path = read_string(path, L"split_path", L"");
    constexpr int kMissingPosition = std::numeric_limits<int>::min();
    const int window_x = read_int(path, L"window_x", kMissingPosition);
    const int window_y = read_int(path, L"window_y", kMissingPosition);
    if (window_x != kMissingPosition && window_y != kMissingPosition) {
        settings.window_x = window_x;
        settings.window_y = window_y;
        settings.has_window_position = true;
    }
    settings.maximized = read_bool(path, L"maximized", false);
    return settings;
}

bool save_settings(const std::wstring& path, const AppSettings& settings) {
    if (path.empty()) {
        return false;
    }
    try {
        const std::filesystem::path fs_path(path);
        if (fs_path.has_parent_path()) {
            std::filesystem::create_directories(fs_path.parent_path());
        }
    } catch (...) {
        return false;
    }

    write_value(path, L"theme", std::wstring(theme_mode_id(settings.theme)));
    write_value(path, L"language", std::wstring(language_id(settings.language)));
    write_value(path, L"show_hidden", settings.show_hidden ? L"1" : L"0");
    write_value(path, L"show_system", settings.show_system ? L"1" : L"0");
    write_value(path, L"search_contents", settings.search_contents ? L"1" : L"0");
    write_value(path, L"show_type_column", settings.show_type_column ? L"1" : L"0");
    write_value(path, L"show_date_column", settings.show_date_column ? L"1" : L"0");
    write_value(path, L"show_size_column", settings.show_size_column ? L"1" : L"0");
    write_value(path, L"sort_key", std::wstring(sort_key_id(settings.sort.key)));
    write_value(path, L"sort_ascending", settings.sort.ascending ? L"1" : L"0");
    write_value(path, L"folders_first", settings.sort.folders_first ? L"1" : L"0");
    write_value(path, L"last_path", settings.last_path);
    write_value(path, L"tab_count", std::to_wstring(settings.open_tabs.size()));
    for (std::size_t index = 0; index < settings.open_tabs.size(); ++index) {
        const std::wstring tab_key = L"tab_" + std::to_wstring(index);
        write_value(path, tab_key.c_str(), settings.open_tabs[index]);
    }
    write_value(path, L"active_tab", std::to_wstring(settings.active_tab));
    const std::size_t favorite_count = std::min<std::size_t>(settings.favorites.size(), 32);
    write_value(path, L"favorite_count", std::to_wstring(favorite_count));
    for (std::size_t index = 0; index < favorite_count; ++index) {
        const std::wstring key = L"favorite_" + std::to_wstring(index);
        write_value(path, key.c_str(), settings.favorites[index]);
    }
    for (std::size_t index = favorite_count; index < 32; ++index) {
        const std::wstring key = L"favorite_" + std::to_wstring(index);
        WritePrivateProfileStringW(kSection, key.c_str(), nullptr, path.c_str());
    }
    const std::size_t view_count =
        std::min<std::size_t>(settings.folder_views.size(), kMaxFolderViews);
    write_value(path, L"view_count", std::to_wstring(view_count));
    for (std::size_t index = 0; index < view_count; ++index) {
        const std::wstring prefix = L"view_" + std::to_wstring(index);
        write_value(path, (prefix + L"_path").c_str(), settings.folder_views[index].path);
        write_value(path, (prefix + L"_widths").c_str(),
                    format_column_widths(settings.folder_views[index].column_widths));
    }
    for (std::size_t index = view_count; index < static_cast<std::size_t>(kMaxFolderViews);
         ++index) {
        const std::wstring prefix = L"view_" + std::to_wstring(index);
        WritePrivateProfileStringW(kSection, (prefix + L"_path").c_str(), nullptr, path.c_str());
        WritePrivateProfileStringW(kSection, (prefix + L"_widths").c_str(), nullptr,
                                   path.c_str());
    }
    write_value(path, L"window_width", std::to_wstring(settings.window_width_dip));
    write_value(path, L"window_height", std::to_wstring(settings.window_height_dip));
    write_value(path, L"sidebar_width", std::to_wstring(settings.sidebar_width_dip));
    write_value(path, L"sidebar_visible", settings.sidebar_visible ? L"1" : L"0");
    write_value(path, L"split_ratio", std::to_wstring(settings.split_ratio_percent));
    write_value(path, L"split_visible", settings.split_visible ? L"1" : L"0");
    write_value(path, L"split_path", settings.split_path);
    if (settings.has_window_position) {
        write_value(path, L"window_x", std::to_wstring(settings.window_x));
        write_value(path, L"window_y", std::to_wstring(settings.window_y));
    } else {
        WritePrivateProfileStringW(kSection, L"window_x", nullptr, path.c_str());
        WritePrivateProfileStringW(kSection, L"window_y", nullptr, path.c_str());
    }
    write_value(path, L"maximized", settings.maximized ? L"1" : L"0");

    // Flush the profile cache now so a crash immediately after a settings change
    // does not discard the value.
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, path.c_str());
    return true;
}

bool move_favorite(std::vector<std::wstring>& favorites, const std::wstring& path,
                   int direction) {
    if (favorites.size() < 2 || direction == 0) {
        return false;
    }
    const auto found = std::find_if(
        favorites.begin(), favorites.end(),
        [&path](const std::wstring& favorite) { return paths_equal(favorite, path); });
    if (found == favorites.end()) {
        return false;
    }
    const std::size_t index = static_cast<std::size_t>(found - favorites.begin());
    const std::size_t target =
        direction < 0 ? (index == 0 ? 0 : index - 1)
                      : (index + 1 < favorites.size() ? index + 1 : index);
    if (target == index) {
        return false;
    }
    std::swap(favorites[index], favorites[target]);
    return true;
}

} // namespace uf::core
