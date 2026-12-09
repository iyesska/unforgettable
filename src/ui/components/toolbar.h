#pragma once

#include "ui/rendering/renderer.h"
#include "ui/theme/theme.h"
#include "ui/ui_geometry.h"

#include <functional>
#include <string>
#include <vector>

namespace uf::ui {

struct ToolbarState {
    bool can_back = false;
    bool can_forward = false;
    bool can_up = false;
    bool loading = false;
    bool split = false;
    bool search_scope = false;
    bool search_archive = false;
    std::wstring path;
    std::wstring filter;
};

class Toolbar {
public:
    struct Callbacks {
        std::function<void()> back;
        std::function<void()> forward;
        std::function<void(D2D1_POINT_2F)> back_history;
        std::function<void(D2D1_POINT_2F)> forward_history;
        std::function<void()> up;
        std::function<void()> refresh;
        std::function<void(const std::wstring&)> navigate;
        std::function<void(D2D1_RECT_F)> hidden_crumbs;
        std::function<void()> settings;
        std::function<void()> toggle_split;
        std::function<void(bool)> editing_changed;
        std::function<void(const std::wstring&)> filter_changed;
        /// Fired after the address buffer changes, so the window can ask for
        /// completions without enumerating on the UI thread.
        std::function<void(const std::wstring&)> path_edited;
    };

    struct PathSegment {
        std::wstring label;
        std::wstring path;
    };

    void SetCallbacks(Callbacks callbacks);
    void SetState(ToolbarState state);
    void Layout(Renderer& renderer, D2D1_RECT_F bounds);
    void Paint(Renderer& renderer, const Theme& theme);

    bool OnMouseMove(float x, float y);
    bool OnMouseDown(float x, float y);
    bool OnMouseUp(float x, float y);
    /// Right-clicking Back or Forward opens its history menu.
    bool OnRightClick(float x, float y);
    void OnMouseLeave();
    bool OnKeyDown(UINT virtual_key, bool ctrl, bool shift, bool alt);
    bool OnChar(wchar_t character);

    void SetCaretVisible(bool visible);
    void CancelEditing();
    /// Commits the address or filter editor. Empty address input cancels the
    /// edit instead of beeping, so Tab can always leave the toolbar.
    void CommitActiveEditing();
    /// Leaves the editor without losing work: a live filter stays applied in
    /// display mode while a half-typed path is discarded.
    void DismissActiveEditing();
    void FocusPathForEditing();
    void FocusFilter();
    void CommitFilterEditing();
    void ClearFilter();
    void RefreshLayout(Renderer& renderer);

    [[nodiscard]] bool IsEditing() const noexcept;
    [[nodiscard]] bool IsFiltering() const noexcept;
    [[nodiscard]] bool HasActiveFilter() const noexcept;
    [[nodiscard]] bool WantsTextCursor(float x, float y) const;
    [[nodiscard]] D2D1_RECT_F bounds() const noexcept;
    [[nodiscard]] D2D1_RECT_F editor_rect() const noexcept;

    struct PathSuggestion {
        std::wstring name;
        std::wstring path;
    };

    /// Address-bar completions are requested and delivered asynchronously by
    /// the window. Results for a query the user has already changed are ignored.
    void SetPathSuggestions(std::wstring query, std::vector<PathSuggestion> suggestions);
    void ClearPathSuggestions();
    [[nodiscard]] bool showing_path_suggestions() const noexcept;
    [[nodiscard]] D2D1_RECT_F suggestions_rect() const noexcept;
    /// Activates one visible suggestion exactly like a click.
    bool ActivatePathSuggestion(std::size_t index);
    /// Highlights one visible suggestion without navigating.
    bool SelectPathSuggestion(std::size_t index);

    /// Painted after the file lists, because the list extends below the
    /// toolbar strip.
    void PaintPathSuggestions(Renderer& renderer, const Theme& theme);
    bool OnSuggestionMouseMove(float x, float y);
    bool OnSuggestionMouseDown(float x, float y);
    bool OnSuggestionMouseUp(float x, float y);

    struct AccessibilitySuggestion {
        std::wstring name;
        std::wstring path;
        D2D1_RECT_F rect{};
        /// True for the row highlighted by the keyboard, which is the one
        /// Enter opens and Tab completes.
        bool selected = false;
    };

    [[nodiscard]] std::vector<AccessibilitySuggestion> accessibility_suggestions() const;

    struct AccessibilityButton {
        std::wstring id;
        std::wstring name;
        D2D1_RECT_F rect{};
        bool enabled = true;
    };

    [[nodiscard]] std::vector<AccessibilityButton> accessibility_buttons() const;
    [[nodiscard]] D2D1_RECT_F path_rect() const noexcept;
    [[nodiscard]] D2D1_RECT_F filter_rect() const noexcept;
    [[nodiscard]] D2D1_RECT_F clear_filter_rect() const noexcept;
    [[nodiscard]] std::wstring path_text() const;
    [[nodiscard]] std::wstring filter_text() const;
    /// Path segments collapsed behind the ellipsis, outermost first.
    [[nodiscard]] const std::vector<PathSegment>& overflow_crumbs() const noexcept;
    [[nodiscard]] D2D1_RECT_F overflow_rect() const noexcept;

private:
    enum class TargetType {
        None,
        Back,
        Forward,
        Up,
        Refresh,
        Crumb,
        Pill,
        Pencil,
        ClearFilter,
        SplitView,
        Gear,
    };

    struct Target {
        TargetType type = TargetType::None;
        int index = -1;

        [[nodiscard]] bool operator==(const Target&) const = default;
    };

    struct Crumb {
        std::wstring label;
        std::wstring path;
        D2D1_RECT_F rect{};
        bool ellipsis = false;
    };

    void RebuildLayout(Renderer& renderer);
    Target HitTest(float x, float y) const;
    [[nodiscard]] bool IsEnabled(Target target) const;
    [[nodiscard]] bool FilterDisplay() const noexcept;
    void BeginEditing(bool select_all);
    void BeginFilter();
    void CommitEditing();
    void AfterFilterEdit();
    void NotifyEditingChanged(bool editing);
    void SetCaretFromX(float x);
    void DeleteSelection();
    void InsertText(std::wstring_view text);
    void EnsureCaretVisible(Renderer& renderer);
    [[nodiscard]] std::wstring SelectedText() const;
    [[nodiscard]] float MeasurePrefix(const Renderer& renderer, std::size_t length) const;
    void LayoutSuggestions();
    [[nodiscard]] int SuggestionAt(float x, float y) const;
    void MoveSuggestionSelection(int direction);
    void AcceptSuggestion(std::size_t index);
    void CompleteSuggestion(std::size_t index);

    Renderer* renderer_ = nullptr;
    D2D1_RECT_F bounds_{};
    ToolbarState state_;
    Callbacks callbacks_;

    D2D1_RECT_F back_rect_{};
    D2D1_RECT_F forward_rect_{};
    D2D1_RECT_F up_rect_{};
    D2D1_RECT_F refresh_rect_{};
    D2D1_RECT_F pill_rect_{};
    D2D1_RECT_F text_rect_{};
    D2D1_RECT_F pencil_rect_{};
    D2D1_RECT_F split_rect_{};
    D2D1_RECT_F gear_rect_{};
    std::vector<Crumb> crumbs_;
    std::vector<PathSegment> overflow_crumbs_;
    D2D1_RECT_F overflow_rect_{};

    std::wstring suggestion_query_;
    std::vector<PathSuggestion> suggestions_;
    std::vector<D2D1_RECT_F> suggestion_rects_;
    D2D1_RECT_F suggestions_rect_{};
    int suggestion_hovered_ = -1;
    int suggestion_pressed_ = -1;
    int suggestion_selected_ = -1;

    Target hovered_{};
    Target pressed_{};

    bool editing_ = false;
    bool filtering_ = false;
    bool caret_visible_ = true;
    std::wstring edit_buffer_;
    std::size_t caret_ = 0;
    std::size_t anchor_ = 0;
    float edit_scroll_ = 0.0f;
    float last_dpi_ = 96.0f;
};

} // namespace uf::ui
