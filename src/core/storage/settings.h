#pragma once

#include "core/filesystem/directory_listing.h"
#include "core/text/localization.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace uf::core {

enum class ThemeMode {
    System,
    Light,
    Dark,
};

std::wstring_view theme_mode_id(ThemeMode mode);
bool theme_mode_from_id(std::wstring_view id, ThemeMode& out);

/// Column widths remembered for one folder, in device-independent pixels.
struct FolderView {
    std::wstring path;
    std::array<int, 4> column_widths{ 0, 0, 0, 0 };

    [[nodiscard]] bool operator==(const FolderView&) const = default;
};

struct AppSettings {
    ThemeMode theme = ThemeMode::System;
    Language language = Language::System;
    bool show_hidden = false;
    bool show_system = false;
    bool search_contents = false;
    bool show_type_column = true;
    bool show_date_column = true;
    bool show_size_column = true;
    SortSpec sort{};
    std::wstring last_path;
    std::vector<std::wstring> open_tabs;
    int active_tab = 0;
    std::vector<std::wstring> favorites;
    std::vector<FolderView> folder_views;
    int window_width_dip = 0;
    int window_height_dip = 0;
    /// Normal window position in physical screen pixels, restored only when it
    /// still intersects a monitor work area.
    int window_x = 0;
    int window_y = 0;
    bool has_window_position = false;
    /// Sidebar width in device-independent pixels; 0 keeps the automatic width.
    int sidebar_width_dip = 0;
    bool sidebar_visible = true;
    /// Split-view divider position as a percentage of the content width.
    int split_ratio_percent = 50;
    /// Reopens split view at launch with `split_path` in the second pane.
    bool split_visible = false;
    std::wstring split_path;
    bool maximized = false;
};

/// Moves the favorite matching `path` one slot toward the start (direction < 0)
/// or the end (direction > 0). Returns true only when the order changed.
bool move_favorite(std::vector<std::wstring>& favorites, const std::wstring& path, int direction);

/// Uses a portable data directory when a file named "unforgettable.portable"
/// sits next to the executable; otherwise %LOCALAPPDATA%\Unforgettable.
std::wstring default_settings_path();

AppSettings load_settings(const std::wstring& path);
bool save_settings(const std::wstring& path, const AppSettings& settings);

} // namespace uf::core
