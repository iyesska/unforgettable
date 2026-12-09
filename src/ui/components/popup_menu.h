#pragma once

#include "ui/rendering/icons.h"
#include "ui/rendering/renderer.h"
#include "ui/theme/theme.h"

#include <functional>
#include <string>
#include <vector>

namespace uf::ui {

struct MenuItem {
    int id = 0;
    std::wstring label;
    std::wstring shortcut;
    Icon icon = Icon::None;
    bool checked = false;
    bool enabled = true;
    bool separator = false;
    bool heading = false;
    bool danger = false;
    /// Checked and unchecked checkable items alike publish TogglePattern.
    bool checkable = false;
};

/// A custom-drawn popup menu. It lives inside the main window's render surface
/// so it follows the application theme, typography and DPI exactly.
class PopupMenu {
public:
    struct Callbacks {
        std::function<void(int)> command;
        std::function<void()> dismissed;
    };

    void SetCallbacks(Callbacks callbacks);

    void Show(Renderer& renderer, std::vector<MenuItem> items, D2D1_POINT_2F anchor,
              bool align_right = false, std::wstring heading = {}, std::wstring footer = {});
    void Hide();
    void Dismiss();

    [[nodiscard]] bool visible() const noexcept;
    [[nodiscard]] bool contains(float x, float y) const;
    [[nodiscard]] D2D1_RECT_F bounds() const noexcept;

    struct AccessibilityItem {
        std::size_t row = 0;
        std::wstring label;
        std::wstring shortcut;
        D2D1_RECT_F rect{};
        bool enabled = true;
        bool checked = false;
        bool toggleable = false;
        bool interactive = false;
        bool heading = false;
    };
    [[nodiscard]] std::vector<AccessibilityItem> accessibility_items() const;
    bool activate_item(std::size_t row);
    [[nodiscard]] const std::wstring& heading() const noexcept;

    void Paint(Renderer& renderer, const Theme& theme);
    bool OnMouseMove(float x, float y);
    bool OnMouseDown(float x, float y);
    bool OnMouseUp(float x, float y);
    bool OnKeyDown(UINT virtual_key);
    /// Scrolls the row viewport when the menu is taller than the window.
    bool OnMouseWheel(float delta);

private:
    struct Row {
        MenuItem item;
        D2D1_RECT_F rect{};
        bool interactive = false;
    };

    void Layout(Renderer& renderer);
    void Execute(int index);
    void MoveSelection(int direction);
    void EnsureKeyboardVisible(int index);
    [[nodiscard]] float viewport_top() const noexcept;
    [[nodiscard]] float viewport_bottom() const noexcept;
    [[nodiscard]] int HitTest(float x, float y) const;

    bool visible_ = false;
    std::vector<Row> rows_;
    std::wstring heading_;
    std::wstring footer_;
    D2D1_RECT_F bounds_{};
    float rows_height_ = 0.0f;
    float scroll_ = 0.0f;
    int hovered_ = -1;
    int pressed_ = -1;
    int keyboard_index_ = -1;
    bool keyboard_active_ = false;
    Callbacks callbacks_;
};

} // namespace uf::ui
