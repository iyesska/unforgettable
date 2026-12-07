#include "core/storage/settings.h"

#include <windows.h>

#include <algorithm>
#include <filesystem>
#include <vector>

namespace uf::core {
namespace {

constexpr wchar_t kSection[] = L"general";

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
    settings.show_hidden = read_bool(path, L"show_hidden", false);
    settings.show_system = read_bool(path, L"show_system", false);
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
    settings.window_width_dip = std::max(0, read_int(path, L"window_width", 0));
    settings.window_height_dip = std::max(0, read_int(path, L"window_height", 0));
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
    write_value(path, L"show_hidden", settings.show_hidden ? L"1" : L"0");
    write_value(path, L"show_system", settings.show_system ? L"1" : L"0");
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
    write_value(path, L"window_width", std::to_wstring(settings.window_width_dip));
    write_value(path, L"window_height", std::to_wstring(settings.window_height_dip));
    write_value(path, L"maximized", settings.maximized ? L"1" : L"0");

    // Flush the profile cache now so a crash immediately after a settings change
    // does not discard the value.
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, path.c_str());
    return true;
}

} // namespace uf::core
