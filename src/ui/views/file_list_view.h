#pragma once

#include "core/filesystem/directory_listing.h"
#include "ui/rendering/renderer.h"
#include "ui/rendering/shell_icons.h"
#include "ui/rendering/thumbnail_cache.h"
#include "ui/theme/theme.h"
#include "ui/ui_geometry.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace uf::ui {

class FileListView {
public:
    using ColumnWidths = std::array<float, 4>;

    struct Callbacks {
        std::function<void(const core::FileEntry&)> open_entry;
        std::function<void(const std::vector<const core::FileEntry*>&)> context_menu;
        std::function<void(core::SortKey)> sort_requested;
        std::function<void()> retry;
        std::function<void()> selection_changed;
        /// Fired when the inline rename editor opens or closes, so the
        /// accessibility tree can add or remove its text field.
        std::function<void(bool)> renaming_changed;
        std::function<void(const core::FileEntry&, const std::wstring&)> rename_committed;
        /// Fired when a multi-selection is renamed from one inline editor. The
        /// entries arrive in visible row order and the anchor is the row whose
        /// name was edited.
        std::function<void(const std::vector<const core::FileEntry*>&, const std::wstring&,
                           const std::wstring&)>
            batch_rename_committed;
        /// Fired after a column divider drag, with the widths that should be
        /// remembered for the current folder. Zero means "automatic".
        std::function<void(const ColumnWidths&)> column_widths_changed;
    };

    /// Complete per-tab view state, including the loaded listing and the
    /// selected names. Names are used rather than indices so that a refresh or
    /// a resort reattaches the selection to the same entries.
    struct Snapshot {
        std::shared_ptr<const core::DirectoryListing> listing;
        std::vector<std::wstring> selected_names;
        std::wstring focus_name;
        std::wstring anchor_name;
        std::wstring error;
        std::wstring filter;
        std::wstring empty_title;
        std::wstring empty_hint;
        ColumnWidths column_widths{};
        float scroll = 0.0f;
        bool loading = false;
    };

    void SetCallbacks(Callbacks callbacks);
    void SetListing(std::shared_ptr<const core::DirectoryListing> listing,
                    bool preserve_selection = false);
    [[nodiscard]] Snapshot TakeSnapshot() const;
    void ApplySnapshot(Snapshot snapshot);
    void SetFilter(std::wstring filter);
    [[nodiscard]] std::wstring_view filter() const noexcept;
    [[nodiscard]] std::size_t visible_count() const noexcept;
    [[nodiscard]] ColumnWidths column_widths() const noexcept;
    void SetColumnWidths(ColumnWidths widths);
    void ResetColumnWidths();
    /// Applies the user's column preferences on top of the responsive widths.
    void SetColumnVisibility(bool show_type, bool show_date, bool show_size);
    /// Rebuilds the localized header labels after a language change.
    void RefreshColumnHeaders();
    [[nodiscard]] std::size_t column_count() const noexcept;
    [[nodiscard]] bool column_visible(std::size_t index) const noexcept;
    [[nodiscard]] std::wstring column_label(std::size_t index) const;
    [[nodiscard]] core::SortKey column_sort_key(std::size_t index) const;
    [[nodiscard]] D2D1_RECT_F column_rect(std::size_t index) const;
    /// True when the pointer is over a divider between two column headers.
    [[nodiscard]] bool WantsResizeCursor(float x, float y) const;
    void SetLoading(bool loading);
    void SetError(std::wstring message);
    /// Replaces the usual empty-folder message, for example after a search
    /// with no matches. Cleared automatically when a new load starts.
    void SetEmptyMessage(std::wstring title, std::wstring hint);
    void SetDropDestination(const std::wstring& destination);
    void SetThumbnail(const core::ThumbnailImage& image);
    /// Called once per visible candidate whose thumbnail has not been tried yet.
    void SetThumbnailRequest(std::function<void(std::wstring)> request);
    void Layout(D2D1_RECT_F bounds);
    void Paint(Renderer& renderer, const Theme& theme);

    bool OnMouseMove(float x, float y);
    bool OnMouseDown(float x, float y, Modifiers modifiers);
    bool OnMouseUp(float x, float y);
    bool OnMouseDoubleClick(float x, float y);
    bool OnMouseWheel(float x, float y, float delta, Modifiers modifiers);
    bool OnMouseLeave();
    bool OnKeyDown(UINT virtual_key, Modifiers modifiers);
    bool OnRightClick(float x, float y);
    bool OnChar(wchar_t character);

    [[nodiscard]] std::wstring DropDestinationAt(float x, float y) const;
    [[nodiscard]] const core::FileEntry* EntryAt(float x, float y) const;
    /// Returns the row's full name when the name column elides it, so the
    /// window can show the rest in a tooltip. Empty when the name fits.
    [[nodiscard]] std::optional<std::wstring> elided_name_at(float x, float y) const;
    [[nodiscard]] bool CanStartDrag(float x, float y) const;

    bool BeginRenameFocused();
    bool BeginRenameEntry(std::uint32_t entry_index);
    void CommitRename();
    void CancelRename();
    [[nodiscard]] bool IsRenaming() const noexcept;
    [[nodiscard]] std::wstring rename_text() const;
    [[nodiscard]] D2D1_RECT_F rename_editor_bounds() const;
    void SetRenameText(std::wstring text);
    [[nodiscard]] bool RenameContains(float x, float y) const;
    void SetCaretVisible(bool visible);
    [[nodiscard]] bool IsTypeAheadActive() const noexcept;
    bool SelectEntryByName(std::wstring_view name);

    void ClearSelection();
    [[nodiscard]] std::size_t selected_count() const noexcept;
    [[nodiscard]] std::vector<std::size_t> selected_rows() const;
    [[nodiscard]] std::uint64_t selected_bytes() const;
    /// True when at least one selected entry is a folder, so selected_bytes
    /// only totals the files in the selection.
    [[nodiscard]] bool selected_includes_folders() const;
    [[nodiscard]] std::vector<const core::FileEntry*> selected_entries() const;
    [[nodiscard]] const core::DirectoryListing* listing() const noexcept;
    [[nodiscard]] std::shared_ptr<const core::DirectoryListing> listing_shared() const noexcept;
    [[nodiscard]] bool has_selection() const noexcept;
    [[nodiscard]] D2D1_RECT_F bounds() const noexcept;

    // Read-only view of the visible rows for UI Automation, plus the two
    // operations accessibility clients can perform on them.
    [[nodiscard]] std::size_t row_count() const noexcept;
    [[nodiscard]] const core::FileEntry* row_entry(std::size_t row) const;
    [[nodiscard]] D2D1_RECT_F row_rect(std::size_t row) const;
    [[nodiscard]] bool row_selected(std::size_t row) const;
    [[nodiscard]] bool row_focused(std::size_t row) const;
    [[nodiscard]] std::optional<std::size_t> focused_row() const;
    [[nodiscard]] float scroll_offset() const noexcept;
    /// Vertical scrolling state for the UI Automation ScrollPattern. The
    /// percent is 0-100 and the view percent is the share of the full content
    /// that fits in the viewport.
    [[nodiscard]] bool can_scroll() const noexcept;
    [[nodiscard]] float scroll_percent() const noexcept;
    [[nodiscard]] float view_percent() const noexcept;
    /// Scrolls by whole rows or viewports and returns whether the offset moved.
    bool ScrollByRows(int rows);
    bool ScrollByPages(float pages);
    bool ScrollToFraction(float fraction);
    /// Brings one visible row into the viewport without selecting it.
    bool ScrollRowIntoView(std::size_t row);
    /// Moves the keyboard focus to a row without changing the selection. Used
    /// by UI Automation, where focusing an item must not collapse a
    /// multi-selection that a following AddToSelection is extending.
    bool focus_row(std::size_t row);
    bool select_row(std::size_t row, bool add, bool remove);
    void activate_row(std::size_t row);

private:
    struct Column {
        core::SortKey key = core::SortKey::Name;
        std::wstring label;
        D2D1_RECT_F rect{};
        bool visible = false;
        DWRITE_TEXT_ALIGNMENT alignment = DWRITE_TEXT_ALIGNMENT_LEADING;
    };

    void RebuildColumns();
    void RebuildVisibleRows();
    [[nodiscard]] ColumnWidths ResolvedColumnWidths() const;
    [[nodiscard]] int DividerAt(float x, float y) const;
    [[nodiscard]] int LastVisibleColumn() const;
    void UpdateColumnResize(float x);
    void FitColumn(std::size_t index);
    void ClampScroll();
    bool ScrollBy(float delta);
    void NotifySelectionChanged();
    void SelectSingle(std::uint32_t entry_index);
    void Toggle(std::uint32_t entry_index);
    void SelectRange(std::uint32_t from_entry, std::uint32_t to_entry);
    void ClearSelectionInternal();
    void ActivateRow(int row);
    void MoveFocus(int rows, bool extend);
    void EnsureRowVisible(std::size_t row);
    void PaintEmptyState(Renderer& renderer, const Theme& theme);
    void PaintHeader(Renderer& renderer, const Theme& theme);
    void PaintScrollbar(Renderer& renderer, const Theme& theme);
    void PaintRenameEditor(Renderer& renderer, const Theme& theme);
    void ClearRenameState();
    bool BeginBatchRename();
    [[nodiscard]] std::vector<const core::FileEntry*> SelectedEntriesInRowOrder() const;
    void TypeAhead(wchar_t character);
    void TypeAheadBackspace();
    void SelectTypeAheadMatch(std::size_t start_row);
    void RenameDeleteSelection();
    void RenameInsertText(std::wstring_view text);
    void RenameSetCaretFromX(float x);
    void RenameEnsureCaretVisible();
    [[nodiscard]] D2D1_RECT_F RenameEditorRect() const;
    [[nodiscard]] DWRITE_FONT_WEIGHT RenameWeight() const;
    [[nodiscard]] int RowAt(float x, float y) const;
    [[nodiscard]] int HeaderAt(float x, float y) const;
    [[nodiscard]] float MaxScroll() const;
    [[nodiscard]] std::size_t RowFromEntry(std::uint32_t entry_index) const;
    [[nodiscard]] bool RowVisible(std::size_t row) const;
    [[nodiscard]] D2D1_RECT_F RetryRect() const;
    [[nodiscard]] D2D1_RECT_F ScrollTrack() const;
    [[nodiscard]] D2D1_RECT_F ScrollThumb() const;
    [[nodiscard]] D2D1_RECT_F MarqueeRect() const;
    void UpdateMarqueeSelection();
    [[nodiscard]] bool EntrySelected(std::uint32_t entry_index) const;

    D2D1_RECT_F bounds_{};
    D2D1_RECT_F list_rect_{};
    std::shared_ptr<const core::DirectoryListing> listing_;
    std::wstring filter_;
    std::vector<std::uint32_t> visible_entries_;
    std::vector<std::uint32_t> row_by_entry_;
    std::unordered_set<std::uint32_t> selected_;
    std::optional<std::uint32_t> focus_entry_;
    std::optional<std::uint32_t> anchor_entry_;
    ShellIconCache shell_icons_;
    ThumbnailCache thumbnails_;
    std::function<void(std::wstring)> thumbnail_request_;
    mutable std::vector<const core::FileEntry*> selected_cache_;
    mutable bool cache_dirty_ = true;

    std::array<Column, 4> columns_{ {
        { core::SortKey::Name, L"Name", {}, false, DWRITE_TEXT_ALIGNMENT_LEADING },
        { core::SortKey::Type, L"Type", {}, false, DWRITE_TEXT_ALIGNMENT_LEADING },
        { core::SortKey::Size, L"Size", {}, false, DWRITE_TEXT_ALIGNMENT_TRAILING },
        { core::SortKey::DateModified, L"Date modified", {}, false, DWRITE_TEXT_ALIGNMENT_LEADING },
    } };

    ColumnWidths column_widths_{};
    ColumnWidths resize_origin_widths_{};
    bool show_type_column_ = true;
    bool show_date_column_ = true;
    bool show_size_column_ = true;
    float resize_origin_x_ = 0.0f;
    int resizing_column_ = -1;
    int hovered_divider_ = -1;

    bool loading_ = false;
    std::wstring error_message_;
    std::wstring empty_title_;
    std::wstring empty_hint_;
    Renderer* renderer_ = nullptr;
    std::optional<std::uint32_t> renaming_entry_;
    std::optional<std::uint32_t> drop_entry_;
    bool drop_background_ = false;
    bool batch_rename_ = false;
    std::wstring rename_buffer_;
    std::size_t rename_caret_ = 0;
    std::size_t rename_anchor_ = 0;
    float rename_scroll_ = 0.0f;
    bool caret_visible_ = true;
    std::wstring type_ahead_;
    std::chrono::steady_clock::time_point type_ahead_time_{};
    bool marquee_active_ = false;
    D2D1_POINT_2F marquee_start_{};
    D2D1_POINT_2F marquee_current_{};
    std::unordered_set<std::uint32_t> marquee_base_selection_;
    float scroll_ = 0.0f;
    int hovered_row_ = -1;
    int hovered_header_ = -1;
    int pressed_header_ = -1;
    bool retry_pressed_ = false;
    bool retry_hovered_ = false;
    bool scrollbar_hovered_ = false;
    bool scrollbar_dragging_ = false;
    float scrollbar_drag_offset_ = 0.0f;
    float scrollbar_drag_scroll_ = 0.0f;
    Callbacks callbacks_;
};

} // namespace uf::ui
