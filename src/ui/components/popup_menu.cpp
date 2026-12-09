#include "ui/components/popup_menu.h"
#include "ui/ui_geometry.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace uf::ui {
namespace {

constexpr float kPadding = 6.0f;
constexpr float kItemHeight = 34.0f;
constexpr float kHeadingHeight = 27.0f;
constexpr float kSeparatorHeight = 9.0f;
constexpr float kFooterHeight = 27.0f;
constexpr float kMinWidth = 244.0f;
constexpr float kMaxWidth = 380.0f;
constexpr float kMargin = 8.0f;
constexpr float kIconColumn = 34.0f;
constexpr float kTextSize = 12.5f;
constexpr float kShortcutSize = 10.5f;
constexpr DWRITE_FONT_WEIGHT kTextWeight = DWRITE_FONT_WEIGHT_MEDIUM;

D2D1_COLOR_F with_alpha(D2D1_COLOR_F color, float alpha) {
    return D2D1::ColorF(color.r, color.g, color.b, std::clamp(alpha, 0.0f, 1.0f));
}

bool is_selectable(const MenuItem& item) {
    return !item.separator && !item.heading && item.enabled;
}

} // namespace

void PopupMenu::SetCallbacks(Callbacks callbacks) {
    callbacks_ = std::move(callbacks);
}

void PopupMenu::Show(Renderer& renderer, std::vector<MenuItem> items, D2D1_POINT_2F anchor,
                     bool align_right, std::wstring heading, std::wstring footer) {
    rows_.clear();
    rows_.reserve(items.size());
    for (MenuItem& item : items) {
        Row row;
        row.item = std::move(item);
        row.interactive = is_selectable(row.item);
        rows_.push_back(std::move(row));
    }
    heading_ = std::move(heading);
    footer_ = std::move(footer);
    hovered_ = -1;
    pressed_ = -1;
    keyboard_active_ = false;
    keyboard_index_ = -1;
    scroll_ = 0.0f;
    visible_ = !rows_.empty();

    if (!visible_) {
        return;
    }

    visible_ = true;
    Layout(renderer);

    float x = align_right ? anchor.x - (bounds_.right - bounds_.left) : anchor.x;
    float y = anchor.y;
    x = std::clamp(x, kMargin, std::max(kMargin, renderer.width() - (bounds_.right - bounds_.left) - kMargin));
    y = std::clamp(y, kMargin,
                   std::max(kMargin, renderer.height() - (bounds_.bottom - bounds_.top) - kMargin));
    const float width = bounds_.right - bounds_.left;
    const float height = bounds_.bottom - bounds_.top;
    bounds_ = D2D1::RectF(x, y, x + width, y + height);

    for (Row& row : rows_) {
        if (row.item.separator || row.item.heading) {
            continue;
        }
        row.rect.left = bounds_.left + kPadding;
        row.rect.right = bounds_.right - kPadding;
    }

}

void PopupMenu::Hide() {
    visible_ = false;
    rows_.clear();
    hovered_ = -1;
    pressed_ = -1;
    keyboard_index_ = -1;
    keyboard_active_ = false;
    heading_.clear();
    footer_.clear();
    bounds_ = {};
}

void PopupMenu::Dismiss() {
    if (!visible_) {
        return;
    }
    Hide();
    if (callbacks_.dismissed) {
        callbacks_.dismissed();
    }
}

bool PopupMenu::visible() const noexcept {
    return visible_;
}

bool PopupMenu::contains(float x, float y) const {
    return visible_ && ::uf::ui::contains(bounds_, x, y);
}

D2D1_RECT_F PopupMenu::bounds() const noexcept {
    return bounds_;
}

std::vector<PopupMenu::AccessibilityItem> PopupMenu::accessibility_items() const {
    std::vector<AccessibilityItem> items;
    items.reserve(rows_.size());
    for (std::size_t index = 0; index < rows_.size(); ++index) {
        const Row& row = rows_[index];
        if (row.item.separator) {
            continue;
        }
        AccessibilityItem item;
        item.row = index;
        item.label = row.item.label;
        item.shortcut = row.item.shortcut;
        // Rows keep their vertical offset relative to the scrollable content, so
        // translate them into client coordinates with the viewport origin and
        // the current scroll position. Only rows inside the viewport are
        // exposed; a clipped menu scrolls instead of reporting invisible items.
        const float row_top = row.rect.top + viewport_top() - scroll_;
        const float row_bottom = row.rect.bottom + viewport_top() - scroll_;
        if (row_bottom <= viewport_top() || row_top >= viewport_bottom()) {
            continue;
        }
        item.rect = D2D1::RectF(bounds_.left + kPadding,
                               std::max(row_top, viewport_top()),
                               bounds_.right - kPadding,
                               std::min(row_bottom, viewport_bottom()));
        item.enabled = row.item.enabled;
        item.checked = row.item.checked;
        item.toggleable = row.item.checkable;
        item.interactive = row.interactive;
        item.heading = row.item.heading;
        items.push_back(std::move(item));
    }
    return items;
}

bool PopupMenu::activate_item(std::size_t row) {
    if (!visible_ || row >= rows_.size() || !rows_[row].interactive || !rows_[row].item.enabled) {
        return false;
    }
    Execute(static_cast<int>(row));
    return true;
}

const std::wstring& PopupMenu::heading() const noexcept {
    return heading_;
}

void PopupMenu::Layout(Renderer& renderer) {
    float content_width = kMinWidth;
    if (!heading_.empty()) {
        content_width = std::max(
            content_width,
            renderer.measure_text(heading_, 9.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 56.0f);
    }
    if (!footer_.empty()) {
        content_width = std::max(
            content_width,
            renderer.measure_text(footer_, 9.5f, DWRITE_FONT_WEIGHT_MEDIUM) + 32.0f);
    }
    for (const Row& row : rows_) {
        if (row.item.heading) {
            content_width = std::max(
                content_width,
                renderer.measure_text(row.item.label, 9.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD) +
                    56.0f);
            continue;
        }
        if (row.item.separator) {
            continue;
        }
        const float label_width =
            renderer.measure_text(row.item.label, kTextSize, kTextWeight);
        const float shortcut_width =
            renderer.measure_text(row.item.shortcut, kShortcutSize, DWRITE_FONT_WEIGHT_MEDIUM);
        content_width = std::max(content_width, label_width + shortcut_width + kIconColumn + 52.0f);
    }
    const float width = std::min(kMaxWidth, content_width);

    rows_height_ = 0.0f;
    for (const Row& row : rows_) {
        if (row.item.heading) {
            rows_height_ += kHeadingHeight;
        } else if (row.item.separator) {
            rows_height_ += kSeparatorHeight;
        } else {
            rows_height_ += kItemHeight;
        }
    }

    const float chrome_height = kPadding * 2.0f +
                                (heading_.empty() ? 0.0f : kHeadingHeight) +
                                (footer_.empty() ? 0.0f : kFooterHeight);
    const float full_height = chrome_height + rows_height_;
    const float max_height = std::max(160.0f, renderer.height() - kMargin * 2.0f);
    const float height = std::min(full_height, max_height);
    bounds_ = D2D1::RectF(0.0f, 0.0f, width, height);

    // Rows keep a content-relative offset; Paint, HitTest and the accessibility
    // snapshot add the viewport origin and subtract the scroll position.
    float y = 0.0f;
    for (Row& row : rows_) {
        float row_height = kItemHeight;
        if (row.item.heading) {
            row_height = kHeadingHeight;
        } else if (row.item.separator) {
            row_height = kSeparatorHeight;
        }
        row.rect = D2D1::RectF(0.0f, y, width, y + row_height);
        y += row_height;
    }

    const float view_height = std::max(0.0f, height - chrome_height);
    scroll_ = std::clamp(scroll_, 0.0f, std::max(0.0f, rows_height_ - view_height));
}

float PopupMenu::viewport_top() const noexcept {
    return bounds_.top + kPadding + (heading_.empty() ? 0.0f : kHeadingHeight);
}

float PopupMenu::viewport_bottom() const noexcept {
    return bounds_.bottom - kPadding - (footer_.empty() ? 0.0f : kFooterHeight);
}

void PopupMenu::Paint(Renderer& renderer, const Theme& theme) {
    if (!visible_) {
        return;
    }
    ID2D1HwndRenderTarget* target = renderer.target();
    if (target == nullptr) {
        return;
    }

    // A quiet, layered shadow rather than a hard outline. Each ring uses a
    // progressively larger radius and lower opacity.
    for (int layer = 6; layer >= 1; --layer) {
        const float spread = static_cast<float>(layer) * 1.6f + 2.0f;
        const float alpha = theme.shadow.a * (0.055f + 0.012f * static_cast<float>(6 - layer));
        if (ID2D1SolidColorBrush* shadow = renderer.brush(with_alpha(theme.shadow, alpha))) {
            const D2D1_ROUNDED_RECT rect =
                D2D1::RoundedRect(D2D1::RectF(bounds_.left - spread, bounds_.top - spread,
                                              bounds_.right + spread, bounds_.bottom + spread),
                                  10.0f + spread * 0.35f, 10.0f + spread * 0.35f);
            target->FillRoundedRectangle(rect, shadow);
        }
    }

    if (ID2D1SolidColorBrush* fill = renderer.brush(theme.raised)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(bounds_, 9.0f, 9.0f), fill);
    }
    if (ID2D1SolidColorBrush* border = renderer.brush(theme.border_strong)) {
        target->DrawRoundedRectangle(D2D1::RoundedRect(bounds_, 9.0f, 9.0f), border, 1.0f);
    }

    renderer.push_clip(bounds_);

    if (!heading_.empty()) {
        const D2D1_RECT_F heading_rect =
            D2D1::RectF(bounds_.left + 32.0f, bounds_.top + kPadding + 2.0f,
                        bounds_.right - 14.0f, bounds_.top + kPadding + kHeadingHeight);
        renderer.draw_tracked_text(heading_, heading_rect, 9.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                   theme.text_muted, 1.35f);
    }

    const D2D1_RECT_F viewport =
        D2D1::RectF(bounds_.left, viewport_top(), bounds_.right, viewport_bottom());
    renderer.push_clip(viewport);

    for (std::size_t index = 0; index < rows_.size(); ++index) {
        const Row& row = rows_[index];
        const int row_index = static_cast<int>(index);
        D2D1_RECT_F rect = row.rect;
        rect.left = bounds_.left + kPadding;
        rect.right = bounds_.right - kPadding;
        rect.top += viewport.top - scroll_;
        rect.bottom += viewport.top - scroll_;

        if (rect.bottom < viewport.top || rect.top > viewport.bottom) {
            continue;
        }

        if (row.item.separator) {
            if (ID2D1SolidColorBrush* line = renderer.brush(theme.border)) {
                const float y = (rect.top + rect.bottom) * 0.5f;
                target->DrawLine(D2D1::Point2F(rect.left + 8.0f, y),
                                 D2D1::Point2F(rect.right - 8.0f, y), line, 1.0f);
            }
            continue;
        }

        if (row.item.heading) {
            renderer.draw_tracked_text(row.item.label,
                                       D2D1::RectF(rect.left + 26.0f, rect.top, rect.right - 12.0f,
                                                   rect.bottom),
                                       9.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.text_muted, 1.35f);
            continue;
        }

        const bool hovered = hovered_ == row_index ||
                             (keyboard_active_ && keyboard_index_ == row_index);
        if (hovered) {
            if (ID2D1SolidColorBrush* hover_fill = renderer.brush(theme.hover)) {
                target->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(rect.left + 2.0f, rect.top + 2.0f,
                                                  rect.right - 2.0f, rect.bottom - 2.0f),
                                      6.0f, 6.0f),
                    hover_fill);
            }
        }

        D2D1_COLOR_F label_color = theme.text_secondary;
        if (!row.item.enabled) {
            label_color = theme.text_muted;
        } else if (row.item.danger) {
            label_color = theme.danger;
        } else if (hovered) {
            label_color = theme.text;
        }

        if (row.item.icon != Icon::None) {
            const D2D1_RECT_F icon_rect =
                D2D1::RectF(rect.left + 14.0f, rect.top + (kItemHeight - 15.0f) * 0.5f,
                            rect.left + 29.0f, rect.top + (kItemHeight + 15.0f) * 0.5f);
            draw_icon(renderer, row.item.icon, icon_rect,
                      row.item.enabled ? (row.item.danger ? theme.danger : theme.text_secondary)
                                       : theme.text_muted,
                      1.2f);
        }

        const float right_reserved = row.item.checked ? 30.0f : 16.0f;
        const float shortcut_width =
            row.item.shortcut.empty()
                ? 0.0f
                : renderer.measure_text(row.item.shortcut, kShortcutSize,
                                        DWRITE_FONT_WEIGHT_MEDIUM);
        if (!row.item.shortcut.empty()) {
            const D2D1_RECT_F shortcut_rect =
                D2D1::RectF(rect.right - right_reserved - shortcut_width - 2.0f, rect.top,
                            rect.right - right_reserved, rect.bottom);
            renderer.draw_text(row.item.shortcut, shortcut_rect, kShortcutSize,
                               DWRITE_FONT_WEIGHT_MEDIUM, theme.text_muted,
                               DWRITE_TEXT_ALIGNMENT_TRAILING);
        }

        const float label_right =
            rect.right - right_reserved -
            (row.item.shortcut.empty() ? 8.0f : shortcut_width + 14.0f);
        const D2D1_RECT_F label_rect =
            D2D1::RectF(rect.left + kIconColumn + 4.0f, rect.top, label_right, rect.bottom);
        renderer.draw_text(row.item.label, label_rect, kTextSize, kTextWeight, label_color);

        if (row.item.checked) {
            const D2D1_RECT_F check_rect =
                D2D1::RectF(rect.right - 27.0f, rect.top + (kItemHeight - 13.0f) * 0.5f,
                            rect.right - 14.0f, rect.top + (kItemHeight + 13.0f) * 0.5f);
            draw_icon(renderer, Icon::Check, check_rect, theme.accent, 1.5f);
        }
    }

    renderer.pop_clip();

    const float view_height = viewport.bottom - viewport.top;
    if (rows_height_ > view_height + 0.5f && view_height > 0.0f) {
        const float track_top = viewport.top + 6.0f;
        const float track_bottom = viewport.bottom - 6.0f;
        const float track_height = std::max(0.0f, track_bottom - track_top);
        const float thumb_height =
            std::max(24.0f, track_height * view_height / rows_height_);
        const float max_scroll = rows_height_ - view_height;
        const float progress = max_scroll > 0.0f ? scroll_ / max_scroll : 0.0f;
        const float thumb_top = track_top + (track_height - thumb_height) * progress;
        if (ID2D1SolidColorBrush* thumb = renderer.brush(with_alpha(theme.text_muted, 0.4f))) {
            target->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(bounds_.right - 8.0f, thumb_top,
                                              bounds_.right - 5.0f, thumb_top + thumb_height),
                                  1.5f, 1.5f),
                thumb);
        }
    }

    if (!footer_.empty()) {
        const float footer_top = bounds_.bottom - kPadding - kFooterHeight;
        if (ID2D1SolidColorBrush* line = renderer.brush(theme.border)) {
            target->DrawLine(D2D1::Point2F(bounds_.left + 14.0f, footer_top),
                             D2D1::Point2F(bounds_.right - 14.0f, footer_top), line, 1.0f);
        }
        renderer.draw_text(footer_,
                           D2D1::RectF(bounds_.left + 16.0f, footer_top, bounds_.right - 16.0f,
                                       bounds_.bottom - kPadding),
                           9.5f, DWRITE_FONT_WEIGHT_MEDIUM, theme.text_muted);
    }

    renderer.pop_clip();
}

bool PopupMenu::OnMouseMove(float x, float y) {
    if (!visible_) {
        return false;
    }
    const int hit = HitTest(x, y);
    if (hit == hovered_ && !keyboard_active_) {
        return false;
    }
    hovered_ = hit;
    keyboard_active_ = false;
    return true;
}

bool PopupMenu::OnMouseDown(float x, float y) {
    if (!visible_) {
        return false;
    }
    if (!contains(x, y)) {
        Dismiss();
        return true;
    }
    pressed_ = HitTest(x, y);
    keyboard_active_ = false;
    return true;
}

bool PopupMenu::OnMouseUp(float x, float y) {
    if (!visible_) {
        return false;
    }
    const int hit = HitTest(x, y);
    const int pressed = pressed_;
    pressed_ = -1;

    if (!contains(x, y)) {
        Dismiss();
        return true;
    }
    if (pressed >= 0 && hit == pressed) {
        Execute(hit);
        return true;
    }
    return true;
}

bool PopupMenu::OnKeyDown(UINT virtual_key) {
    if (!visible_) {
        return false;
    }
    switch (virtual_key) {
    case VK_ESCAPE:
        Dismiss();
        return true;
    case VK_UP:
        MoveSelection(-1);
        return true;
    case VK_DOWN:
        MoveSelection(1);
        return true;
    case VK_HOME:
        keyboard_index_ = -1;
        MoveSelection(1);
        return true;
    case VK_END:
        keyboard_index_ = -1;
        MoveSelection(-1);
        return true;
    case VK_RETURN:
    case VK_SPACE:
        if (keyboard_index_ >= 0) {
            Execute(keyboard_index_);
        }
        return true;
    default:
        return true;
    }
}

int PopupMenu::HitTest(float x, float y) const {
    if (!visible_ || !contains(x, y)) {
        return -1;
    }
    for (std::size_t index = 0; index < rows_.size(); ++index) {
        if (!rows_[index].interactive) {
            continue;
        }
        D2D1_RECT_F rect = rows_[index].rect;
        rect.top += viewport_top() - scroll_;
        rect.bottom += viewport_top() - scroll_;
        if (::uf::ui::contains(rect, x, y)) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

bool PopupMenu::OnMouseWheel(float delta) {
    if (!visible_) {
        return false;
    }
    const float view_height = std::max(0.0f, viewport_bottom() - viewport_top());
    const float max_scroll = std::max(0.0f, rows_height_ - view_height);
    if (max_scroll <= 0.0f) {
        return true;
    }
    scroll_ = std::clamp(scroll_ - delta * (56.0f / 120.0f), 0.0f, max_scroll);
    hovered_ = -1;
    pressed_ = -1;
    return true;
}

void PopupMenu::MoveSelection(int direction) {
    if (rows_.empty()) {
        return;
    }
    keyboard_active_ = true;
    const int count = static_cast<int>(rows_.size());
    int index = keyboard_index_;

    for (int step = 0; step < count; ++step) {
        index += direction;
        if (index < 0) {
            index = count - 1;
        } else if (index >= count) {
            index = 0;
        }
        if (rows_[static_cast<std::size_t>(index)].interactive) {
            keyboard_index_ = index;
            EnsureKeyboardVisible(index);
            return;
        }
    }
}

void PopupMenu::EnsureKeyboardVisible(int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= rows_.size()) {
        return;
    }
    const float view_height = std::max(0.0f, viewport_bottom() - viewport_top());
    if (view_height <= 0.0f) {
        return;
    }
    const D2D1_RECT_F& rect = rows_[static_cast<std::size_t>(index)].rect;
    if (rect.top < scroll_) {
        scroll_ = rect.top;
    } else if (rect.bottom > scroll_ + view_height) {
        scroll_ = rect.bottom - view_height;
    }
    scroll_ = std::clamp(scroll_, 0.0f, std::max(0.0f, rows_height_ - view_height));
}

void PopupMenu::Execute(int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= rows_.size()) {
        return;
    }
    const MenuItem& item = rows_[static_cast<std::size_t>(index)].item;
    if (!item.enabled || item.separator || item.heading) {
        return;
    }
    const int command = item.id;
    Hide();
    if (callbacks_.command) {
        callbacks_.command(command);
    }
}

} // namespace uf::ui
