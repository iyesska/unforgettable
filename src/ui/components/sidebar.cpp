#include "ui/components/sidebar.h"

#include "core/filesystem/format_utils.h"
#include "core/filesystem/path_utils.h"
#include "core/text/localization.h"

#include <algorithm>
#include <utility>

namespace uf::ui {
namespace {
constexpr float kSidePadding = 10.0f;
constexpr float kItemHeight = 32.0f;
constexpr float kDriveHeight = 44.0f;
constexpr float kHeaderHeight = 28.0f;

std::wstring drive_detail(const SidebarItem& item) {
    if (item.total_bytes == 0) {
        return core::tr(L"Not available");
    }
    return core::tr(L"{} free", { core::format_file_size(item.free_bytes) });
}

} // namespace

void Sidebar::SetCallbacks(Callbacks callbacks) {
    callbacks_ = std::move(callbacks);
}

void Sidebar::SetItems(std::vector<SidebarItem> items, std::wstring current_path) {
    items_ = std::move(items);
    current_path_ = std::move(current_path);
    hovered_ = -1;
    pressed_ = -1;
    if (focus_index_ >= static_cast<int>(items_.size())) {
        focus_index_ = items_.empty() ? -1 : static_cast<int>(items_.size()) - 1;
    }
    RebuildLayout();
}

void Sidebar::SetKeyboardFocus(bool focused) {
    keyboard_focus_ = focused;
    if (focused && (focus_index_ < 0 || focus_index_ >= static_cast<int>(items_.size()))) {
        FocusCurrent();
    }
}

void Sidebar::FocusCurrent() {
    if (items_.empty()) {
        focus_index_ = -1;
        return;
    }
    for (std::size_t index = 0; index < items_.size(); ++index) {
        if (core::paths_equal(items_[index].path, current_path_)) {
            FocusItem(index);
            return;
        }
    }
    FocusItem(0);
}

bool Sidebar::FocusAt(float x, float y) {
    const int hit = HitTest(x, y);
    if (hit < 0 || static_cast<std::size_t>(hit) >= rows_.size()) {
        return false;
    }
    FocusItem(rows_[static_cast<std::size_t>(hit)].item_index);
    return true;
}

void Sidebar::FocusItem(std::size_t item_index) {
    if (item_index >= items_.size()) {
        return;
    }
    focus_index_ = static_cast<int>(item_index);
    EnsureFocusVisible();
}

void Sidebar::FocusFirst() {
    if (items_.empty()) {
        return;
    }
    focus_index_ = 0;
    scroll_ = 0.0f;
    RebuildLayout();
}

void Sidebar::FocusLast() {
    if (items_.empty()) {
        return;
    }
    focus_index_ = static_cast<int>(items_.size()) - 1;
    scroll_ = std::max(0.0f, content_height_ - rect_height(bounds_));
    RebuildLayout();
}

bool Sidebar::MoveFocus(int direction) {
    if (items_.empty()) {
        return false;
    }
    if (focus_index_ < 0 || focus_index_ >= static_cast<int>(items_.size())) {
        FocusCurrent();
        return focus_index_ >= 0;
    }
    const int next = std::clamp(focus_index_ + direction, 0,
                                static_cast<int>(items_.size()) - 1);
    if (next == focus_index_) {
        return false;
    }
    focus_index_ = next;
    EnsureFocusVisible();
    return true;
}

bool Sidebar::ActivateFocused() {
    if (focus_index_ < 0 || static_cast<std::size_t>(focus_index_) >= items_.size() ||
        !callbacks_.open_path) {
        return false;
    }
    callbacks_.open_path(items_[static_cast<std::size_t>(focus_index_)].path);
    return true;
}

int Sidebar::focused_item() const noexcept {
    return focus_index_;
}

void Sidebar::SetCurrentPath(std::wstring path) {
    current_path_ = std::move(path);
}

void Sidebar::SetDropPath(std::wstring path) {
    drop_path_ = std::move(path);
}

void Sidebar::Layout(D2D1_RECT_F bounds) {
    bounds_ = bounds;
    RebuildLayout();
}

void Sidebar::RebuildLayout() {
    rows_.clear();
    has_favorites_ = false;
    has_network_ = false;
    content_height_ = 0.0f;
    if (rect_width(bounds_) <= 0.0f) {
        return;
    }

    std::size_t place_count = 0;
    std::size_t favorite_count = 0;
    std::size_t drive_count = 0;
    std::size_t network_count = 0;
    for (const SidebarItem& item : items_) {
        if (item.is_drive) {
            ++drive_count;
        } else if (item.is_favorite) {
            ++favorite_count;
        } else if (item.is_network) {
            ++network_count;
        } else {
            ++place_count;
        }
    }
    has_favorites_ = favorite_count > 0;
    has_network_ = network_count > 0;

    float height = 20.0f + kHeaderHeight + static_cast<float>(place_count) * kItemHeight;
    if (has_favorites_) {
        height += 18.0f + kHeaderHeight + static_cast<float>(favorite_count) * kItemHeight;
    }
    height += 18.0f + kHeaderHeight + static_cast<float>(drive_count) * kDriveHeight;
    if (has_network_) {
        height += 18.0f + kHeaderHeight + static_cast<float>(network_count) * kItemHeight;
    }
    content_height_ = height;
    const float max_scroll = std::max(0.0f, content_height_ - rect_height(bounds_));
    scroll_ = std::clamp(scroll_, 0.0f, max_scroll);

    float y = bounds_.top + 20.0f - scroll_;
    places_header_ = D2D1::RectF(bounds_.left, y, bounds_.right, y + kHeaderHeight);
    y += kHeaderHeight;

    for (std::size_t index = 0; index < items_.size(); ++index) {
        if (items_[index].is_drive || items_[index].is_favorite || items_[index].is_network) {
            continue;
        }
        rows_.push_back({ D2D1::RectF(bounds_.left + kSidePadding, y,
                                      bounds_.right - kSidePadding, y + kItemHeight),
                          index });
        y += kItemHeight;
    }

    if (has_favorites_) {
        y += 18.0f;
        favorites_header_ = D2D1::RectF(bounds_.left, y, bounds_.right, y + kHeaderHeight);
        y += kHeaderHeight;
        for (std::size_t index = 0; index < items_.size(); ++index) {
            if (!items_[index].is_favorite) {
                continue;
            }
            rows_.push_back({ D2D1::RectF(bounds_.left + kSidePadding, y,
                                          bounds_.right - kSidePadding, y + kItemHeight),
                              index });
            y += kItemHeight;
        }
    }

    y += 18.0f;
    drives_header_ = D2D1::RectF(bounds_.left, y, bounds_.right, y + kHeaderHeight);
    y += kHeaderHeight;

    for (std::size_t index = 0; index < items_.size(); ++index) {
        if (!items_[index].is_drive) {
            continue;
        }
        rows_.push_back({ D2D1::RectF(bounds_.left + kSidePadding, y,
                                      bounds_.right - kSidePadding, y + kDriveHeight),
                          index });
        y += kDriveHeight;
    }

    if (has_network_) {
        y += 18.0f;
        network_header_ = D2D1::RectF(bounds_.left, y, bounds_.right, y + kHeaderHeight);
        y += kHeaderHeight;
        for (std::size_t index = 0; index < items_.size(); ++index) {
            if (!items_[index].is_network) {
                continue;
            }
            rows_.push_back({ D2D1::RectF(bounds_.left + kSidePadding, y,
                                          bounds_.right - kSidePadding, y + kItemHeight),
                              index });
            y += kItemHeight;
        }
    }
}

void Sidebar::EnsureFocusVisible() {
    if (focus_index_ < 0) {
        return;
    }
    const float view_top = bounds_.top + 6.0f;
    const float view_bottom = bounds_.bottom - 6.0f;
    for (const Row& row : rows_) {
        if (row.item_index != static_cast<std::size_t>(focus_index_)) {
            continue;
        }
        float before = scroll_;
        if (row.rect.top < view_top) {
            scroll_ -= view_top - row.rect.top;
        } else if (row.rect.bottom > view_bottom) {
            scroll_ += row.rect.bottom - view_bottom;
        }
        const float max_scroll = std::max(0.0f, content_height_ - rect_height(bounds_));
        scroll_ = std::clamp(scroll_, 0.0f, max_scroll);
        if (scroll_ != before) {
            RebuildLayout();
        }
        return;
    }
}

void Sidebar::Paint(Renderer& renderer, const Theme& theme) {
    ID2D1HwndRenderTarget* target = renderer.target();
    if (target == nullptr) {
        return;
    }

    if (ID2D1SolidColorBrush* background = renderer.brush(theme.chrome)) {
        target->FillRectangle(bounds_, background);
    }
    if (ID2D1SolidColorBrush* border = renderer.brush(theme.border)) {
        target->DrawLine(D2D1::Point2F(bounds_.right - 0.5f, bounds_.top),
                         D2D1::Point2F(bounds_.right - 0.5f, bounds_.bottom), border, 1.0f);
    }

    renderer.push_clip(bounds_);

    renderer.draw_tracked_text(core::tr(L"PLACES"),
                               D2D1::RectF(places_header_.left + 20.0f, places_header_.top,
                                           places_header_.right - 12.0f, places_header_.bottom),
                               9.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.text_muted, 1.25f);
    if (has_favorites_) {
        renderer.draw_tracked_text(
            core::tr(L"FAVORITES"),
            D2D1::RectF(favorites_header_.left + 20.0f, favorites_header_.top,
                        favorites_header_.right - 12.0f, favorites_header_.bottom),
            9.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.text_muted, 1.25f);
    }
    renderer.draw_tracked_text(core::tr(L"DRIVES"),
                               D2D1::RectF(drives_header_.left + 20.0f, drives_header_.top,
                                           drives_header_.right - 12.0f, drives_header_.bottom),
                               9.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.text_muted, 1.25f);
    if (has_network_) {
        renderer.draw_tracked_text(
            core::tr(L"NETWORK"),
            D2D1::RectF(network_header_.left + 20.0f, network_header_.top,
                        network_header_.right - 12.0f, network_header_.bottom),
            9.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.text_muted, 1.25f);
    }

    for (std::size_t row_index = 0; row_index < rows_.size(); ++row_index) {
        const Row& row = rows_[row_index];
        const SidebarItem& item = items_[row.item_index];
        const bool active = core::paths_equal(item.path, current_path_);
        const bool hovered = hovered_ == static_cast<int>(row_index);
        const bool pressed = pressed_ == static_cast<int>(row_index);
        const bool drop_target = !drop_path_.empty() && core::paths_equal(item.path, drop_path_);

        D2D1_RECT_F fill_rect = row.rect;
        if (item.is_drive) {
            fill_rect.bottom -= 2.0f;
        }

        if (active || hovered || pressed || drop_target) {
            D2D1_COLOR_F fill = active ? theme.accent_soft : theme.hover;
            if (drop_target) {
                fill = theme.accent_soft;
            }
            if (pressed) {
                fill = active ? theme.active : theme.hover;
            }
            if (ID2D1SolidColorBrush* brush = renderer.brush(fill)) {
                target->FillRoundedRectangle(D2D1::RoundedRect(fill_rect, 7.0f, 7.0f), brush);
            }
        }
        if (drop_target) {
            if (ID2D1SolidColorBrush* border = renderer.brush(theme.accent)) {
                target->DrawRoundedRectangle(D2D1::RoundedRect(fill_rect, 7.0f, 7.0f), border,
                                             1.5f);
            }
        }
        if (keyboard_focus_ && focus_index_ == static_cast<int>(row.item_index)) {
            if (ID2D1SolidColorBrush* border = renderer.brush(theme.accent)) {
                target->DrawRoundedRectangle(
                    D2D1::RoundedRect(inset(fill_rect, 1.0f), 6.0f, 6.0f), border, 1.5f);
            }
        }

        const float icon_size = 16.0f;
        const float icon_y = item.is_drive ? row.rect.top + 10.0f
                                           : row.rect.top + (kItemHeight - icon_size) * 0.5f;
        const D2D1_RECT_F icon_rect = D2D1::RectF(row.rect.left + 10.0f, icon_y,
                                                  row.rect.left + 10.0f + icon_size,
                                                  icon_y + icon_size);
        const D2D1_COLOR_F icon_color =
            (active || drop_target) ? theme.accent
                                    : (item.is_favorite ? theme.warning : theme.text_secondary);
        draw_icon(renderer, item.icon, icon_rect, icon_color, 1.2f);

        const float text_left = icon_rect.right + 10.0f;
        const D2D1_RECT_F label_rect = D2D1::RectF(text_left, row.rect.top,
                                                   row.rect.right - (item.is_drive ? 96.0f : 8.0f),
                                                   row.rect.top + (item.is_drive ? 24.0f : kItemHeight));
        renderer.draw_text(item.label, label_rect, 12.0f, DWRITE_FONT_WEIGHT_MEDIUM,
                           (active || drop_target) ? theme.text : theme.text_secondary);

        if (item.is_drive) {
            renderer.draw_text(drive_detail(item),
                               D2D1::RectF(row.rect.right - 98.0f, row.rect.top,
                                           row.rect.right - 10.0f, row.rect.top + 24.0f),
                               9.5f, DWRITE_FONT_WEIGHT_MEDIUM, theme.text_muted,
                               DWRITE_TEXT_ALIGNMENT_TRAILING);

            const float track_left = text_left;
            const float track_right = row.rect.right - 10.0f;
            const float track_y = row.rect.top + 31.0f;
            if (ID2D1SolidColorBrush* track = renderer.brush(theme.border)) {
                target->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(track_left, track_y, track_right, track_y + 2.5f),
                                      1.25f, 1.25f),
                    track);
            }
            if (item.total_bytes > 0) {
                const double used = static_cast<double>(item.total_bytes - item.free_bytes) /
                                    static_cast<double>(item.total_bytes);
                const float filled = static_cast<float>(std::clamp(used, 0.0, 1.0));
                if (filled > 0.0f) {
                    if (ID2D1SolidColorBrush* usage = renderer.brush(theme.accent)) {
                        target->FillRoundedRectangle(
                            D2D1::RoundedRect(
                                D2D1::RectF(track_left, track_y,
                                            track_left + (track_right - track_left) * filled,
                                            track_y + 2.5f),
                                1.25f, 1.25f),
                            usage);
                    }
                }
            }
        }
    }

    renderer.pop_clip();
}

bool Sidebar::OnMouseMove(float x, float y) {
    const int hit = HitTest(x, y);
    if (hit == hovered_) {
        return false;
    }
    hovered_ = hit;
    return true;
}

bool Sidebar::OnMouseDown(float x, float y) {
    const int hit = HitTest(x, y);
    pressed_ = hit;
    return hit >= 0;
}

bool Sidebar::OnMouseUp(float x, float y) {
    const int hit = HitTest(x, y);
    const int pressed = pressed_;
    pressed_ = -1;
    if (pressed >= 0 && hit == pressed &&
        static_cast<std::size_t>(pressed) < rows_.size()) {
        const SidebarItem& item = items_[rows_[static_cast<std::size_t>(pressed)].item_index];
        if (callbacks_.open_path) {
            callbacks_.open_path(item.path);
        }
        return true;
    }
    return pressed >= 0;
}

bool Sidebar::OnRightClick(float x, float y) {
    const int hit = HitTest(x, y);
    if (hit < 0 || static_cast<std::size_t>(hit) >= rows_.size() ||
        !callbacks_.context_menu) {
        return false;
    }
    const SidebarItem& item = items_[rows_[static_cast<std::size_t>(hit)].item_index];
    callbacks_.context_menu(item.path, D2D1::Point2F(x, y));
    return true;
}

bool Sidebar::OnMouseWheel(float delta) {
    const float max_scroll = std::max(0.0f, content_height_ - rect_height(bounds_));
    if (max_scroll <= 0.0f) {
        return false;
    }
    const float before = scroll_;
    scroll_ = std::clamp(scroll_ - (delta / 120.0f) * kItemHeight * 3.0f, 0.0f, max_scroll);
    if (scroll_ == before) {
        return false;
    }
    RebuildLayout();
    return true;
}

void Sidebar::OnMouseLeave() {
    hovered_ = -1;
}

D2D1_RECT_F Sidebar::bounds() const noexcept {
    return bounds_;
}

const std::vector<SidebarItem>& Sidebar::items() const noexcept {
    return items_;
}

D2D1_RECT_F Sidebar::item_rect(std::size_t index) const {
    for (const Row& row : rows_) {
        if (row.item_index == index) {
            return row.rect;
        }
    }
    return D2D1::RectF();
}

std::wstring Sidebar::PathAt(float x, float y) const {
    const int hit = HitTest(x, y);
    if (hit < 0 || static_cast<std::size_t>(hit) >= rows_.size()) {
        return {};
    }
    return items_[rows_[static_cast<std::size_t>(hit)].item_index].path;
}

int Sidebar::HitTest(float x, float y) const {
    if (!contains(bounds_, x, y)) {
        return -1;
    }
    for (std::size_t index = 0; index < rows_.size(); ++index) {
        if (contains(rows_[index].rect, x, y)) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

} // namespace uf::ui
