#pragma once

#include "ui/rendering/icons.h"
#include "ui/rendering/renderer.h"
#include "ui/theme/theme.h"

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace uf::ui {

struct TabStripItem {
    std::wstring title;
    Icon icon = Icon::Folder;
    bool active = false;
};

class TabStrip {
public:
    struct Callbacks {
        std::function<void(std::size_t)> select_tab;
        std::function<void(std::size_t)> close_tab;
        std::function<void()> new_tab;
        std::function<void(std::size_t, std::size_t)> move_tab;
        std::function<void(std::size_t, D2D1_POINT_2F)> context_menu;
    };

    void SetCallbacks(Callbacks callbacks);
    void SetTabs(std::vector<TabStripItem> tabs, std::size_t active);
    void SetDropIndex(int index);
    /// Draws a keyboard focus ring around the active tab while Tab traversal
    /// is on the tab strip.
    void SetKeyboardFocus(bool focused);
    void Layout(D2D1_RECT_F bounds);
    void Paint(Renderer& renderer, const Theme& theme);

    bool OnMouseMove(float x, float y);
    bool OnMouseDown(float x, float y);
    bool OnMouseUp(float x, float y);
    bool OnMiddleClick(float x, float y);
    bool OnRightClick(float x, float y);
    bool OnMouseWheel(float delta);
    bool OnDoubleClick(float x, float y);
    void OnMouseLeave();
    /// Scrolls the tab row by a page. `direction` is -1 for older tabs and +1
    /// for newer ones. Returns whether the scroll position changed.
    bool ScrollPage(int direction);

    [[nodiscard]] D2D1_RECT_F bounds() const noexcept;
    [[nodiscard]] int TabIndexAt(float x, float y) const;
    [[nodiscard]] std::size_t tab_count() const noexcept;
    [[nodiscard]] D2D1_RECT_F tab_rect(std::size_t index) const;
    [[nodiscard]] D2D1_RECT_F new_tab_rect() const;
    [[nodiscard]] D2D1_RECT_F scroll_left_rect() const noexcept;
    [[nodiscard]] D2D1_RECT_F scroll_right_rect() const noexcept;
    [[nodiscard]] bool CanScrollLeft() const noexcept;
    [[nodiscard]] bool CanScrollRight() const noexcept;

private:
    enum class Part { None, Tab, Close, NewTab, ScrollLeft, ScrollRight };

    struct TabLayout {
        D2D1_RECT_F rect{};
        D2D1_RECT_F close_rect{};
    };

    struct Hit {
        Part part = Part::None;
        std::size_t index = 0;
    };

    void RebuildLayout();
    [[nodiscard]] Hit HitTest(float x, float y) const;
    [[nodiscard]] float MaxScroll() const;

    D2D1_RECT_F bounds_{};
    D2D1_RECT_F new_tab_rect_{};
    D2D1_RECT_F scroll_left_rect_{};
    D2D1_RECT_F scroll_right_rect_{};
    std::vector<TabLayout> layout_;
    std::vector<TabStripItem> items_;
    std::size_t active_ = 0;
    float scroll_ = 0.0f;
    float content_width_ = 0.0f;
    bool reveal_active_ = true;
    Hit hovered_;
    Hit pressed_;
    bool drag_candidate_ = false;
    bool dragging_ = false;
    float drag_start_x_ = 0.0f;
    std::size_t drag_index_ = 0;
    int drop_index_ = -1;
    bool keyboard_focus_ = false;
    Callbacks callbacks_;
};

} // namespace uf::ui
