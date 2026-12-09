#pragma once

#include "ui/rendering/icons.h"
#include "ui/rendering/renderer.h"
#include "ui/theme/theme.h"
#include "ui/ui_geometry.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace uf::ui {

struct SidebarItem {
    std::wstring label;
    std::wstring path;
    Icon icon = Icon::Folder;
    bool is_drive = false;
    bool is_favorite = false;
    bool is_network = false;
    std::uint64_t free_bytes = 0;
    std::uint64_t total_bytes = 0;
};

class Sidebar {
public:
    struct Callbacks {
        std::function<void(const std::wstring&)> open_path;
        std::function<void(const std::wstring&, D2D1_POINT_2F)> context_menu;
    };

    void SetCallbacks(Callbacks callbacks);
    void SetItems(std::vector<SidebarItem> items, std::wstring current_path);
    void SetCurrentPath(std::wstring path);
    void SetDropPath(std::wstring path);
    /// Paints the keyboard cursor row while Tab traversal is on the sidebar.
    void SetKeyboardFocus(bool focused);
    /// Puts the keyboard cursor on the item matching the current folder, or on
    /// the first item when the folder is not listed.
    void FocusCurrent();
    /// Puts the keyboard cursor on the row under the pointer.
    bool FocusAt(float x, float y);
    void FocusItem(std::size_t item_index);
    void FocusFirst();
    void FocusLast();
    /// Moves the keyboard cursor by one row and keeps it inside the viewport.
    bool MoveFocus(int direction);
    bool ActivateFocused();
    void Layout(D2D1_RECT_F bounds);
    void Paint(Renderer& renderer, const Theme& theme);

    bool OnMouseMove(float x, float y);
    bool OnMouseDown(float x, float y);
    bool OnMouseUp(float x, float y);
    bool OnRightClick(float x, float y);
    bool OnMouseWheel(float delta);
    void OnMouseLeave();

    [[nodiscard]] D2D1_RECT_F bounds() const noexcept;
    [[nodiscard]] std::wstring PathAt(float x, float y) const;
    [[nodiscard]] const std::vector<SidebarItem>& items() const noexcept;
    [[nodiscard]] D2D1_RECT_F item_rect(std::size_t index) const;
    [[nodiscard]] int focused_item() const noexcept;

private:
    struct Row {
        D2D1_RECT_F rect{};
        std::size_t item_index = 0;
    };

    void RebuildLayout();
    void EnsureFocusVisible();
    [[nodiscard]] int HitTest(float x, float y) const;

    D2D1_RECT_F bounds_{};
    std::vector<SidebarItem> items_;
    std::vector<Row> rows_;
    D2D1_RECT_F places_header_{};
    D2D1_RECT_F favorites_header_{};
    D2D1_RECT_F drives_header_{};
    D2D1_RECT_F network_header_{};
    bool has_favorites_ = false;
    bool has_network_ = false;
    float scroll_ = 0.0f;
    float content_height_ = 0.0f;
    std::wstring current_path_;
    std::wstring drop_path_;
    int hovered_ = -1;
    int pressed_ = -1;
    int focus_index_ = -1;
    bool keyboard_focus_ = false;
    Callbacks callbacks_;
};

} // namespace uf::ui
