#include "ui/views/file_list_view.h"

#include "core/filesystem/file_name.h"
#include "core/filesystem/filter.h"
#include "core/filesystem/format_utils.h"
#include "core/filesystem/path_utils.h"
#include "core/text/localization.h"
#include "platform/windows/clipboard.h"
#include "ui/rendering/icons.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace uf::ui {
namespace {
constexpr float kHorizontalPadding = 16.0f;
constexpr float kScrollbarHitWidth = 14.0f;
constexpr float kDividerHitHalfWidth = 5.0f;
constexpr std::uint32_t kNoEntry = 0xFFFFFFFFU;
constexpr std::size_t kNoRow = static_cast<std::size_t>(-1);
constexpr auto kTypeAheadTimeout = std::chrono::milliseconds(900);

float minimum_column_width(std::size_t index) {
    switch (index) {
    case 0:
        return 120.0f;
    case 1:
        return 70.0f;
    case 2:
        return 56.0f;
    default:
        return 100.0f;
    }
}
}

void FileListView::SetCallbacks(Callbacks callbacks) {
    callbacks_ = std::move(callbacks);
}

void FileListView::SetListing(std::shared_ptr<const core::DirectoryListing> listing,
                              bool preserve_selection) {
    ClearRenameState();
    type_ahead_.clear();
    std::unordered_set<std::wstring> selected_names;
    std::wstring focus_name;
    std::wstring anchor_name;
    const bool can_preserve = preserve_selection && listing_ && listing &&
                              core::paths_equal(listing_->path, listing->path);

    if (can_preserve) {
        for (std::uint32_t entry_index : selected_) {
            if (entry_index < listing_->entries->size()) {
                selected_names.insert((*listing_->entries)[entry_index].name);
            }
        }
        if (focus_entry_ && *focus_entry_ < listing_->entries->size()) {
            focus_name = (*listing_->entries)[*focus_entry_].name;
        }
        if (anchor_entry_ && *anchor_entry_ < listing_->entries->size()) {
            anchor_name = (*listing_->entries)[*anchor_entry_].name;
        }
    }

    listing_ = std::move(listing);
    selected_.clear();
    focus_entry_.reset();
    anchor_entry_.reset();
    hovered_row_ = -1;
    hovered_header_ = -1;
    drop_entry_.reset();
    drop_background_ = false;
    error_message_.clear();
    loading_ = false;

    if (listing_) {
        RebuildVisibleRows();
        if (can_preserve && !selected_names.empty()) {
            for (std::uint32_t index = 0; index < listing_->entries->size(); ++index) {
                if (RowFromEntry(index) != kNoRow &&
                    selected_names.contains((*listing_->entries)[index].name)) {
                    selected_.insert(index);
                }
            }
            if (!focus_name.empty()) {
                for (std::uint32_t index = 0; index < listing_->entries->size(); ++index) {
                    if (RowFromEntry(index) != kNoRow &&
                        (*listing_->entries)[index].name == focus_name) {
                        focus_entry_ = index;
                        break;
                    }
                }
            }
            if (!anchor_name.empty()) {
                for (std::uint32_t index = 0; index < listing_->entries->size(); ++index) {
                    if (RowFromEntry(index) != kNoRow &&
                        (*listing_->entries)[index].name == anchor_name) {
                        anchor_entry_ = index;
                        break;
                    }
                }
            }
        }
    } else {
        visible_entries_.clear();
        row_by_entry_.clear();
    }

    if (!can_preserve) {
        scroll_ = 0.0f;
    }
    ClampScroll();
    cache_dirty_ = true;
    NotifySelectionChanged();
}

void FileListView::SetLoading(bool loading) {
    loading_ = loading;
    if (loading) {
        empty_title_.clear();
        empty_hint_.clear();
    }
}

FileListView::Snapshot FileListView::TakeSnapshot() const {
    Snapshot snapshot;
    snapshot.listing = listing_;
    snapshot.error = error_message_;
    snapshot.empty_title = empty_title_;
    snapshot.empty_hint = empty_hint_;
    snapshot.filter = filter_;
    snapshot.column_widths = column_widths_;
    snapshot.scroll = scroll_;
    snapshot.loading = loading_;
    if (!listing_) {
        return snapshot;
    }

    for (std::uint32_t index : selected_) {
        if (index < listing_->entries->size()) {
            snapshot.selected_names.push_back((*listing_->entries)[index].name);
        }
    }
    if (focus_entry_ && *focus_entry_ < listing_->entries->size()) {
        snapshot.focus_name = (*listing_->entries)[*focus_entry_].name;
    }
    if (anchor_entry_ && *anchor_entry_ < listing_->entries->size()) {
        snapshot.anchor_name = (*listing_->entries)[*anchor_entry_].name;
    }
    return snapshot;
}

void FileListView::ApplySnapshot(Snapshot snapshot) {
    ClearRenameState();
    type_ahead_.clear();
    listing_ = std::move(snapshot.listing);
    selected_.clear();
    focus_entry_.reset();
    anchor_entry_.reset();
    hovered_row_ = -1;
    hovered_header_ = -1;
    drop_entry_.reset();
    drop_background_ = false;
    error_message_ = std::move(snapshot.error);
    empty_title_ = std::move(snapshot.empty_title);
    empty_hint_ = std::move(snapshot.empty_hint);
    filter_ = std::move(snapshot.filter);
    column_widths_ = snapshot.column_widths;
    loading_ = snapshot.loading;
    RebuildColumns();

    if (listing_) {
        RebuildVisibleRows();
        for (std::uint32_t index = 0; index < listing_->entries->size(); ++index) {
            if (RowFromEntry(index) == kNoRow) {
                continue;
            }
            const std::wstring& name = (*listing_->entries)[index].name;
            if (std::find(snapshot.selected_names.begin(), snapshot.selected_names.end(), name) !=
                snapshot.selected_names.end()) {
                selected_.insert(index);
            }
            if (focus_entry_ == std::nullopt && name == snapshot.focus_name) {
                focus_entry_ = index;
            }
            if (anchor_entry_ == std::nullopt && name == snapshot.anchor_name) {
                anchor_entry_ = index;
            }
        }
    } else {
        visible_entries_.clear();
        row_by_entry_.clear();
    }

    scroll_ = std::max(0.0f, snapshot.scroll);
    ClampScroll();
    cache_dirty_ = true;
    NotifySelectionChanged();
}

void FileListView::SetError(std::wstring message) {
    ClearRenameState();
    error_message_ = std::move(message);
    empty_title_.clear();
    empty_hint_.clear();
    loading_ = false;
    listing_.reset();
    selected_.clear();
    focus_entry_.reset();
    anchor_entry_.reset();
    visible_entries_.clear();
    row_by_entry_.clear();
    scroll_ = 0.0f;
    cache_dirty_ = true;
    NotifySelectionChanged();
}

void FileListView::SetEmptyMessage(std::wstring title, std::wstring hint) {
    empty_title_ = std::move(title);
    empty_hint_ = std::move(hint);
    cache_dirty_ = true;
}

void FileListView::SetFilter(std::wstring filter) {
    if (filter_ == filter) {
        return;
    }
    filter_ = std::move(filter);
    ClearRenameState();
    type_ahead_.clear();
    selected_.clear();
    focus_entry_.reset();
    anchor_entry_.reset();
    hovered_row_ = -1;
    scroll_ = 0.0f;
    if (listing_) {
        RebuildVisibleRows();
    }
    ClampScroll();
    cache_dirty_ = true;
    NotifySelectionChanged();
}

std::wstring_view FileListView::filter() const noexcept {
    return filter_;
}

std::size_t FileListView::visible_count() const noexcept {
    return visible_entries_.size();
}

FileListView::ColumnWidths FileListView::column_widths() const noexcept {
    return column_widths_;
}

void FileListView::SetColumnWidths(ColumnWidths widths) {
    ColumnWidths sanitized{};
    for (std::size_t index = 0; index < widths.size(); ++index) {
        if (widths[index] > 0.0f) {
            sanitized[index] = std::clamp(widths[index], minimum_column_width(index), 4096.0f);
        }
    }
    column_widths_ = sanitized;
    RebuildColumns();
}

void FileListView::ResetColumnWidths() {
    column_widths_ = {};
    RebuildColumns();
}

void FileListView::SetColumnVisibility(bool show_type, bool show_date, bool show_size) {
    if (show_type_column_ == show_type && show_date_column_ == show_date &&
        show_size_column_ == show_size) {
        return;
    }
    show_type_column_ = show_type;
    show_date_column_ = show_date;
    show_size_column_ = show_size;
    RebuildColumns();
}

void FileListView::RefreshColumnHeaders() {
    RebuildColumns();
}

std::size_t FileListView::column_count() const noexcept {
    return columns_.size();
}

bool FileListView::column_visible(std::size_t index) const noexcept {
    return index < columns_.size() && columns_[index].visible;
}

std::wstring FileListView::column_label(std::size_t index) const {
    return index < columns_.size() ? columns_[index].label : std::wstring{};
}

core::SortKey FileListView::column_sort_key(std::size_t index) const {
    return index < columns_.size() ? columns_[index].key : core::SortKey::Name;
}

D2D1_RECT_F FileListView::column_rect(std::size_t index) const {
    return index < columns_.size() && columns_[index].visible ? columns_[index].rect
                                                              : D2D1::RectF();
}

bool FileListView::WantsResizeCursor(float x, float y) const {
    return DividerAt(x, y) >= 0;
}

FileListView::ColumnWidths FileListView::ResolvedColumnWidths() const {
    ColumnWidths widths = column_widths_;
    for (std::size_t index = 0; index < columns_.size(); ++index) {
        if (columns_[index].visible) {
            widths[index] = rect_width(columns_[index].rect);
        } else if (widths[index] <= 0.0f) {
            widths[index] = index == 1 ? 140.0f : index == 2 ? 86.0f : 168.0f;
        }
    }
    if (widths[0] <= 0.0f) {
        widths[0] = 280.0f;
    }
    return widths;
}

void FileListView::Layout(D2D1_RECT_F bounds) {
    bounds_ = bounds;
    RebuildColumns();
    list_rect_ = D2D1::RectF(bounds.left, bounds.top + kListHeaderHeight, bounds.right, bounds.bottom);
    ClampScroll();
}

void FileListView::RebuildColumns() {
    columns_[0].label = core::tr(L"Name");
    columns_[1].label = core::tr(L"Type");
    columns_[2].label = core::tr(L"Size");
    columns_[3].label = core::tr(L"Date modified");
    const float content_left = bounds_.left + kHorizontalPadding;
    const float content_right = bounds_.right - kHorizontalPadding;
    const float available = std::max(0.0f, content_right - content_left);

    const bool show_type = show_type_column_ && available >= 760.0f;
    const bool show_date = show_date_column_ && available >= 540.0f;
    const bool show_size = show_size_column_;

    float type_width =
        show_type ? (column_widths_[1] > 0.0f ? column_widths_[1] : 140.0f) : 0.0f;
    float size_width =
        show_size ? (column_widths_[2] > 0.0f ? column_widths_[2]
                                              : (available >= 420.0f ? 86.0f : 64.0f))
                  : 0.0f;
    float date_width =
        show_date ? (column_widths_[3] > 0.0f ? column_widths_[3] : 168.0f) : 0.0f;
    float name_width = column_widths_[0] > 0.0f
                           ? column_widths_[0]
                           : std::max(100.0f, available - type_width - size_width - date_width);

    // Keep the header spanning the full list: the last visible column absorbs
    // spare space, and the name column yields first when a window shrinks.
    float total = name_width + type_width + size_width + date_width;
    if (total < available) {
        const float extra = available - total;
        if (show_date) {
            date_width += extra;
        } else if (show_type) {
            type_width += extra;
        } else if (show_size) {
            size_width += extra;
        } else {
            name_width += extra;
        }
    } else if (total > available) {
        float excess = total - available;
        const float name_shrink =
            std::min(excess, std::max(0.0f, name_width - minimum_column_width(0)));
        name_width -= name_shrink;
        excess -= name_shrink;
        if (excess > 0.0f && show_date) {
            const float shrink =
                std::min(excess, std::max(0.0f, date_width - minimum_column_width(3)));
            date_width -= shrink;
            excess -= shrink;
        }
        if (excess > 0.0f && show_type) {
            const float shrink =
                std::min(excess, std::max(0.0f, type_width - minimum_column_width(1)));
            type_width -= shrink;
            excess -= shrink;
        }
        if (excess > 0.0f && show_size) {
            size_width = std::max(minimum_column_width(2), size_width - excess);
        }
    }

    float x = content_left;
    columns_[0].rect = D2D1::RectF(x, bounds_.top, x + name_width, bounds_.top + kListHeaderHeight);
    columns_[0].visible = true;
    x += name_width;

    columns_[1].rect = D2D1::RectF(x, bounds_.top, x + type_width, bounds_.top + kListHeaderHeight);
    columns_[1].visible = show_type;
    x += type_width;

    columns_[2].rect = D2D1::RectF(x, bounds_.top, x + size_width, bounds_.top + kListHeaderHeight);
    columns_[2].visible = show_size;
    x += size_width;

    columns_[3].rect = D2D1::RectF(x, bounds_.top, x + date_width, bounds_.top + kListHeaderHeight);
    columns_[3].visible = show_date;
}

void FileListView::Paint(Renderer& renderer, const Theme& theme) {
    ID2D1HwndRenderTarget* target = renderer.target();
    if (target == nullptr) {
        return;
    }
    renderer_ = &renderer;

    if (ID2D1SolidColorBrush* background = renderer.brush(theme.content)) {
        target->FillRectangle(bounds_, background);
    }

    PaintHeader(renderer, theme);

    renderer.push_clip(list_rect_);

    if (!error_message_.empty()) {
        PaintEmptyState(renderer, theme);
    } else if (!listing_) {
        PaintEmptyState(renderer, theme);
    } else if (visible_entries_.empty()) {
        PaintEmptyState(renderer, theme);
    } else if (!listing_ || !listing_->entries) {
        PaintEmptyState(renderer, theme);
    } else {
        const std::shared_ptr<const core::DirectoryListing> listing = listing_;
        const std::uint32_t* const rows = visible_entries_.data();
        const std::size_t row_count = visible_entries_.size();
        const float view_height = rect_height(list_rect_);
        const float first = scroll_ / kRowHeight;
        const int first_row = std::max(0, static_cast<int>(std::floor(first)));
        const int last_row = std::min(static_cast<int>(row_count) - 1,
                                      static_cast<int>(std::ceil((scroll_ + view_height) / kRowHeight)));
        const float row_left = bounds_.left + 8.0f;
        const float row_right = bounds_.right - 8.0f;

        for (int row = first_row; row <= last_row; ++row) {
            if (listing_.get() != listing.get() || visible_entries_.data() != rows ||
                visible_entries_.size() != row_count) {
                // A nested message changed the folder while this frame was being
                // drawn; the next paint will use the new state.
                break;
            }
            const std::size_t row_index = static_cast<std::size_t>(row);
            const float top = list_rect_.top + static_cast<float>(row) * kRowHeight - scroll_;
            const D2D1_RECT_F row_rect =
                D2D1::RectF(row_left, top + 1.0f, row_right, top + kRowHeight - 1.0f);
            const std::uint32_t entry_index = visible_entries_[row_index];
            if (entry_index >= listing->entries->size()) {
                break;
            }
            const core::FileEntry& entry = (*listing->entries)[entry_index];
            const bool selected = EntrySelected(entry_index);
            const bool hovered = hovered_row_ == row;
            const bool drop_target = drop_entry_ && *drop_entry_ == entry_index;

            if (selected || hovered || drop_target) {
                D2D1_COLOR_F fill = selected ? theme.selection : theme.hover;
                if (drop_target) {
                    fill = theme.accent_soft;
                } else if (selected && hovered) {
                    fill = mix_color(theme.selection, theme.hover, 0.24f);
                }
                if (ID2D1SolidColorBrush* brush = renderer.brush(fill)) {
                    target->FillRoundedRectangle(D2D1::RoundedRect(row_rect, 6.0f, 6.0f), brush);
                }
            }
            if (drop_target) {
                if (ID2D1SolidColorBrush* border = renderer.brush(theme.accent)) {
                    target->DrawRoundedRectangle(D2D1::RoundedRect(row_rect, 6.0f, 6.0f), border,
                                                 1.5f);
                }
            }

            const float slot_left = columns_[0].rect.left + 3.0f;
            const D2D1_RECT_F slot_rect =
                D2D1::RectF(slot_left, top + (kRowHeight - 24.0f) * 0.5f, slot_left + 24.0f,
                            top + (kRowHeight + 24.0f) * 0.5f);
            const bool thumbnail_candidate =
                !entry.is_directory && core::is_thumbnail_candidate(entry.name);
            ID2D1Bitmap* thumbnail;
            if (thumbnail_candidate) {
                const std::wstring full_path = core::join_path(listing->path, entry.name);
                thumbnail = thumbnails_.Get(renderer, full_path);
                if (thumbnail == nullptr && thumbnail_request_ &&
                    thumbnails_.ShouldRequest(renderer, full_path)) {
                    thumbnail_request_(full_path);
                }
            } else {
                thumbnail = nullptr;
            }

            if (thumbnail != nullptr) {
                target->DrawBitmap(thumbnail, slot_rect, 1.0f,
                                   D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else {
                const D2D1_RECT_F icon_rect =
                    D2D1::RectF(slot_left + 4.0f, top + (kRowHeight - 16.0f) * 0.5f,
                                slot_left + 20.0f, top + (kRowHeight + 16.0f) * 0.5f);
                ID2D1Bitmap* shell_icon = shell_icons_.Get(renderer, entry.icon_index);
                if (shell_icon != nullptr) {
                    target->DrawBitmap(shell_icon, icon_rect, 1.0f,
                                       D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                } else {
                    draw_icon(renderer, entry.is_directory ? Icon::Folder : Icon::File, icon_rect,
                              selected ? theme.selection_text
                                       : (entry.is_directory ? theme.accent
                                                             : theme.text_secondary),
                              1.2f);
                }
            }

            const float text_left = columns_[0].rect.left + 33.0f;
            const float name_right = columns_[0].rect.right - 6.0f;
            const bool renaming = renaming_entry_ && *renaming_entry_ == entry_index;
            if (!renaming) {
                renderer.draw_text(
                    entry.name, D2D1::RectF(text_left, top, name_right, top + kRowHeight), 12.5f,
                    entry.is_directory ? DWRITE_FONT_WEIGHT_SEMI_BOLD
                                       : DWRITE_FONT_WEIGHT_MEDIUM,
                    selected ? theme.selection_text
                             : (hovered ? theme.text : theme.text_secondary));
            }

            if (columns_[1].visible) {
                renderer.draw_text(
                    entry.type_label(),
                    D2D1::RectF(columns_[1].rect.left, top, columns_[1].rect.right - 12.0f,
                                top + kRowHeight),
                    11.5f, DWRITE_FONT_WEIGHT_REGULAR,
                    selected ? theme.selection_text_secondary : theme.text_muted);
            }

            if (columns_[2].visible) {
                const std::wstring size_text =
                    entry.is_directory ? std::wstring() : core::format_file_size(entry.size);
                renderer.draw_text(
                    size_text,
                    D2D1::RectF(columns_[2].rect.left, top, columns_[2].rect.right - 12.0f,
                                top + kRowHeight),
                    11.5f, DWRITE_FONT_WEIGHT_REGULAR,
                    selected ? theme.selection_text_secondary : theme.text_muted,
                    DWRITE_TEXT_ALIGNMENT_TRAILING);
            }

            if (columns_[3].visible) {
                renderer.draw_text(core::format_filetime(entry.last_write_ticks),
                                   D2D1::RectF(columns_[3].rect.left, top,
                                               columns_[3].rect.right - 6.0f, top + kRowHeight),
                                   11.5f, DWRITE_FONT_WEIGHT_REGULAR,
                                   selected ? theme.selection_text_secondary : theme.text_muted);
            }

            if (renaming) {
                PaintRenameEditor(renderer, theme);
            }
        }
    }

    if (drop_background_) {
        const D2D1_RECT_F outline =
            D2D1::RectF(list_rect_.left + 4.0f, list_rect_.top + 4.0f,
                        list_rect_.right - 4.0f, list_rect_.bottom - 4.0f);
        if (ID2D1SolidColorBrush* border = renderer.brush(theme.accent)) {
            target->DrawRoundedRectangle(D2D1::RoundedRect(outline, 8.0f, 8.0f), border, 1.5f);
        }
    }

    if (marquee_active_) {
        const D2D1_RECT_F marquee = MarqueeRect();
        if (ID2D1SolidColorBrush* fill =
                renderer.brush(D2D1::ColorF(theme.accent.r, theme.accent.g, theme.accent.b,
                                            0.14f))) {
            target->FillRectangle(marquee, fill);
        }
        if (ID2D1SolidColorBrush* border = renderer.brush(theme.accent)) {
            target->DrawRectangle(marquee, border, 1.0f);
        }
    }

    renderer.pop_clip();
    PaintScrollbar(renderer, theme);
}

void FileListView::PaintHeader(Renderer& renderer, const Theme& theme) {
    ID2D1HwndRenderTarget* target = renderer.target();
    if (target == nullptr) {
        return;
    }

    for (std::size_t index = 0; index < columns_.size(); ++index) {
        const Column& column = columns_[index];
        if (!column.visible) {
            continue;
        }
        const bool hovered = hovered_header_ == static_cast<int>(index) ||
                             pressed_header_ == static_cast<int>(index);
        if (hovered) {
            if (ID2D1SolidColorBrush* brush = renderer.brush(theme.hover)) {
                target->FillRoundedRectangle(
                    D2D1::RoundedRect(
                        D2D1::RectF(column.rect.left, column.rect.top + 4.0f,
                                    column.rect.right - 4.0f, column.rect.bottom - 4.0f),
                        5.0f, 5.0f),
                    brush);
            }
        }

        const D2D1_RECT_F label_rect =
            D2D1::RectF(column.rect.left + 3.0f, column.rect.top, column.rect.right - 14.0f,
                        column.rect.bottom);
        const std::wstring header = core::tr(column.label);
        renderer.draw_text(header, label_rect, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                           hovered ? theme.text_secondary : theme.text_muted, column.alignment);

        if (listing_ && listing_->sort.key == column.key) {
            const float label_width =
                renderer.measure_text(header, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            float icon_left = column.rect.left + label_width + 7.0f;
            if (column.alignment == DWRITE_TEXT_ALIGNMENT_TRAILING) {
                icon_left = column.rect.right - 16.0f - label_width;
            }
            icon_left = std::clamp(icon_left, column.rect.left + 2.0f, column.rect.right - 14.0f);
            const D2D1_RECT_F arrow_rect =
                D2D1::RectF(icon_left, column.rect.top + 10.0f, icon_left + 10.0f,
                            column.rect.top + 20.0f);
            draw_icon(renderer, listing_->sort.ascending ? Icon::ChevronUp : Icon::ChevronDown,
                      arrow_rect, theme.text_secondary, 1.15f);
        }
    }

    const int last = LastVisibleColumn();
    for (int index = 0; index < last; ++index) {
        const Column& column = columns_[static_cast<std::size_t>(index)];
        if (!column.visible) {
            continue;
        }
        const bool active = resizing_column_ == index || hovered_divider_ == index;
        ID2D1SolidColorBrush* brush =
            renderer.brush(active ? theme.border_strong : theme.border);
        if (brush != nullptr) {
            const float x = column.rect.right - 0.5f;
            target->DrawLine(D2D1::Point2F(x, column.rect.top + 9.0f),
                             D2D1::Point2F(x, column.rect.bottom - 9.0f), brush,
                             active ? 1.5f : 1.0f);
        }
    }

    if (ID2D1SolidColorBrush* border = renderer.brush(theme.border)) {
        const float y = bounds_.top + kListHeaderHeight - 0.5f;
        target->DrawLine(D2D1::Point2F(bounds_.left, y), D2D1::Point2F(bounds_.right, y), border,
                         1.0f);
    }
}

void FileListView::PaintEmptyState(Renderer& renderer, const Theme& theme) {
    const float center_x = (list_rect_.left + list_rect_.right) * 0.5f;
    const float center_y = (list_rect_.top + list_rect_.bottom) * 0.5f - 24.0f;

    if (!error_message_.empty()) {
        draw_icon(renderer, Icon::Alert,
                  D2D1::RectF(center_x - 15.0f, center_y - 48.0f, center_x + 15.0f,
                              center_y - 18.0f),
                  theme.warning, 1.35f);
        renderer.draw_text(core::tr(L"This folder can't be opened"),
                           D2D1::RectF(center_x - 280.0f, center_y - 6.0f, center_x + 280.0f,
                                       center_y + 20.0f),
                           14.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.text,
                           DWRITE_TEXT_ALIGNMENT_CENTER);
        const float message_width = std::min(440.0f, rect_width(list_rect_) - 48.0f);
        renderer.draw_text(error_message_,
                           D2D1::RectF(center_x - message_width * 0.5f, center_y + 26.0f,
                                       center_x + message_width * 0.5f, center_y + 74.0f),
                           11.5f, DWRITE_FONT_WEIGHT_REGULAR, theme.text_muted,
                           DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);

        const D2D1_RECT_F retry = RetryRect();
        if (ID2D1SolidColorBrush* fill =
                renderer.brush(retry_hovered_ ? theme.accent_soft : theme.raised)) {
            renderer.target()->FillRoundedRectangle(D2D1::RoundedRect(retry, 7.0f, 7.0f), fill);
        }
        if (ID2D1SolidColorBrush* border = renderer.brush(theme.border_strong)) {
            renderer.target()->DrawRoundedRectangle(D2D1::RoundedRect(retry, 7.0f, 7.0f), border,
                                                    1.0f);
        }
        renderer.draw_text(core::tr(L"Try again"), retry, 11.5f,
                           DWRITE_FONT_WEIGHT_SEMI_BOLD,
                           retry_hovered_ ? theme.accent : theme.text_secondary,
                           DWRITE_TEXT_ALIGNMENT_CENTER);
        return;
    }

    if (loading_) {
        draw_icon(renderer, Icon::Folder,
                  D2D1::RectF(center_x - 20.0f, center_y - 54.0f, center_x + 20.0f,
                              center_y - 14.0f),
                  theme.text_muted, 1.25f);
        renderer.draw_text(core::tr(L"Reading folder…"),
                           D2D1::RectF(center_x - 220.0f, center_y + 2.0f, center_x + 220.0f,
                                       center_y + 28.0f),
                           13.0f, DWRITE_FONT_WEIGHT_MEDIUM, theme.text_secondary,
                           DWRITE_TEXT_ALIGNMENT_CENTER);
        return;
    }

    if (!filter_.empty() && listing_ && listing_->size() > 0) {
        draw_icon(renderer, Icon::Folder,
                  D2D1::RectF(center_x - 20.0f, center_y - 54.0f, center_x + 20.0f,
                              center_y - 14.0f),
                  theme.text_muted, 1.25f);
        renderer.draw_text(core::tr(L"No items match your filter"),
                           D2D1::RectF(center_x - 220.0f, center_y - 2.0f, center_x + 220.0f,
                                       center_y + 24.0f),
                           14.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.text,
                           DWRITE_TEXT_ALIGNMENT_CENTER);
        renderer.draw_text(core::tr(L"Try a different word or clear the filter."),
                           D2D1::RectF(center_x - 220.0f, center_y + 28.0f, center_x + 220.0f,
                                       center_y + 52.0f),
                           11.5f, DWRITE_FONT_WEIGHT_REGULAR, theme.text_muted,
                           DWRITE_TEXT_ALIGNMENT_CENTER);
        return;
    }

    if (!empty_title_.empty()) {
        draw_icon(renderer, Icon::Search,
                  D2D1::RectF(center_x - 20.0f, center_y - 54.0f, center_x + 20.0f,
                              center_y - 14.0f),
                  theme.text_muted, 1.25f);
        renderer.draw_text(empty_title_,
                           D2D1::RectF(center_x - 300.0f, center_y - 2.0f, center_x + 300.0f,
                                       center_y + 24.0f),
                           14.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.text,
                           DWRITE_TEXT_ALIGNMENT_CENTER);
        renderer.draw_text(empty_hint_,
                           D2D1::RectF(center_x - 260.0f, center_y + 28.0f, center_x + 260.0f,
                                       center_y + 52.0f),
                           11.5f, DWRITE_FONT_WEIGHT_REGULAR, theme.text_muted,
                           DWRITE_TEXT_ALIGNMENT_CENTER);
        return;
    }

    draw_icon(renderer, Icon::Folder,
              D2D1::RectF(center_x - 20.0f, center_y - 54.0f, center_x + 20.0f,
                          center_y - 14.0f),
              theme.text_muted, 1.25f);
    renderer.draw_text(core::tr(L"This folder is empty"),
                       D2D1::RectF(center_x - 220.0f, center_y - 2.0f, center_x + 220.0f,
                                   center_y + 24.0f),
                       14.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.text,
                       DWRITE_TEXT_ALIGNMENT_CENTER);
    renderer.draw_text(core::tr(L"There are no visible items here."),
                       D2D1::RectF(center_x - 220.0f, center_y + 28.0f, center_x + 220.0f,
                                   center_y + 52.0f),
                       11.5f, DWRITE_FONT_WEIGHT_REGULAR, theme.text_muted,
                       DWRITE_TEXT_ALIGNMENT_CENTER);
}

void FileListView::PaintScrollbar(Renderer& renderer, const Theme& theme) {
    if (MaxScroll() <= 0.0f || !listing_) {
        return;
    }
    const D2D1_RECT_F thumb = ScrollThumb();
    const bool active = scrollbar_dragging_ || scrollbar_hovered_;
    ID2D1SolidColorBrush* brush =
        renderer.brush(active ? theme.scrollbar_hover : theme.scrollbar);
    if (brush != nullptr) {
        renderer.target()->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(thumb.left, thumb.top, thumb.left + 4.0f, thumb.bottom),
                              2.0f, 2.0f),
            brush);
    }
}

bool FileListView::OnMouseMove(float x, float y) {
    if (resizing_column_ >= 0) {
        UpdateColumnResize(x);
        return true;
    }
    if (scrollbar_dragging_) {
        const D2D1_RECT_F track = ScrollTrack();
        const D2D1_RECT_F thumb = ScrollThumb();
        const float thumb_height = rect_height(thumb);
        const float travel = std::max(1.0f, rect_height(track) - thumb_height);
        const float position = std::clamp(y - track.top - scrollbar_drag_offset_, 0.0f, travel);
        scroll_ = (position / travel) * MaxScroll();
        ClampScroll();
        return true;
    }
    if (marquee_active_) {
        marquee_current_ =
            D2D1::Point2F(std::clamp(x, list_rect_.left, list_rect_.right),
                          std::clamp(y, list_rect_.top, list_rect_.bottom));
        UpdateMarqueeSelection();
        NotifySelectionChanged();
        return true;
    }

    int header = HeaderAt(x, y);
    int row = RowAt(x, y);
    const int divider = DividerAt(x, y);
    bool retry_hovered = false;
    if (!error_message_.empty() && contains(RetryRect(), x, y)) {
        retry_hovered = true;
        row = -1;
    }
    const bool over_scrollbar =
        MaxScroll() > 0.0f && x >= bounds_.right - kScrollbarHitWidth &&
        y >= list_rect_.top && y < list_rect_.bottom;
    if (over_scrollbar) {
        row = -1;
    }

    const bool changed = header != hovered_header_ || row != hovered_row_ ||
                         retry_hovered != retry_hovered_ ||
                         over_scrollbar != scrollbar_hovered_ ||
                         divider != hovered_divider_;
    hovered_header_ = header;
    hovered_row_ = row;
    hovered_divider_ = divider;
    retry_hovered_ = retry_hovered;
    scrollbar_hovered_ = over_scrollbar;
    return changed;
}

bool FileListView::OnMouseDown(float x, float y, Modifiers modifiers) {
    if (!contains(bounds_, x, y)) {
        return false;
    }

    if (renaming_entry_) {
        if (contains(RenameEditorRect(), x, y)) {
            RenameSetCaretFromX(x);
            caret_visible_ = true;
            return true;
        }
        CommitRename();
    }

    const int divider = DividerAt(x, y);
    if (divider >= 0) {
        resizing_column_ = divider;
        resize_origin_x_ = x;
        resize_origin_widths_ = ResolvedColumnWidths();
        return true;
    }

    const int header = HeaderAt(x, y);
    if (header >= 0) {
        pressed_header_ = header;
        return true;
    }

    if (!error_message_.empty() && contains(RetryRect(), x, y)) {
        retry_pressed_ = true;
        return true;
    }

    if (MaxScroll() > 0.0f && x >= bounds_.right - kScrollbarHitWidth && y >= list_rect_.top &&
        y < list_rect_.bottom) {
        const D2D1_RECT_F track = ScrollTrack();
        const D2D1_RECT_F thumb = ScrollThumb();
        if (y >= thumb.top && y <= thumb.bottom) {
            scrollbar_dragging_ = true;
            scrollbar_drag_offset_ = y - thumb.top;
            scrollbar_drag_scroll_ = scroll_;
            return true;
        }
        if (y < thumb.top) {
            scroll_ -= rect_height(list_rect_);
        } else {
            scroll_ += rect_height(list_rect_);
        }
        ClampScroll();
        return true;
    }

    const int row = RowAt(x, y);
    if (row >= 0 && listing_) {
        const std::uint32_t entry_index = visible_entries_[static_cast<std::size_t>(row)];
        if (modifiers.shift && anchor_entry_) {
            SelectRange(*anchor_entry_, entry_index);
            focus_entry_ = entry_index;
        } else if (modifiers.ctrl) {
            Toggle(entry_index);
        } else {
            SelectSingle(entry_index);
        }
        hovered_row_ = row;
        cache_dirty_ = true;
        NotifySelectionChanged();
        return true;
    }

    if (y >= list_rect_.top) {
        const bool over_scrollbar =
            MaxScroll() > 0.0f && x >= bounds_.right - kScrollbarHitWidth;
        if (listing_ && !visible_entries_.empty() && error_message_.empty() &&
            !over_scrollbar) {
            marquee_active_ = true;
            marquee_start_ =
                D2D1::Point2F(std::clamp(x, list_rect_.left, list_rect_.right),
                              std::clamp(y, list_rect_.top, list_rect_.bottom));
            marquee_current_ = marquee_start_;
            if (!modifiers.ctrl) {
                ClearSelectionInternal();
                focus_entry_.reset();
                anchor_entry_.reset();
            }
            marquee_base_selection_ = selected_;
            cache_dirty_ = true;
            NotifySelectionChanged();
            return true;
        }
        if (!selected_.empty()) {
            ClearSelectionInternal();
            focus_entry_.reset();
            anchor_entry_.reset();
            NotifySelectionChanged();
            return true;
        }
    }
    return false;
}

bool FileListView::OnMouseUp(float x, float y) {
    if (marquee_active_) {
        marquee_current_ =
            D2D1::Point2F(std::clamp(x, list_rect_.left, list_rect_.right),
                          std::clamp(y, list_rect_.top, list_rect_.bottom));
        UpdateMarqueeSelection();
        marquee_active_ = false;
        NotifySelectionChanged();
        return true;
    }
    if (resizing_column_ >= 0) {
        UpdateColumnResize(x);
        resizing_column_ = -1;
        if (callbacks_.column_widths_changed) {
            callbacks_.column_widths_changed(column_widths_);
        }
        return true;
    }
    if (pressed_header_ >= 0) {
        const int header = HeaderAt(x, y);
        const int pressed = pressed_header_;
        pressed_header_ = -1;
        if (header == pressed && pressed >= 0 &&
            static_cast<std::size_t>(pressed) < columns_.size()) {
            if (callbacks_.sort_requested) {
                callbacks_.sort_requested(columns_[static_cast<std::size_t>(pressed)].key);
            }
        }
        return true;
    }
    if (retry_pressed_) {
        retry_pressed_ = false;
        if (!error_message_.empty() && contains(RetryRect(), x, y) && callbacks_.retry) {
            callbacks_.retry();
        }
        return true;
    }
    if (scrollbar_dragging_) {
        scrollbar_dragging_ = false;
        return true;
    }
    return false;
}

bool FileListView::OnMouseDoubleClick(float x, float y) {
    if (!contains(bounds_, x, y) || !error_message_.empty()) {
        return false;
    }
    if (renaming_entry_) {
        return true;
    }
    const int divider = DividerAt(x, y);
    if (divider >= 0) {
        resizing_column_ = -1;
        FitColumn(static_cast<std::size_t>(divider));
        if (callbacks_.column_widths_changed) {
            callbacks_.column_widths_changed(column_widths_);
        }
        return true;
    }
    const int row = RowAt(x, y);
    if (row >= 0) {
        ActivateRow(row);
        return true;
    }
    return false;
}

bool FileListView::OnMouseWheel(float x, float y, float delta, Modifiers modifiers) {
    (void)modifiers;
    if (renaming_entry_) {
        return contains(bounds_, x, y);
    }
    if (!contains(bounds_, x, y) || !listing_ || MaxScroll() <= 0.0f) {
        return false;
    }
    scroll_ -= (delta / 120.0f) * kRowHeight * 3.0f;
    ClampScroll();
    return true;
}

bool FileListView::OnMouseLeave() {
    hovered_row_ = -1;
    hovered_header_ = -1;
    hovered_divider_ = -1;
    retry_hovered_ = false;
    scrollbar_hovered_ = false;
    return true;
}

bool FileListView::OnKeyDown(UINT virtual_key, Modifiers modifiers) {
    if (renaming_entry_) {
        caret_visible_ = true;
        switch (virtual_key) {
        case VK_RETURN:
            CommitRename();
            return true;
        case VK_ESCAPE:
            CancelRename();
            return true;
        case VK_LEFT:
            if (rename_caret_ > 0) {
                --rename_caret_;
            }
            if (!modifiers.shift) {
                rename_anchor_ = rename_caret_;
            }
            RenameEnsureCaretVisible();
            return true;
        case VK_RIGHT:
            if (rename_caret_ < rename_buffer_.size()) {
                ++rename_caret_;
            }
            if (!modifiers.shift) {
                rename_anchor_ = rename_caret_;
            }
            RenameEnsureCaretVisible();
            return true;
        case VK_HOME:
            rename_caret_ = 0;
            if (!modifiers.shift) {
                rename_anchor_ = 0;
            }
            RenameEnsureCaretVisible();
            return true;
        case VK_END:
            rename_caret_ = rename_buffer_.size();
            if (!modifiers.shift) {
                rename_anchor_ = rename_caret_;
            }
            RenameEnsureCaretVisible();
            return true;
        case VK_BACK:
            if (rename_caret_ != rename_anchor_) {
                RenameDeleteSelection();
            } else if (rename_caret_ > 0) {
                rename_buffer_.erase(rename_caret_ - 1, 1);
                --rename_caret_;
                rename_anchor_ = rename_caret_;
            }
            RenameEnsureCaretVisible();
            return true;
        case VK_DELETE:
            if (rename_caret_ != rename_anchor_) {
                RenameDeleteSelection();
            } else if (rename_caret_ < rename_buffer_.size()) {
                rename_buffer_.erase(rename_caret_, 1);
            }
            RenameEnsureCaretVisible();
            return true;
        case 'A':
            if (modifiers.ctrl) {
                rename_anchor_ = 0;
                rename_caret_ = rename_buffer_.size();
                RenameEnsureCaretVisible();
            }
            return true;
        case 'C': {
            if (modifiers.ctrl && rename_caret_ != rename_anchor_) {
                const std::size_t start = std::min(rename_caret_, rename_anchor_);
                const std::size_t length =
                    std::max(rename_caret_, rename_anchor_) - start;
                platform::set_clipboard_text(nullptr,
                                             rename_buffer_.substr(start, length));
            }
            return true;
        }
        case 'X': {
            if (modifiers.ctrl && rename_caret_ != rename_anchor_) {
                const std::size_t start = std::min(rename_caret_, rename_anchor_);
                const std::size_t length =
                    std::max(rename_caret_, rename_anchor_) - start;
                platform::set_clipboard_text(nullptr,
                                             rename_buffer_.substr(start, length));
                RenameDeleteSelection();
                RenameEnsureCaretVisible();
            }
            return true;
        }
        case 'V': {
            if (modifiers.ctrl) {
                RenameInsertText(core::sanitize_file_name_input(
                    platform::get_clipboard_text(nullptr)));
            }
            return true;
        }
        default:
            return true;
        }
    }

    if (!listing_ || !error_message_.empty()) {
        return false;
    }
    const std::size_t total = visible_entries_.size();
    if (total == 0) {
        return false;
    }

    if (virtual_key == VK_BACK && !type_ahead_.empty()) {
        TypeAheadBackspace();
        return true;
    }
    if (virtual_key == VK_ESCAPE && !type_ahead_.empty()) {
        type_ahead_.clear();
        return true;
    }

    switch (virtual_key) {
    case VK_DOWN:
        MoveFocus(1, modifiers.shift);
        return true;
    case VK_UP:
        MoveFocus(-1, modifiers.shift);
        return true;
    case VK_NEXT: {
        const int rows = std::max(1, static_cast<int>(rect_height(list_rect_) / kRowHeight) - 1);
        MoveFocus(rows, modifiers.shift);
        return true;
    }
    case VK_PRIOR: {
        const int rows = std::max(1, static_cast<int>(rect_height(list_rect_) / kRowHeight) - 1);
        MoveFocus(-rows, modifiers.shift);
        return true;
    }
    case VK_HOME:
        MoveFocus(-static_cast<int>(total), modifiers.shift);
        return true;
    case VK_END:
        MoveFocus(static_cast<int>(total), modifiers.shift);
        return true;
    case VK_RETURN:
        if (focus_entry_) {
            const std::size_t row = RowFromEntry(*focus_entry_);
            if (row < total) {
                ActivateRow(static_cast<int>(row));
                return true;
            }
        }
        return false;
    case 'A':
        if (modifiers.ctrl) {
            selected_.clear();
            for (std::uint32_t index : visible_entries_) {
                selected_.insert(index);
            }
            if (!visible_entries_.empty()) {
                focus_entry_ = visible_entries_.front();
                anchor_entry_ = focus_entry_;
            }
            cache_dirty_ = true;
            NotifySelectionChanged();
            return true;
        }
        return false;
    case VK_ESCAPE:
        if (!selected_.empty()) {
            ClearSelectionInternal();
            NotifySelectionChanged();
            return true;
        }
        return false;
    default:
        return false;
    }
}

bool FileListView::OnRightClick(float x, float y) {
    if (!contains(bounds_, x, y) || !error_message_.empty()) {
        return false;
    }
    if (renaming_entry_) {
        if (contains(RenameEditorRect(), x, y)) {
            return true;
        }
        CommitRename();
    }
    const int row = RowAt(x, y);
    if (row < 0 || !listing_) {
        return false;
    }
    const std::uint32_t entry_index = visible_entries_[static_cast<std::size_t>(row)];
    if (!EntrySelected(entry_index)) {
        SelectSingle(entry_index);
        cache_dirty_ = true;
        NotifySelectionChanged();
    }
    if (callbacks_.context_menu) {
        callbacks_.context_menu(selected_entries());
    }
    return true;
}

bool FileListView::SelectEntryByName(std::wstring_view name) {
    if (!listing_ || name.empty()) {
        return false;
    }
    for (std::uint32_t index : visible_entries_) {
        if ((*listing_->entries)[index].name == name) {
            SelectSingle(index);
            EnsureRowVisible(RowFromEntry(index));
            NotifySelectionChanged();
            return true;
        }
    }
    return false;
}

bool FileListView::BeginRenameFocused() {
    if (!listing_ || !error_message_.empty()) {
        return false;
    }
    if (selected_.size() > 1) {
        return BeginBatchRename();
    }
    if (focus_entry_) {
        return BeginRenameEntry(*focus_entry_);
    }
    if (selected_.size() == 1) {
        return BeginRenameEntry(*selected_.begin());
    }
    return false;
}

bool FileListView::BeginBatchRename() {
    if (!listing_ || !error_message_.empty() || selected_.size() < 2) {
        return false;
    }

    std::optional<std::uint32_t> anchor;
    if (focus_entry_ && selected_.contains(*focus_entry_) &&
        RowFromEntry(*focus_entry_) != kNoRow) {
        anchor = *focus_entry_;
    } else {
        for (std::uint32_t index : visible_entries_) {
            if (selected_.contains(index)) {
                anchor = index;
                break;
            }
        }
    }
    if (!anchor || *anchor >= listing_->entries->size()) {
        return false;
    }

    const core::FileEntry& entry = (*listing_->entries)[*anchor];
    std::wstring stem = entry.name;
    if (!entry.is_directory) {
        const std::size_t dot = stem.rfind(L'.');
        if (dot != std::wstring::npos && dot > 0) {
            stem.resize(dot);
        }
    }

    renaming_entry_ = anchor;
    batch_rename_ = true;
    rename_buffer_ = std::move(stem);
    rename_caret_ = rename_buffer_.size();
    rename_anchor_ = 0;
    caret_visible_ = true;
    EnsureRowVisible(RowFromEntry(*anchor));
    RenameEnsureCaretVisible();
    NotifySelectionChanged();
    if (callbacks_.renaming_changed) {
        callbacks_.renaming_changed(true);
    }
    return true;
}

bool FileListView::BeginRenameEntry(std::uint32_t entry_index) {
    if (!listing_ || !error_message_.empty() || entry_index >= listing_->entries->size() ||
        RowFromEntry(entry_index) == kNoRow) {
        return false;
    }

    const core::FileEntry& entry = (*listing_->entries)[entry_index];
    SelectSingle(entry_index);
    renaming_entry_ = entry_index;
    batch_rename_ = false;
    rename_buffer_ = entry.name;
    rename_scroll_ = 0.0f;
    rename_caret_ = rename_buffer_.size();
    rename_anchor_ = 0;
    if (!entry.is_directory) {
        const std::size_t dot = rename_buffer_.rfind(L'.');
        if (dot != std::wstring::npos && dot > 0) {
            rename_caret_ = dot;
        }
    }
    caret_visible_ = true;
    EnsureRowVisible(RowFromEntry(entry_index));
    RenameEnsureCaretVisible();
    NotifySelectionChanged();
    if (callbacks_.renaming_changed) {
        callbacks_.renaming_changed(true);
    }
    return true;
}

void FileListView::CommitRename() {
    if (!renaming_entry_ || !listing_) {
        ClearRenameState();
        return;
    }

    const std::uint32_t entry_index = *renaming_entry_;
    const std::wstring new_name = rename_buffer_;
    const bool batch = batch_rename_;
    std::vector<const core::FileEntry*> batch_entries;
    std::wstring anchor_name;
    std::wstring anchor_stem;
    if (batch) {
        batch_entries = SelectedEntriesInRowOrder();
        if (entry_index < listing_->entries->size()) {
            const core::FileEntry& anchor = (*listing_->entries)[entry_index];
            anchor_name = anchor.name;
            anchor_stem = anchor.name;
            if (!anchor.is_directory) {
                const std::size_t dot = anchor_stem.rfind(L'.');
                if (dot != std::wstring::npos && dot > 0) {
                    anchor_stem.resize(dot);
                }
            }
        }
    }
    std::optional<core::FileEntry> entry;
    if (entry_index < listing_->entries->size()) {
        entry = (*listing_->entries)[entry_index];
    }
    ClearRenameState();
    NotifySelectionChanged();

    if (batch) {
        if (batch_entries.size() < 2 || new_name.empty() || new_name == anchor_stem) {
            return;
        }
        if (callbacks_.batch_rename_committed) {
            callbacks_.batch_rename_committed(batch_entries, new_name, anchor_name);
        }
        return;
    }

    if (!entry || new_name == entry->name) {
        return;
    }
    if (callbacks_.rename_committed) {
        callbacks_.rename_committed(*entry, new_name);
    }
}

void FileListView::CancelRename() {
    ClearRenameState();
    NotifySelectionChanged();
}

bool FileListView::IsRenaming() const noexcept {
    return renaming_entry_.has_value();
}

std::wstring FileListView::rename_text() const {
    return rename_buffer_;
}

D2D1_RECT_F FileListView::rename_editor_bounds() const {
    return RenameEditorRect();
}

void FileListView::SetRenameText(std::wstring text) {
    if (!renaming_entry_) {
        return;
    }
    rename_buffer_ = core::sanitize_file_name_input(text);
    rename_caret_ = rename_buffer_.size();
    rename_anchor_ = rename_caret_;
    caret_visible_ = true;
    RenameEnsureCaretVisible();
}

bool FileListView::RenameContains(float x, float y) const {
    return renaming_entry_.has_value() && contains(RenameEditorRect(), x, y);
}

void FileListView::SetCaretVisible(bool visible) {
    caret_visible_ = visible;
}

bool FileListView::OnChar(wchar_t character) {
    if (renaming_entry_) {
        if (character >= 32 && character != 127) {
            RenameInsertText(std::wstring_view(&character, 1));
        }
        caret_visible_ = true;
        return true;
    }
    if (character >= 32 && character != 127) {
        TypeAhead(character);
        return true;
    }
    return false;
}

bool FileListView::IsTypeAheadActive() const noexcept {
    return !type_ahead_.empty();
}

void FileListView::TypeAhead(wchar_t character) {
    if (!listing_ || visible_entries_.empty() || character < 32) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!type_ahead_.empty() && now - type_ahead_time_ > kTypeAheadTimeout) {
        type_ahead_.clear();
    }
    type_ahead_time_ = now;

    std::size_t start_row = 0;
    const bool cycle = type_ahead_.size() == 1 && type_ahead_.front() == character;
    if (cycle) {
        if (focus_entry_) {
            const std::size_t current = RowFromEntry(*focus_entry_);
            if (current != kNoRow && current + 1 < visible_entries_.size()) {
                start_row = current + 1;
            }
        }
    } else {
        type_ahead_.push_back(character);
    }
    SelectTypeAheadMatch(start_row);
}

void FileListView::TypeAheadBackspace() {
    if (type_ahead_.empty()) {
        return;
    }
    type_ahead_.pop_back();
    type_ahead_time_ = std::chrono::steady_clock::now();
    if (!type_ahead_.empty()) {
        SelectTypeAheadMatch(0);
    }
}

void FileListView::SelectTypeAheadMatch(std::size_t start_row) {
    if (!listing_ || type_ahead_.empty() || visible_entries_.empty()) {
        return;
    }
    const std::size_t count = visible_entries_.size();
    start_row %= count;
    for (std::size_t step = 0; step < count; ++step) {
        const std::size_t row = (start_row + step) % count;
        const std::uint32_t entry_index = visible_entries_[row];
        const std::wstring& name = (*listing_->entries)[entry_index].name;
        if (!core::matches_prefix(name, type_ahead_)) {
            continue;
        }
        SelectSingle(entry_index);
        EnsureRowVisible(row);
        NotifySelectionChanged();
        return;
    }
}

void FileListView::ClearRenameState() {
    const bool was_renaming = renaming_entry_.has_value();
    renaming_entry_.reset();
    batch_rename_ = false;
    rename_buffer_.clear();
    rename_caret_ = 0;
    rename_anchor_ = 0;
    rename_scroll_ = 0.0f;
    if (was_renaming && callbacks_.renaming_changed) {
        callbacks_.renaming_changed(false);
    }
}

std::vector<const core::FileEntry*> FileListView::SelectedEntriesInRowOrder() const {
    std::vector<const core::FileEntry*> entries;
    if (!listing_) {
        return entries;
    }
    entries.reserve(selected_.size());
    for (std::uint32_t index : visible_entries_) {
        if (selected_.contains(index) && index < listing_->entries->size()) {
            entries.push_back(&(*listing_->entries)[index]);
        }
    }
    return entries;
}

void FileListView::RenameDeleteSelection() {
    if (rename_caret_ == rename_anchor_) {
        return;
    }
    const std::size_t start = std::min(rename_caret_, rename_anchor_);
    const std::size_t end = std::max(rename_caret_, rename_anchor_);
    rename_buffer_.erase(start, end - start);
    rename_caret_ = start;
    rename_anchor_ = start;
}

void FileListView::RenameInsertText(std::wstring_view text) {
    if (text.empty()) {
        return;
    }
    RenameDeleteSelection();
    rename_buffer_.insert(rename_caret_, text);
    rename_caret_ += text.size();
    rename_anchor_ = rename_caret_;
    RenameEnsureCaretVisible();
}

void FileListView::RenameSetCaretFromX(float x) {
    if (!renderer_ || !renaming_entry_) {
        return;
    }
    const D2D1_RECT_F editor = RenameEditorRect();
    const float local = x - editor.left - 6.0f + rename_scroll_;
    const DWRITE_FONT_WEIGHT weight = RenameWeight();
    const std::wstring_view buffer(rename_buffer_);

    float best_distance = std::abs(local);
    std::size_t best_index = 0;
    for (std::size_t index = 1; index <= buffer.size(); ++index) {
        const float width = renderer_->measure_text(buffer.substr(0, index), 12.5f, weight);
        const float distance = std::abs(width - local);
        if (distance < best_distance) {
            best_distance = distance;
            best_index = index;
        }
    }
    rename_caret_ = best_index;
    rename_anchor_ = best_index;
    RenameEnsureCaretVisible();
}

void FileListView::RenameEnsureCaretVisible() {
    if (!renderer_ || !renaming_entry_) {
        return;
    }
    const D2D1_RECT_F editor = RenameEditorRect();
    const float available = std::max(1.0f, rect_width(editor) - 12.0f);
    const DWRITE_FONT_WEIGHT weight = RenameWeight();
    const std::wstring_view buffer(rename_buffer_);

    const float caret_x =
        renderer_->measure_text(buffer.substr(0, rename_caret_), 12.5f, weight);
    if (caret_x - rename_scroll_ > available) {
        rename_scroll_ = caret_x - available;
    } else if (caret_x < rename_scroll_) {
        rename_scroll_ = caret_x;
    }

    const float total = renderer_->measure_text(buffer, 12.5f, weight);
    rename_scroll_ = std::clamp(rename_scroll_, 0.0f, std::max(0.0f, total - available));
}

D2D1_RECT_F FileListView::RenameEditorRect() const {
    if (!renaming_entry_ || !listing_ || *renaming_entry_ >= listing_->entries->size()) {
        return D2D1::RectF();
    }
    const std::size_t row = RowFromEntry(*renaming_entry_);
    if (row == kNoRow || row >= visible_entries_.size()) {
        return D2D1::RectF();
    }
    const float top = list_rect_.top + static_cast<float>(row) * kRowHeight - scroll_ + 4.0f;
    const float left = columns_[0].rect.left + 23.0f;
    const float right = std::max(left + 60.0f, columns_[0].rect.right - 4.0f);
    return D2D1::RectF(left, top, right, top + kRowHeight - 8.0f);
}

DWRITE_FONT_WEIGHT FileListView::RenameWeight() const {
    if (listing_ && renaming_entry_ && *renaming_entry_ < listing_->entries->size() &&
        (*listing_->entries)[*renaming_entry_].is_directory) {
        return DWRITE_FONT_WEIGHT_SEMI_BOLD;
    }
    return DWRITE_FONT_WEIGHT_MEDIUM;
}

void FileListView::PaintRenameEditor(Renderer& renderer, const Theme& theme) {
    ID2D1HwndRenderTarget* target = renderer.target();
    if (target == nullptr) {
        return;
    }
    const D2D1_RECT_F editor = RenameEditorRect();
    if (rect_width(editor) <= 0.0f || rect_height(editor) <= 0.0f) {
        return;
    }

    const D2D1_ROUNDED_RECT rounded = D2D1::RoundedRect(editor, 5.0f, 5.0f);
    if (ID2D1SolidColorBrush* fill = renderer.brush(theme.raised)) {
        target->FillRoundedRectangle(rounded, fill);
    }
    if (ID2D1SolidColorBrush* border = renderer.brush(theme.accent)) {
        target->DrawRoundedRectangle(rounded, border, 1.2f);
    }

    const D2D1_RECT_F text_rect =
        D2D1::RectF(editor.left + 6.0f, editor.top + 2.0f, editor.right - 6.0f,
                    editor.bottom - 2.0f);
    const DWRITE_FONT_WEIGHT weight = RenameWeight();
    const std::wstring_view buffer(rename_buffer_);
    const float text_width = renderer.measure_text(buffer, 12.5f, weight);

    renderer.push_clip(text_rect);

    const std::size_t selection_start = std::min(rename_caret_, rename_anchor_);
    const std::size_t selection_end = std::max(rename_caret_, rename_anchor_);
    if (selection_end > selection_start) {
        const float start_x =
            text_rect.left +
            renderer.measure_text(buffer.substr(0, selection_start), 12.5f, weight) -
            rename_scroll_;
        const float end_x = text_rect.left +
                            renderer.measure_text(buffer.substr(0, selection_end), 12.5f, weight) -
                            rename_scroll_;
        if (ID2D1SolidColorBrush* selection = renderer.brush(theme.accent_soft)) {
            target->FillRectangle(
                D2D1::RectF(start_x, text_rect.top + 3.0f, end_x, text_rect.bottom - 3.0f),
                selection);
        }
    }

    renderer.draw_text(buffer,
                       D2D1::RectF(text_rect.left - rename_scroll_, text_rect.top,
                                   text_rect.left - rename_scroll_ + std::max(text_width + 16.0f,
                                                                             rect_width(text_rect)),
                                   text_rect.bottom),
                       12.5f, weight, theme.text);

    if (caret_visible_) {
        const float caret_x =
            text_rect.left + renderer.measure_text(buffer.substr(0, rename_caret_), 12.5f, weight) -
            rename_scroll_;
        if (ID2D1SolidColorBrush* caret = renderer.brush(theme.accent)) {
            target->FillRectangle(
                D2D1::RectF(caret_x, text_rect.top + 3.0f, caret_x + 1.5f, text_rect.bottom - 3.0f),
                caret);
        }
    }

    renderer.pop_clip();
}

void FileListView::ClearSelection() {
    if (selected_.empty() && !focus_entry_ && !anchor_entry_) {
        return;
    }
    ClearSelectionInternal();
    focus_entry_.reset();
    anchor_entry_.reset();
    NotifySelectionChanged();
}

std::size_t FileListView::row_count() const noexcept {
    return visible_entries_.size();
}

const core::FileEntry* FileListView::row_entry(std::size_t row) const {
    if (!listing_ || row >= visible_entries_.size()) {
        return nullptr;
    }
    const std::uint32_t index = visible_entries_[row];
    if (index >= listing_->entries->size()) {
        return nullptr;
    }
    return &(*listing_->entries)[index];
}

D2D1_RECT_F FileListView::row_rect(std::size_t row) const {
    const float top = list_rect_.top + static_cast<float>(row) * kRowHeight - scroll_;
    return D2D1::RectF(bounds_.left + 8.0f, top + 1.0f, bounds_.right - 8.0f,
                       top + kRowHeight - 1.0f);
}

bool FileListView::row_selected(std::size_t row) const {
    if (!listing_ || row >= visible_entries_.size()) {
        return false;
    }
    return selected_.contains(visible_entries_[row]);
}

bool FileListView::row_focused(std::size_t row) const {
    if (!listing_ || !focus_entry_ || row >= visible_entries_.size()) {
        return false;
    }
    return visible_entries_[row] == *focus_entry_;
}

std::optional<std::size_t> FileListView::focused_row() const {
    if (!focus_entry_) {
        return std::nullopt;
    }
    const std::size_t row = RowFromEntry(*focus_entry_);
    if (row == kNoRow || row >= visible_entries_.size()) {
        return std::nullopt;
    }
    return row;
}

float FileListView::scroll_offset() const noexcept {
    return scroll_;
}

bool FileListView::can_scroll() const noexcept {
    return MaxScroll() > 0.0f;
}

float FileListView::scroll_percent() const noexcept {
    const float maximum = MaxScroll();
    if (maximum <= 0.0f) {
        return 0.0f;
    }
    return std::clamp(scroll_ / maximum * 100.0f, 0.0f, 100.0f);
}

float FileListView::view_percent() const noexcept {
    const float content = static_cast<float>(visible_entries_.size()) * kRowHeight;
    if (content <= 0.0f) {
        return 100.0f;
    }
    return std::clamp(rect_height(list_rect_) / content * 100.0f, 0.0f, 100.0f);
}

bool FileListView::ScrollByRows(int rows) {
    return ScrollBy(static_cast<float>(rows) * kRowHeight);
}

bool FileListView::ScrollByPages(float pages) {
    return ScrollBy(pages * rect_height(list_rect_));
}

bool FileListView::ScrollToFraction(float fraction) {
    const float maximum = MaxScroll();
    if (maximum <= 0.0f) {
        return false;
    }
    const float before = scroll_;
    scroll_ = std::clamp(fraction, 0.0f, 1.0f) * maximum;
    return scroll_ != before;
}

bool FileListView::ScrollRowIntoView(std::size_t row) {
    if (row >= visible_entries_.size()) {
        return false;
    }
    const float before = scroll_;
    EnsureRowVisible(row);
    return scroll_ != before;
}

bool FileListView::focus_row(std::size_t row) {
    if (!listing_ || row >= visible_entries_.size() || IsRenaming()) {
        return false;
    }
    focus_entry_ = visible_entries_[row];
    EnsureRowVisible(row);
    return true;
}

bool FileListView::select_row(std::size_t row, bool add, bool remove) {
    if (!listing_ || row >= visible_entries_.size() || IsRenaming()) {
        return false;
    }
    const std::uint32_t index = visible_entries_[row];
    if (remove) {
        selected_.erase(index);
        if (focus_entry_ && *focus_entry_ == index) {
            focus_entry_.reset();
        }
    } else if (add) {
        selected_.insert(index);
        focus_entry_ = index;
        anchor_entry_ = index;
    } else {
        SelectSingle(index);
    }
    EnsureRowVisible(row);
    NotifySelectionChanged();
    return true;
}

void FileListView::activate_row(std::size_t row) {
    if (row > 0x7FFFFFFFU) {
        return;
    }
    ActivateRow(static_cast<int>(row));
}

std::size_t FileListView::selected_count() const noexcept {
    return selected_.size();
}

std::vector<std::size_t> FileListView::selected_rows() const {
    std::vector<std::size_t> rows;
    rows.reserve(selected_.size());
    for (std::uint32_t index : selected_) {
        const std::size_t row = RowFromEntry(index);
        if (row != kNoRow) {
            rows.push_back(row);
        }
    }
    return rows;
}

std::uint64_t FileListView::selected_bytes() const {
    if (!listing_) {
        return 0;
    }
    std::uint64_t total = 0;
    for (std::uint32_t index : selected_) {
        if (index < listing_->entries->size()) {
            const core::FileEntry& entry = (*listing_->entries)[index];
            if (!entry.is_directory) {
                total += entry.size;
            }
        }
    }
    return total;
}

bool FileListView::selected_includes_folders() const {
    if (!listing_) {
        return false;
    }
    for (std::uint32_t index : selected_) {
        if (index < listing_->entries->size() &&
            (*listing_->entries)[index].is_directory) {
            return true;
        }
    }
    return false;
}

std::vector<const core::FileEntry*> FileListView::selected_entries() const {
    if (cache_dirty_) {
        selected_cache_.clear();
        if (listing_) {
            selected_cache_.reserve(selected_.size());
            for (std::uint32_t index : selected_) {
                if (index < listing_->entries->size()) {
                    selected_cache_.push_back(&(*listing_->entries)[index]);
                }
            }
            std::sort(selected_cache_.begin(), selected_cache_.end(),
                      [](const core::FileEntry* left, const core::FileEntry* right) {
                          return left->name < right->name;
                      });
        }
        cache_dirty_ = false;
    }
    return selected_cache_;
}

const core::DirectoryListing* FileListView::listing() const noexcept {
    return listing_.get();
}

std::wstring FileListView::DropDestinationAt(float x, float y) const {
    if (!listing_ || !error_message_.empty() || !contains(list_rect_, x, y)) {
        return {};
    }
    if (MaxScroll() > 0.0f && x >= bounds_.right - kScrollbarHitWidth) {
        return {};
    }

    const int row = RowAt(x, y);
    if (row < 0) {
        return listing_->path;
    }
    const core::FileEntry& entry =
        (*listing_->entries)[visible_entries_[static_cast<std::size_t>(row)]];
    if (!entry.is_directory) {
        return {};
    }
    return core::join_path(listing_->path, entry.name);
}

const core::FileEntry* FileListView::EntryAt(float x, float y) const {
    if (!listing_ || !contains(list_rect_, x, y)) {
        return nullptr;
    }
    if (MaxScroll() > 0.0f && x >= bounds_.right - kScrollbarHitWidth) {
        return nullptr;
    }
    const int row = RowAt(x, y);
    if (row < 0 || static_cast<std::size_t>(row) >= visible_entries_.size()) {
        return nullptr;
    }
    return &(*listing_->entries)[visible_entries_[static_cast<std::size_t>(row)]];
}

std::optional<std::wstring> FileListView::elided_name_at(float x, float y) const {
    if (!renderer_ || !listing_ || renaming_entry_ ||
        columns_[0].rect.right <= columns_[0].rect.left) {
        return std::nullopt;
    }
    const core::FileEntry* entry = EntryAt(x, y);
    if (entry == nullptr || entry->name.empty()) {
        return std::nullopt;
    }
    const float available =
        columns_[0].rect.right - 6.0f - (columns_[0].rect.left + 33.0f);
    if (available <= 0.0f) {
        return std::nullopt;
    }
    const DWRITE_FONT_WEIGHT weight =
        entry->is_directory ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_MEDIUM;
    if (renderer_->measure_text(entry->name, 12.5f, weight) <= available) {
        return std::nullopt;
    }
    return entry->name;
}

bool FileListView::CanStartDrag(float x, float y) const {
    if (!listing_ || renaming_entry_ || !error_message_.empty()) {
        return false;
    }
    if (!contains(list_rect_, x, y)) {
        return false;
    }
    if (MaxScroll() > 0.0f && x >= bounds_.right - kScrollbarHitWidth) {
        return false;
    }
    const int row = RowAt(x, y);
    if (row < 0) {
        return false;
    }
    return EntrySelected(visible_entries_[static_cast<std::size_t>(row)]);
}

void FileListView::SetDropDestination(const std::wstring& destination) {
    std::optional<std::uint32_t> entry;
    bool background = false;
    if (listing_ && !destination.empty()) {
        if (core::paths_equal(destination, listing_->path)) {
            background = true;
        } else {
            for (std::uint32_t index = 0; index < listing_->entries->size(); ++index) {
                const core::FileEntry& candidate = (*listing_->entries)[index];
                if (candidate.is_directory &&
                    core::paths_equal(core::join_path(listing_->path, candidate.name),
                                      destination)) {
                    entry = index;
                    break;
                }
            }
        }
    }

    drop_entry_ = entry;
    drop_background_ = background;
}

void FileListView::SetThumbnail(const core::ThumbnailImage& image) {
    thumbnails_.Insert(image);
}

void FileListView::SetThumbnailRequest(std::function<void(std::wstring)> request) {
    thumbnail_request_ = std::move(request);
}

std::shared_ptr<const core::DirectoryListing> FileListView::listing_shared() const noexcept {
    return listing_;
}

bool FileListView::has_selection() const noexcept {
    return !selected_.empty();
}

D2D1_RECT_F FileListView::bounds() const noexcept {
    return bounds_;
}

void FileListView::RebuildVisibleRows() {
    visible_entries_.clear();
    row_by_entry_.clear();
    if (!listing_) {
        return;
    }
    row_by_entry_.assign(listing_->entries->size(), kNoEntry);
    visible_entries_.reserve(listing_->order.size());
    for (std::uint32_t entry_index : listing_->order) {
        if (entry_index >= listing_->entries->size()) {
            continue;
        }
        const core::FileEntry& entry = (*listing_->entries)[entry_index];
        if (!core::matches_filter(entry.name, filter_)) {
            continue;
        }
        row_by_entry_[entry_index] = static_cast<std::uint32_t>(visible_entries_.size());
        visible_entries_.push_back(entry_index);
    }
}

void FileListView::ClampScroll() {
    scroll_ = std::clamp(scroll_, 0.0f, MaxScroll());
}

bool FileListView::ScrollBy(float delta) {
    if (MaxScroll() <= 0.0f) {
        return false;
    }
    const float before = scroll_;
    scroll_ += delta;
    ClampScroll();
    return scroll_ != before;
}

void FileListView::NotifySelectionChanged() {
    cache_dirty_ = true;
    if (callbacks_.selection_changed) {
        callbacks_.selection_changed();
    }
}

void FileListView::SelectSingle(std::uint32_t entry_index) {
    selected_.clear();
    selected_.insert(entry_index);
    focus_entry_ = entry_index;
    anchor_entry_ = entry_index;
}

void FileListView::Toggle(std::uint32_t entry_index) {
    const auto it = selected_.find(entry_index);
    if (it == selected_.end()) {
        selected_.insert(entry_index);
    } else {
        selected_.erase(it);
    }
    focus_entry_ = entry_index;
    anchor_entry_ = entry_index;
}

void FileListView::SelectRange(std::uint32_t from_entry, std::uint32_t to_entry) {
    if (!listing_) {
        return;
    }
    const std::size_t from_row = RowFromEntry(from_entry);
    const std::size_t to_row = RowFromEntry(to_entry);
    if (from_row == kNoRow || to_row == kNoRow || from_row >= visible_entries_.size() ||
        to_row >= visible_entries_.size()) {
        return;
    }
    selected_.clear();
    const std::size_t start = std::min(from_row, to_row);
    const std::size_t end = std::max(from_row, to_row);
    for (std::size_t row = start; row <= end; ++row) {
        selected_.insert(visible_entries_[row]);
    }
    focus_entry_ = to_entry;
}

void FileListView::ClearSelectionInternal() {
    selected_.clear();
    cache_dirty_ = true;
}

void FileListView::ActivateRow(int row) {
    if (!listing_ || row < 0 || static_cast<std::size_t>(row) >= visible_entries_.size()) {
        return;
    }
    const core::FileEntry& entry = (*listing_->entries)[visible_entries_[static_cast<std::size_t>(row)]];
    if (callbacks_.open_entry) {
        callbacks_.open_entry(entry);
    }
}

void FileListView::MoveFocus(int rows, bool extend) {
    if (!listing_ || visible_entries_.empty()) {
        return;
    }
    const int total = static_cast<int>(visible_entries_.size());
    int current = -1;
    if (focus_entry_) {
        const std::size_t row = RowFromEntry(*focus_entry_);
        if (row != kNoRow && row < visible_entries_.size()) {
            current = static_cast<int>(row);
        }
    }

    int target = 0;
    if (current < 0) {
        target = rows > 0 ? 0 : total - 1;
    } else {
        target = std::clamp(current + rows, 0, total - 1);
    }

    const std::uint32_t target_entry = visible_entries_[static_cast<std::size_t>(target)];
    if (extend) {
        if (!anchor_entry_) {
            anchor_entry_ = focus_entry_.value_or(target_entry);
        }
        SelectRange(*anchor_entry_, target_entry);
        focus_entry_ = target_entry;
    } else {
        SelectSingle(target_entry);
    }
    EnsureRowVisible(static_cast<std::size_t>(target));
    NotifySelectionChanged();
}

void FileListView::EnsureRowVisible(std::size_t row) {
    const float row_top = static_cast<float>(row) * kRowHeight;
    const float row_bottom = row_top + kRowHeight;
    const float view_height = rect_height(list_rect_);
    if (row_top < scroll_) {
        scroll_ = row_top;
    } else if (row_bottom > scroll_ + view_height) {
        scroll_ = row_bottom - view_height;
    }
    ClampScroll();
}

int FileListView::RowAt(float x, float y) const {
    if (!listing_ || !error_message_.empty() || !contains(list_rect_, x, y)) {
        return -1;
    }
    const float offset = y - list_rect_.top + scroll_;
    if (offset < 0.0f) {
        return -1;
    }
    const int row = static_cast<int>(offset / kRowHeight);
    if (row < 0 || static_cast<std::size_t>(row) >= visible_entries_.size()) {
        return -1;
    }
    return row;
}

int FileListView::HeaderAt(float x, float y) const {
    if (!contains(bounds_, x, y) || y >= bounds_.top + kListHeaderHeight) {
        return -1;
    }
    for (std::size_t index = 0; index < columns_.size(); ++index) {
        if (columns_[index].visible && x >= columns_[index].rect.left &&
            x < columns_[index].rect.right) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

int FileListView::LastVisibleColumn() const {
    for (int index = static_cast<int>(columns_.size()) - 1; index >= 0; --index) {
        if (columns_[static_cast<std::size_t>(index)].visible) {
            return index;
        }
    }
    return -1;
}

int FileListView::DividerAt(float x, float y) const {
    if (!contains(bounds_, x, y) || y >= bounds_.top + kListHeaderHeight) {
        return -1;
    }
    const int last = LastVisibleColumn();
    for (int index = 0; index < last; ++index) {
        const Column& column = columns_[static_cast<std::size_t>(index)];
        if (!column.visible) {
            continue;
        }
        int next = index + 1;
        while (next < last && !columns_[static_cast<std::size_t>(next)].visible) {
            ++next;
        }
        if (next > last) {
            continue;
        }
        if (std::abs(x - column.rect.right) <= kDividerHitHalfWidth) {
            return index;
        }
    }
    return -1;
}

void FileListView::UpdateColumnResize(float x) {
    if (resizing_column_ < 0) {
        return;
    }
    const int last = LastVisibleColumn();
    if (resizing_column_ >= last || last < 0) {
        return;
    }
    const std::size_t column = static_cast<std::size_t>(resizing_column_);
    const std::size_t last_column = static_cast<std::size_t>(last);

    const float min_width = minimum_column_width(column);
    const float last_min = minimum_column_width(last_column);
    float requested = resize_origin_widths_[column] + (x - resize_origin_x_);
    requested = std::max(min_width, requested);
    float last_width =
        resize_origin_widths_[last_column] - (requested - resize_origin_widths_[column]);
    if (last_width < last_min) {
        last_width = last_min;
        requested = resize_origin_widths_[column] +
                    (resize_origin_widths_[last_column] - last_min);
        requested = std::max(min_width, requested);
    }

    ColumnWidths widths = resize_origin_widths_;
    widths[column] = requested;
    widths[last_column] = last_width;
    column_widths_ = widths;
    RebuildColumns();
}

void FileListView::FitColumn(std::size_t index) {
    if (renderer_ == nullptr || index >= columns_.size() || !columns_[index].visible) {
        return;
    }
    // Measuring every row of a huge folder on a double-click would block the UI.
    // The first few thousand rows give a stable width for normal folders and a
    // good approximation for very large ones.
    constexpr std::size_t kMaxFittedRows = 4000;
    float widest =
        renderer_->measure_text(core::tr(columns_[index].label), 10.5f,
                                DWRITE_FONT_WEIGHT_SEMI_BOLD);
    if (listing_ && listing_->sort.key == columns_[index].key) {
        widest += 17.0f;
    }
    if (listing_) {
        std::size_t measured = 0;
        for (const std::uint32_t entry_index : visible_entries_) {
            if (measured >= kMaxFittedRows) {
                break;
            }
            if (entry_index >= listing_->entries->size()) {
                continue;
            }
            ++measured;
            const core::FileEntry& entry = (*listing_->entries)[entry_index];
            switch (index) {
            case 0:
                widest = std::max(
                    widest, renderer_->measure_text(
                                entry.name, 12.5f,
                                entry.is_directory ? DWRITE_FONT_WEIGHT_SEMI_BOLD
                                                   : DWRITE_FONT_WEIGHT_MEDIUM));
                break;
            case 1:
                widest = std::max(
                    widest, renderer_->measure_text(entry.type_label(), 11.5f,
                                                    DWRITE_FONT_WEIGHT_REGULAR));
                break;
            case 2:
                if (!entry.is_directory) {
                    widest = std::max(
                        widest, renderer_->measure_text(core::format_file_size(entry.size),
                                                        11.5f, DWRITE_FONT_WEIGHT_REGULAR));
                }
                break;
            default:
                widest = std::max(
                    widest, renderer_->measure_text(core::format_filetime(entry.last_write_ticks),
                                                    11.5f, DWRITE_FONT_WEIGHT_REGULAR));
                break;
            }
        }
    }
    const float padding = index == 0 ? 43.0f : index == 3 ? 20.0f : 18.0f;
    ColumnWidths widths = ResolvedColumnWidths();
    widths[index] =
        std::clamp(widest + padding, minimum_column_width(index), 4096.0f);

    // The resolved widths always fill the row, so shrinking the fitted column
    // leaves a gap that RebuildColumns would otherwise hand back to the same
    // column when it is the spare-space absorber. Give the gap to the last
    // visible column instead, which keeps the fit visible.
    const int last = LastVisibleColumn();
    if (last >= 0 && static_cast<std::size_t>(last) != index) {
        const float available =
            std::max(0.0f, bounds_.right - bounds_.left - kHorizontalPadding * 2.0f);
        float total = widths[0] + widths[2];
        if (columns_[1].visible) {
            total += widths[1];
        }
        if (columns_[3].visible) {
            total += widths[3];
        }
        if (total < available) {
            widths[static_cast<std::size_t>(last)] += available - total;
        }
    }

    column_widths_ = widths;
    RebuildColumns();
}

float FileListView::MaxScroll() const {
    if (!listing_) {
        return 0.0f;
    }
    return std::max(0.0f, static_cast<float>(visible_entries_.size()) * kRowHeight -
                              rect_height(list_rect_));
}

std::size_t FileListView::RowFromEntry(std::uint32_t entry_index) const {
    if (entry_index >= row_by_entry_.size() || row_by_entry_[entry_index] == kNoEntry) {
        return kNoRow;
    }
    return row_by_entry_[entry_index];
}

bool FileListView::RowVisible(std::size_t row) const {
    const float top = static_cast<float>(row) * kRowHeight;
    return top + kRowHeight > scroll_ && top < scroll_ + rect_height(list_rect_);
}

D2D1_RECT_F FileListView::RetryRect() const {
    const float center_x = (list_rect_.left + list_rect_.right) * 0.5f;
    const float center_y = (list_rect_.top + list_rect_.bottom) * 0.5f - 24.0f;
    return D2D1::RectF(center_x - 46.0f, center_y + 94.0f, center_x + 46.0f, center_y + 124.0f);
}

D2D1_RECT_F FileListView::ScrollTrack() const {
    return D2D1::RectF(bounds_.right - 12.0f, list_rect_.top + 6.0f, bounds_.right - 8.0f,
                       list_rect_.bottom - 6.0f);
}

D2D1_RECT_F FileListView::ScrollThumb() const {
    const D2D1_RECT_F track = ScrollTrack();
    if (!listing_) {
        return track;
    }
    const float content = static_cast<float>(visible_entries_.size()) * kRowHeight;
    const float view = rect_height(list_rect_);
    if (content <= view || content <= 0.0f) {
        return track;
    }
    const float track_height = rect_height(track);
    const float thumb_height = std::clamp(track_height * (view / content), 28.0f, track_height);
    const float max_scroll = MaxScroll();
    const float position = max_scroll > 0.0f ? (scroll_ / max_scroll) * (track_height - thumb_height)
                                             : 0.0f;
    return D2D1::RectF(track.left, track.top + position, track.right, track.top + position + thumb_height);
}

bool FileListView::EntrySelected(std::uint32_t entry_index) const {
    return selected_.contains(entry_index);
}

D2D1_RECT_F FileListView::MarqueeRect() const {
    return D2D1::RectF(std::min(marquee_start_.x, marquee_current_.x),
                       std::min(marquee_start_.y, marquee_current_.y),
                       std::max(marquee_start_.x, marquee_current_.x),
                       std::max(marquee_start_.y, marquee_current_.y));
}

void FileListView::UpdateMarqueeSelection() {
    if (!listing_) {
        return;
    }
    selected_ = marquee_base_selection_;
    const D2D1_RECT_F marquee = MarqueeRect();
    if (rect_width(marquee) < 1.0f && rect_height(marquee) < 1.0f) {
        return;
    }

    const std::size_t first_row =
        static_cast<std::size_t>(std::max(0, static_cast<int>((marquee.top - list_rect_.top + scroll_) / kRowHeight)));
    const std::size_t last_row =
        static_cast<std::size_t>(std::max(0, static_cast<int>((marquee.bottom - list_rect_.top + scroll_) / kRowHeight)));
    std::optional<std::uint32_t> first_entry;
    std::optional<std::uint32_t> last_entry;
    for (std::size_t row = first_row; row <= last_row && row < visible_entries_.size(); ++row) {
        const float top = list_rect_.top + static_cast<float>(row) * kRowHeight - scroll_;
        if (top + kRowHeight <= marquee.top || top >= marquee.bottom) {
            continue;
        }
        const std::uint32_t entry_index = visible_entries_[row];
        selected_.insert(entry_index);
        if (!first_entry) {
            first_entry = entry_index;
        }
        last_entry = entry_index;
    }
    if (first_entry) {
        anchor_entry_ = *first_entry;
        focus_entry_ = last_entry;
    }
    cache_dirty_ = true;
}

} // namespace uf::ui
