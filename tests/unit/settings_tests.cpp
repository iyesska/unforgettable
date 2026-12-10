#include "test_framework.h"
#include "test_helpers.h"

#include "core/storage/settings.h"

using namespace uf::core;
using uf::test::TempDirectory;

UF_TEST(settings_roundtrip) {
    TempDirectory temp;
    const std::wstring path = temp.child(L"settings.ini");

    AppSettings original;
    original.theme = ThemeMode::Dark;
    original.language = Language::Spanish;
    original.show_hidden = true;
    original.show_system = false;
    original.search_contents = true;
    original.show_type_column = false;
    original.show_date_column = true;
    original.show_size_column = false;
    original.sort.key = SortKey::Size;
    original.sort.ascending = false;
    original.sort.folders_first = false;
    original.window_width_dip = 1280;
    original.window_height_dip = 800;
    original.sidebar_width_dip = 320;
    original.sidebar_visible = false;
    original.split_ratio_percent = 65;
    original.split_visible = true;
    original.split_path = L"D:\\Projects";
    original.maximized = true;
    original.open_tabs = { L"C:\\Windows", L"C:\\Users", L"D:\\Projects" };
    original.active_tab = 2;
    original.favorites = { L"C:\\Users\\yessk\\Documents", L"D:\\Projects" };

    UF_REQUIRE(save_settings(path, original));
    const AppSettings loaded = load_settings(path);

    UF_CHECK(loaded.theme == ThemeMode::Dark);
    UF_CHECK(loaded.language == Language::Spanish);
    UF_CHECK(loaded.show_hidden);
    UF_CHECK(!loaded.show_system);
    UF_CHECK(loaded.search_contents);
    UF_CHECK(!loaded.show_type_column);
    UF_CHECK(loaded.show_date_column);
    UF_CHECK(!loaded.show_size_column);
    UF_CHECK(loaded.sort.key == SortKey::Size);
    UF_CHECK(!loaded.sort.ascending);
    UF_CHECK(!loaded.sort.folders_first);
    UF_CHECK(loaded.window_width_dip == 1280);
    UF_CHECK(loaded.window_height_dip == 800);
    UF_CHECK(loaded.sidebar_width_dip == 320);
    UF_CHECK(!loaded.sidebar_visible);
    UF_CHECK(loaded.split_ratio_percent == 65);
    UF_CHECK(loaded.split_visible);
    UF_CHECK(loaded.split_path == L"D:\\Projects");
    UF_CHECK(loaded.maximized);
    UF_REQUIRE(loaded.open_tabs.size() == 3);
    UF_CHECK(loaded.open_tabs[0] == L"C:\\Windows");
    UF_CHECK(loaded.open_tabs[1] == L"C:\\Users");
    UF_CHECK(loaded.open_tabs[2] == L"D:\\Projects");
    UF_CHECK(loaded.active_tab == 2);
    UF_REQUIRE(loaded.favorites.size() == 2);
    UF_CHECK(loaded.favorites[0] == L"C:\\Users\\yessk\\Documents");
    UF_CHECK(loaded.favorites[1] == L"D:\\Projects");
}

UF_TEST(settings_window_position_roundtrip) {
    TempDirectory temp;
    const std::wstring path = temp.child(L"settings.ini");

    AppSettings original;
    original.has_window_position = true;
    original.window_x = -1720;
    original.window_y = 140;

    UF_REQUIRE(save_settings(path, original));
    const AppSettings loaded = load_settings(path);

    UF_CHECK(loaded.has_window_position);
    UF_CHECK(loaded.window_x == -1720);
    UF_CHECK(loaded.window_y == 140);
}

UF_TEST(settings_window_position_clears_stale_keys) {
    TempDirectory temp;
    const std::wstring path = temp.child(L"settings.ini");
    WritePrivateProfileStringW(L"general", L"window_x", L"10", path.c_str());
    WritePrivateProfileStringW(L"general", L"window_y", L"20", path.c_str());

    AppSettings settings;
    UF_REQUIRE(save_settings(path, settings));
    const AppSettings loaded = load_settings(path);
    UF_CHECK(!loaded.has_window_position);
}

UF_TEST(settings_folder_views_roundtrip) {
    TempDirectory temp;
    const std::wstring path = temp.child(L"settings.ini");

    AppSettings original;
    original.folder_views = {
        { L"C:\\Windows", { 320, 140, 90, 168 } },
        { L"C:\\Users\\Me", { 260, 120, 80, 150 } },
    };

    UF_REQUIRE(save_settings(path, original));
    const AppSettings loaded = load_settings(path);

    UF_REQUIRE(loaded.folder_views.size() == 2);
    UF_CHECK(loaded.folder_views[0].path == L"C:\\Windows");
    UF_CHECK((loaded.folder_views[0].column_widths == std::array<int, 4>{ 320, 140, 90, 168 }));
    UF_CHECK(loaded.folder_views[1].path == L"C:\\Users\\Me");
    UF_CHECK((loaded.folder_views[1].column_widths == std::array<int, 4>{ 260, 120, 80, 150 }));
}

UF_TEST(settings_folder_views_reject_bad_widths) {
    TempDirectory temp;
    const std::wstring path = temp.child(L"settings.ini");

    AppSettings original;
    original.folder_views = { { L"C:\\Temp", { 300, 140, 86, 168 } } };
    UF_REQUIRE(save_settings(path, original));

    WritePrivateProfileStringW(L"general", L"view_0_widths", L"wide,120,80,99999", path.c_str());
    const AppSettings loaded = load_settings(path);

    UF_REQUIRE(loaded.folder_views.size() == 1);
    UF_CHECK((loaded.folder_views[0].column_widths == std::array<int, 4>{ 0, 120, 80, 4096 }));
}

UF_TEST(settings_missing_file_returns_defaults) {
    TempDirectory temp;
    const AppSettings settings = load_settings(temp.child(L"absent.ini"));
    UF_CHECK(settings.theme == ThemeMode::System);
    UF_CHECK(!settings.show_hidden);
    UF_CHECK(settings.show_type_column);
    UF_CHECK(settings.show_date_column);
    UF_CHECK(settings.show_size_column);
    UF_CHECK(settings.sort.key == SortKey::Name);
    UF_CHECK(settings.sort.ascending);
    UF_CHECK(settings.sort.folders_first);
    UF_CHECK(settings.sidebar_width_dip == 0);
    UF_CHECK(settings.sidebar_visible);
    UF_CHECK(!settings.split_visible);
    UF_CHECK(settings.split_path.empty());
    UF_CHECK(!settings.has_window_position);
}

UF_TEST(settings_split_ratio_is_clamped) {
    TempDirectory temp;
    const std::wstring path = temp.child(L"settings.ini");
    WritePrivateProfileStringW(L"general", L"split_ratio", L"5", path.c_str());
    UF_CHECK(load_settings(path).split_ratio_percent == 20);
    WritePrivateProfileStringW(L"general", L"split_ratio", L"95", path.c_str());
    UF_CHECK(load_settings(path).split_ratio_percent == 80);
}

UF_TEST(settings_sidebar_width_is_clamped) {
    TempDirectory temp;
    const std::wstring path = temp.child(L"settings.ini");
    WritePrivateProfileStringW(L"general", L"sidebar_width", L"-40", path.c_str());
    UF_CHECK(load_settings(path).sidebar_width_dip == 0);
    WritePrivateProfileStringW(L"general", L"sidebar_width", L"5000", path.c_str());
    UF_CHECK(load_settings(path).sidebar_width_dip == 720);
}

UF_TEST(favorites_move_toward_either_end) {
    std::vector<std::wstring> favorites = { L"C:\\One", L"D:\\Two", L"E:\\Three" };

    UF_CHECK(move_favorite(favorites, L"d:\\two", -1));
    UF_CHECK(favorites[0] == L"D:\\Two");
    UF_CHECK(favorites[1] == L"C:\\One");

    UF_CHECK(move_favorite(favorites, L"D:\\Two", 1));
    UF_CHECK(favorites[1] == L"D:\\Two");
    UF_CHECK(favorites[2] == L"E:\\Three");

    UF_CHECK(!move_favorite(favorites, L"C:\\One", -1));
    UF_CHECK(!move_favorite(favorites, L"E:\\Three", 1));
    UF_CHECK(!move_favorite(favorites, L"F:\\Missing", 1));
    UF_CHECK(!move_favorite(favorites, L"D:\\Two", 0));
    UF_CHECK(favorites.size() == 3);
}

UF_TEST(theme_mode_ids) {
    ThemeMode mode = ThemeMode::System;
    UF_CHECK(theme_mode_from_id(L"dark", mode));
    UF_CHECK(mode == ThemeMode::Dark);
    UF_CHECK(theme_mode_from_id(L"light", mode));
    UF_CHECK(mode == ThemeMode::Light);
    UF_CHECK(!theme_mode_from_id(L"sepia", mode));
    UF_CHECK(theme_mode_id(ThemeMode::System) == L"system");
}

UF_TEST(sort_key_ids) {
    SortKey key = SortKey::Name;
    UF_CHECK(sort_key_from_id(L"date", key));
    UF_CHECK(key == SortKey::DateModified);
    UF_CHECK(sort_key_from_id(L"type", key));
    UF_CHECK(key == SortKey::Type);
    UF_CHECK(!sort_key_from_id(L"unknown", key));
    UF_CHECK(sort_key_id(SortKey::Size) == L"size");
}
