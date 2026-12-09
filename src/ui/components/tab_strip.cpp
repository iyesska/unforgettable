#include "ui/components/tab_strip.h"

#include "ui/ui_geometry.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace uf::ui {
namespace {
constexpr float kStripPadding = 12.0f;
constexpr float kTabGap = 4.0f;
constexpr float kTabTop = 7.0f;
constexpr float kTabHeight = 32.0f;
constexpr float kTabMinWidth = 112.0f;
constexpr float kTabMaxWidth = 210.0f;
constexpr float kNewTabSize = 28.0f;
constexpr float kCloseSize = 18.0f;
constexpr float kTitleSize = 12.0f;
constexpr float kScrollButtonWidth = 20.0f;
constexpr float kScrollButtonHeight = 24.0f;

D2D1_COLOR_F with_alpha(D2D1_COLOR_F color, float alpha) {
    color.a *= alpha;
    return color;
}

std::wstring elide_title(Renderer& renderer, std::wstring_view text, float max_width,
                         DWRITE_FONT_WEIGHT weight) {
    if (text.empty() || max_width <= 0.0f) {
        return {};
    }
    if (renderer.measure_text(text, kTitleSize, weight) <= max_width) {
        return std::wstring(text);
    }

    constexpr std::wstring_view kEllipsis = L"\u2026";
    const float ellipsis_width = renderer.measure_text(kEllipsis, kTitleSize, weight);
    if (ellipsis_width > max_width) {
        return {};
    }

    std::size_t low = 0;
    std::size_t high = text.size();
    while (low < high) {
        const std::size_t middle = (low + high + 1) / 2;
        const std::wstring candidate(text.substr(0, middle));
        if (renderer.measure_text(candidate, kTitleSize, weight) + ellipsis_width <= max_width) {
            low = middle;
        } else {
            high = middle - 1;
        }
    }
    return std::wstring(text.substr(0, low)) + std::wstring(kEllipsis);
}
} // namespace

void TabStrip::SetCallbacks(Callbacks callbacks) {
    callbacks_ = std::move(callbacks);
}

void TabStrip::SetKeyboardFocus(bool focused) {
    keyboard_focus_ = focused;
}

void TabStrip::SetDropIndex(int index) {
    drop_index_ = index >= 0 && static_cast<std::size_t>(index) < items_.size() ? index : -1;
}

int TabStrip::TabIndexAt(float x, float y) const {
    if (!contains(bounds_, x, y)) {
        return -1;
    }
    if ((CanScrollLeft() && contains(scroll_left_rect_, x, y)) ||
        (CanScrollRight() && contains(scroll_right_rect_, x, y))) {
        return -1;
    }
    for (std::size_t index = 0; index < layout_.size(); ++index) {
        if (contains(layout_[index].rect, x, y)) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

void TabStrip::SetTabs(std::vector<TabStripItem> tabs, std::size_t active) {
    items_ = std::move(tabs);
    active_ = items_.empty() ? 0 : std::min(active, items_.size() - 1);
    reveal_active_ = true;
    if (hovered_.index >= items_.size()) {
        hovered_ = {};
    }
    if (pressed_.index >= items_.size()) {
        pressed_ = {};
    }
    RebuildLayout();
}

void TabStrip::Layout(D2D1_RECT_F bounds) {
    bounds_ = bounds;
    reveal_active_ = true;
    RebuildLayout();
}

void TabStrip::RebuildLayout() {
    layout_.clear();
    new_tab_rect_ = {};
    scroll_left_rect_ = {};
    scroll_right_rect_ = {};
    content_width_ = 0.0f;

    const float tab_top = bounds_.top + kTabTop;
    const float view_left = bounds_.left + kStripPadding;
    const float pinned_plus_left =
        std::max(view_left, bounds_.right - kStripPadding - kNewTabSize);
    const float view_right = std::max(view_left, pinned_plus_left - 10.0f);
    const float available = std::max(0.0f, view_right - view_left);

    const auto place_new_tab = [&](float left) {
        new_tab_rect_ = D2D1::RectF(
            left, tab_top + (kTabHeight - kNewTabSize) * 0.5f, left + kNewTabSize,
            tab_top + (kTabHeight + kNewTabSize) * 0.5f);
    };

    const std::size_t count = items_.size();
    if (count == 0) {
        place_new_tab(view_left);
        return;
    }
    if (available <= 0.0f) {
        place_new_tab(pinned_plus_left);
        return;
    }

    const float projected =
        (available - kTabGap * static_cast<float>(count - 1)) / static_cast<float>(count);
    const float tab_width = std::clamp(projected, kTabMinWidth, kTabMaxWidth);
    content_width_ =
        static_cast<float>(count) * tab_width + kTabGap * static_cast<float>(count - 1);
    const float max_scroll = std::max(0.0f, content_width_ - available);
    scroll_ = std::clamp(scroll_, 0.0f, max_scroll);

    if (reveal_active_) {
        const float base_active_left =
            view_left + static_cast<float>(active_) * (tab_width + kTabGap);
        const float active_left = base_active_left - scroll_;
        const float active_right = active_left + tab_width;
        if (active_right > view_right) {
            scroll_ += active_right - view_right;
        } else if (active_left < view_left) {
            scroll_ -= view_left - active_left;
        }
        scroll_ = std::clamp(scroll_, 0.0f, max_scroll);
        reveal_active_ = false;
    }

    float x = view_left - scroll_;
    layout_.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
        TabLayout tab;
        tab.rect = D2D1::RectF(x, tab_top, x + tab_width, tab_top + kTabHeight);
        tab.close_rect = D2D1::RectF(tab.rect.right - kCloseSize - 6.0f,
                                      tab.rect.top + (kTabHeight - kCloseSize) * 0.5f,
                                      tab.rect.right - 6.0f,
                                      tab.rect.top + (kTabHeight + kCloseSize) * 0.5f);
        layout_.push_back(tab);
        x += tab_width + kTabGap;
    }

    const float last_tab_right = x - kTabGap;
    place_new_tab(
        std::min(std::max(view_left, last_tab_right + 6.0f), pinned_plus_left));

    const float scroll_top =
        tab_top + (kTabHeight - kScrollButtonHeight) * 0.5f;
    scroll_left_rect_ = D2D1::RectF(
        bounds_.left + 2.0f, scroll_top, bounds_.left + 2.0f + kScrollButtonWidth,
        scroll_top + kScrollButtonHeight);
    scroll_right_rect_ = D2D1::RectF(
        view_right - kScrollButtonWidth, scroll_top, view_right,
        scroll_top + kScrollButtonHeight);
}

float TabStrip::MaxScroll() const {
    const float view_left = bounds_.left + kStripPadding;
    const float plus_left = std::max(
        view_left, bounds_.right - kStripPadding - kNewTabSize);
    const float view_right = std::max(view_left, plus_left - 10.0f);
    const float available = std::max(0.0f, view_right - view_left);
    return std::max(0.0f, content_width_ - available);
}

bool TabStrip::CanScrollLeft() const noexcept {
    return scroll_ > 0.5f;
}

bool TabStrip::CanScrollRight() const noexcept {
    return scroll_ + 0.5f < MaxScroll();
}

bool TabStrip::ScrollPage(int direction) {
    const float maximum = MaxScroll();
    if (maximum <= 0.0f || direction == 0) {
        return false;
    }
    const float view_left = bounds_.left + kStripPadding;
    const float plus_left = std::max(
        view_left, bounds_.right - kStripPadding - kNewTabSize);
    const float view_right = std::max(view_left, plus_left - 10.0f);
    const float step = std::max(48.0f, (view_right - view_left) * 0.75f);
    const float before = scroll_;
    scroll_ = std::clamp(scroll_ + (direction < 0 ? -step : step), 0.0f, maximum);
    if (scroll_ == before) {
        return false;
    }
    reveal_active_ = false;
    RebuildLayout();
    return true;
}

void TabStrip::Paint(Renderer& renderer, const Theme& theme) {
    ID2D1HwndRenderTarget* target = renderer.target();
    if (target == nullptr) {
        return;
    }

    if (ID2D1SolidColorBrush* background = renderer.brush(theme.chrome)) {
        target->FillRectangle(bounds_, background);
    }
    if (ID2D1SolidColorBrush* border = renderer.brush(theme.border)) {
        target->DrawLine(D2D1::Point2F(bounds_.left, bounds_.bottom - 0.5f),
                         D2D1::Point2F(bounds_.right, bounds_.bottom - 0.5f), border, 1.0f);
    }

    const float tab_view_left = bounds_.left + kStripPadding;
    const float tab_view_right = std::max(
        tab_view_left,
        bounds_.right - kStripPadding - kNewTabSize - 10.0f);
    const D2D1_RECT_F tab_view =
        D2D1::RectF(tab_view_left, bounds_.top, tab_view_right, bounds_.bottom);
    renderer.push_clip(tab_view);

    for (std::size_t index = 0; index < layout_.size(); ++index) {
        const TabLayout& tab = layout_[index];
        if (tab.rect.right < tab_view.left || tab.rect.left > tab_view.right) {
            continue;
        }
        const TabStripItem& item = items_[index];
        const bool active = index == active_ || item.active;
        const bool hovered = hovered_.part == Part::Tab && hovered_.index == index;
        const bool close_hovered = hovered_.part == Part::Close && hovered_.index == index;
        const bool pressed = pressed_.part == Part::Tab && pressed_.index == index;

        D2D1_COLOR_F fill = theme.chrome;
        bool has_fill = false;
        if (active) {
            fill = theme.content;
            has_fill = true;
        } else if (pressed) {
            fill = theme.active;
            has_fill = true;
        } else if (hovered || close_hovered) {
            fill = theme.hover;
            has_fill = true;
        }

        if (has_fill) {
            if (ID2D1SolidColorBrush* brush = renderer.brush(fill)) {
                target->FillRoundedRectangle(D2D1::RoundedRect(tab.rect, 8.0f, 8.0f), brush);
            }
        }
        if (active) {
            if (ID2D1SolidColorBrush* border = renderer.brush(theme.border_strong)) {
                target->DrawRoundedRectangle(D2D1::RoundedRect(inset(tab.rect, 0.5f), 7.5f, 7.5f),
                                             border, 1.0f);
            }
            if (keyboard_focus_) {
                if (ID2D1SolidColorBrush* accent = renderer.brush(theme.accent)) {
                    target->DrawRoundedRectangle(
                        D2D1::RoundedRect(inset(tab.rect, 2.0f), 6.0f, 6.0f), accent, 1.5f);
                }
            }
        }
        if (drop_index_ == static_cast<int>(index)) {
            if (ID2D1SolidColorBrush* accent = renderer.brush(theme.accent)) {
                target->DrawRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(tab.rect.left + 1.5f, tab.rect.top + 1.5f,
                                                  tab.rect.right - 1.5f, tab.rect.bottom - 1.5f),
                                      6.5f, 6.5f),
                    accent, 2.0f);
            }
        }

        const float icon_size = 14.0f;
        const D2D1_RECT_F icon_rect = D2D1::RectF(
            tab.rect.left + 10.0f, tab.rect.top + (kTabHeight - icon_size) * 0.5f,
            tab.rect.left + 10.0f + icon_size, tab.rect.top + (kTabHeight + icon_size) * 0.5f);
        const D2D1_COLOR_F icon_color = active ? theme.accent : theme.text_muted;
        draw_icon(renderer, item.icon, icon_rect, icon_color, 1.25f);

        const bool show_close = active || hovered || close_hovered;
        const float text_right =
            tab.rect.right - (show_close ? 30.0f : 12.0f);
        const D2D1_RECT_F text_rect =
            D2D1::RectF(icon_rect.right + 8.0f, tab.rect.top, text_right, tab.rect.bottom);
        const DWRITE_FONT_WEIGHT weight =
            active ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_MEDIUM;
        const std::wstring title =
            elide_title(renderer, item.title, rect_width(text_rect), weight);
        if (!title.empty()) {
            renderer.draw_text(title, text_rect, kTitleSize, weight,
                               active ? theme.text : theme.text_secondary,
                               DWRITE_TEXT_ALIGNMENT_LEADING);
        }

        if (show_close) {
            D2D1_COLOR_F close_fill = theme.hover;
            if (close_hovered) {
                close_fill = theme.active;
            }
            if (close_hovered) {
                if (ID2D1SolidColorBrush* brush = renderer.brush(close_fill)) {
                    target->FillRoundedRectangle(
                        D2D1::RoundedRect(tab.close_rect, 5.0f, 5.0f), brush);
                }
            }
            const float glyph = 7.0f;
            const D2D1_RECT_F glyph_rect = D2D1::RectF(
                tab.close_rect.left + (kCloseSize - glyph) * 0.5f,
                tab.close_rect.top + (kCloseSize - glyph) * 0.5f,
                tab.close_rect.left + (kCloseSize + glyph) * 0.5f,
                tab.close_rect.top + (kCloseSize + glyph) * 0.5f);
            draw_icon(renderer, Icon::Close, glyph_rect,
                      close_hovered ? theme.text : theme.text_muted, 1.15f);
        }
    }

    renderer.pop_clip();

    const auto paint_scroll_button = [&](const D2D1_RECT_F& rect, Icon icon, bool hovered,
                                         bool pressed) {
        D2D1_COLOR_F fill = with_alpha(theme.chrome, 0.94f);
        if (pressed) {
            fill = theme.active;
        } else if (hovered) {
            fill = theme.hover;
        }
        if (ID2D1SolidColorBrush* brush = renderer.brush(fill)) {
            target->FillRoundedRectangle(D2D1::RoundedRect(rect, 7.0f, 7.0f), brush);
        }
        if (ID2D1SolidColorBrush* border = renderer.brush(theme.border)) {
            target->DrawRoundedRectangle(
                D2D1::RoundedRect(inset(rect, 0.5f), 6.5f, 6.5f), border, 1.0f);
        }
        const float glyph = 12.0f;
        const D2D1_RECT_F glyph_rect = D2D1::RectF(
            rect.left + (rect_width(rect) - glyph) * 0.5f,
            rect.top + (rect_height(rect) - glyph) * 0.5f,
            rect.left + (rect_width(rect) + glyph) * 0.5f,
            rect.top + (rect_height(rect) + glyph) * 0.5f);
        draw_icon(renderer, icon, glyph_rect,
                  hovered || pressed ? theme.text : theme.text_secondary, 1.25f);
    };

    if (CanScrollLeft()) {
        paint_scroll_button(scroll_left_rect_, Icon::ChevronLeft,
                            hovered_.part == Part::ScrollLeft,
                            pressed_.part == Part::ScrollLeft);
    }
    if (CanScrollRight()) {
        paint_scroll_button(scroll_right_rect_, Icon::ChevronRight,
                            hovered_.part == Part::ScrollRight,
                            pressed_.part == Part::ScrollRight);
    }

    const bool new_hovered = hovered_.part == Part::NewTab;
    const bool new_pressed = pressed_.part == Part::NewTab;
    if (new_hovered || new_pressed) {
        if (ID2D1SolidColorBrush* brush =
                renderer.brush(new_pressed ? theme.active : theme.hover)) {
            target->FillRoundedRectangle(
                D2D1::RoundedRect(new_tab_rect_, 7.0f, 7.0f), brush);
        }
    }
    const float plus = 11.0f;
    const D2D1_RECT_F plus_rect = D2D1::RectF(
        new_tab_rect_.left + (kNewTabSize - plus) * 0.5f,
        new_tab_rect_.top + (kNewTabSize - plus) * 0.5f,
        new_tab_rect_.left + (kNewTabSize + plus) * 0.5f,
        new_tab_rect_.top + (kNewTabSize + plus) * 0.5f);
    draw_icon(renderer, Icon::Plus, plus_rect,
              new_hovered || new_pressed ? theme.text : theme.text_secondary, 1.45f);
}

bool TabStrip::OnMouseMove(float x, float y) {
    if (drag_candidate_) {
        if (!dragging_ && std::abs(x - drag_start_x_) > 6.0f) {
            dragging_ = true;
            if (callbacks_.select_tab) {
                callbacks_.select_tab(drag_index_);
            }
            pressed_ = {};
            hovered_ = {};
        }
        if (dragging_) {
            const Hit hit = HitTest(x, y);
            if (hit.part == Part::Tab && hit.index != drag_index_) {
                if (callbacks_.move_tab) {
                    callbacks_.move_tab(drag_index_, hit.index);
                }
                drag_index_ = hit.index;
            }
            return true;
        }
    }

    const Hit hit = HitTest(x, y);
    if (hit.part == hovered_.part && hit.index == hovered_.index) {
        return false;
    }
    hovered_ = hit;
    return true;
}

bool TabStrip::OnMouseDown(float x, float y) {
    pressed_ = HitTest(x, y);
    drag_candidate_ = pressed_.part == Part::Tab;
    dragging_ = false;
    drag_start_x_ = x;
    drag_index_ = pressed_.index;
    return pressed_.part != Part::None;
}

bool TabStrip::OnMouseUp(float x, float y) {
    const Hit hit = HitTest(x, y);
    const Hit pressed = pressed_;
    const bool was_dragging = dragging_;
    pressed_ = {};
    drag_candidate_ = false;
    dragging_ = false;
    if (was_dragging) {
        return true;
    }
    if (pressed.part == Part::None) {
        return false;
    }
    if (hit.part != pressed.part || hit.index != pressed.index) {
        return true;
    }

    switch (hit.part) {
    case Part::Tab:
        if (callbacks_.select_tab) {
            callbacks_.select_tab(hit.index);
        }
        break;
    case Part::Close:
        if (callbacks_.close_tab) {
            callbacks_.close_tab(hit.index);
        }
        break;
    case Part::NewTab:
        if (callbacks_.new_tab) {
            callbacks_.new_tab();
        }
        break;
    case Part::ScrollLeft:
        ScrollPage(-1);
        break;
    case Part::ScrollRight:
        ScrollPage(1);
        break;
    case Part::None:
        break;
    }
    return true;
}

bool TabStrip::OnMiddleClick(float x, float y) {
    const Hit hit = HitTest(x, y);
    if (hit.part != Part::Tab && hit.part != Part::Close) {
        return false;
    }
    if (callbacks_.close_tab) {
        callbacks_.close_tab(hit.index);
    }
    return true;
}

bool TabStrip::OnRightClick(float x, float y) {
    const Hit hit = HitTest(x, y);
    if (hit.part != Part::Tab) {
        return false;
    }
    if (callbacks_.select_tab) {
        callbacks_.select_tab(hit.index);
    }
    if (callbacks_.context_menu) {
        callbacks_.context_menu(hit.index, D2D1::Point2F(x, y));
    }
    return true;
}

bool TabStrip::OnMouseWheel(float delta) {
    const float maximum = MaxScroll();
    if (maximum <= 0.0f) {
        return false;
    }
    const float step = std::max(24.0f, rect_width(bounds_) / 6.0f);
    scroll_ = std::clamp(scroll_ - std::copysign(step, delta), 0.0f, maximum);
    reveal_active_ = false;
    RebuildLayout();
    return true;
}

bool TabStrip::OnDoubleClick(float x, float y) {
    if (!contains(bounds_, x, y)) {
        return false;
    }
    if (HitTest(x, y).part != Part::None) {
        return false;
    }
    if (callbacks_.new_tab) {
        callbacks_.new_tab();
        return true;
    }
    return false;
}

void TabStrip::OnMouseLeave() {
    hovered_ = {};
    pressed_ = {};
}

D2D1_RECT_F TabStrip::bounds() const noexcept {
    return bounds_;
}

std::size_t TabStrip::tab_count() const noexcept {
    return layout_.size();
}

D2D1_RECT_F TabStrip::tab_rect(std::size_t index) const {
    return index < layout_.size() ? layout_[index].rect : D2D1::RectF();
}

D2D1_RECT_F TabStrip::new_tab_rect() const {
    return new_tab_rect_;
}

D2D1_RECT_F TabStrip::scroll_left_rect() const noexcept {
    return scroll_left_rect_;
}

D2D1_RECT_F TabStrip::scroll_right_rect() const noexcept {
    return scroll_right_rect_;
}

TabStrip::Hit TabStrip::HitTest(float x, float y) const {
    if (!contains(bounds_, x, y)) {
        return {};
    }

    if (CanScrollLeft() && contains(scroll_left_rect_, x, y)) {
        return { Part::ScrollLeft, 0 };
    }
    if (CanScrollRight() && contains(scroll_right_rect_, x, y)) {
        return { Part::ScrollRight, 0 };
    }
    for (std::size_t index = 0; index < layout_.size(); ++index) {
        const TabLayout& tab = layout_[index];
        if (contains(tab.close_rect, x, y) && (index == active_ || index == hovered_.index ||
                                               hovered_.part == Part::None)) {
            return { Part::Close, index };
        }
        if (contains(tab.rect, x, y)) {
            return { Part::Tab, index };
        }
    }
    if (contains(new_tab_rect_, x, y)) {
        return { Part::NewTab, 0 };
    }
    return {};
}

} // namespace uf::ui
