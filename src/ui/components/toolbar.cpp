#include "ui/components/toolbar.h"

#include "core/filesystem/path_utils.h"
#include "core/text/localization.h"
#include "platform/windows/clipboard.h"
#include "ui/rendering/icons.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace uf::ui {
namespace {
constexpr float kButtonSize = 30.0f;
constexpr float kButtonGap = 4.0f;
constexpr float kSidePadding = 16.0f;
constexpr float kPathFontSize = 12.5f;
constexpr DWRITE_FONT_WEIGHT kPathFontWeight = DWRITE_FONT_WEIGHT_MEDIUM;
constexpr float kSuggestionRowHeight = 30.0f;
constexpr float kSuggestionPadding = 6.0f;
constexpr std::size_t kMaxSuggestions = 8;

D2D1_RECT_F nav_rect(float left, float top) {
    return D2D1::RectF(left, top, left + kButtonSize, top + kButtonSize);
}
} // namespace

void Toolbar::SetCallbacks(Callbacks callbacks) {
    callbacks_ = std::move(callbacks);
}

void Toolbar::SetState(ToolbarState state) {
    state_ = std::move(state);
}

void Toolbar::Layout(Renderer& renderer, D2D1_RECT_F bounds) {
    bounds_ = bounds;
    RebuildLayout(renderer);
}

void Toolbar::RefreshLayout(Renderer& renderer) {
    RebuildLayout(renderer);
}

void Toolbar::RebuildLayout(Renderer& renderer) {
    renderer_ = &renderer;
    last_dpi_ = renderer.dpi();
    const float button_y = bounds_.top + (kToolbarHeight - kButtonSize) * 0.5f;
    float x = bounds_.left + kSidePadding;
    back_rect_ = nav_rect(x, button_y);
    x += kButtonSize + kButtonGap;
    forward_rect_ = nav_rect(x, button_y);
    x += kButtonSize + kButtonGap;
    up_rect_ = nav_rect(x, button_y);
    x += kButtonSize + kButtonGap;
    refresh_rect_ = nav_rect(x, button_y);

    gear_rect_ = D2D1::RectF(bounds_.right - kSidePadding - kButtonSize,
                             button_y, bounds_.right - kSidePadding, button_y + kButtonSize);
    split_rect_ = D2D1::RectF(gear_rect_.left - kButtonGap - kButtonSize, button_y,
                              gear_rect_.left - kButtonGap, button_y + kButtonSize);

    const float pill_left = refresh_rect_.right + 14.0f;
    const float pill_right = std::max(pill_left + 100.0f, split_rect_.left - 14.0f);
    pill_rect_ = D2D1::RectF(pill_left, bounds_.top + 12.0f,
                             pill_right, bounds_.top + 12.0f + 32.0f);
    pencil_rect_ = D2D1::RectF(pill_rect_.right - 28.0f, pill_rect_.top,
                               pill_rect_.right - 4.0f, pill_rect_.bottom);
    const bool filter_display = FilterDisplay();
    const float text_left = filter_display ? pill_rect_.left + 34.0f : pill_rect_.left + 12.0f;
    float text_right = filter_display
                           ? pill_rect_.right - 34.0f
                           : (editing_ ? pill_rect_.right - 12.0f : pencil_rect_.left - 6.0f);
    text_rect_ = D2D1::RectF(text_left, pill_rect_.top, std::max(text_left, text_right),
                             pill_rect_.bottom);
    LayoutSuggestions();

    crumbs_.clear();
    overflow_crumbs_.clear();
    overflow_rect_ = {};
    if (filter_display || editing_ || state_.path.empty()) {
        return;
    }

    struct Spec {
        std::wstring label;
        std::wstring path;
        bool ellipsis = false;
    };

    std::vector<Spec> specs;
    for (const core::BreadcrumbSegment& segment : core::breadcrumb_segments(state_.path)) {
        specs.push_back({ segment.label, segment.path });
    }
    if (specs.empty()) {
        return;
    }

    const float available = rect_width(text_rect_);
    // The last crumb is painted semi-bold while the others are medium, so it
    // has to be measured with the weight that will actually be drawn.
    const auto crumb_weight = [](std::size_t index, std::size_t count) {
        return index + 1 == count ? DWRITE_FONT_WEIGHT_SEMI_BOLD : kPathFontWeight;
    };
    auto specs_width = [&](const std::vector<Spec>& values) {
        float width = 0.0f;
        for (std::size_t index = 0; index < values.size(); ++index) {
            width += renderer.measure_text(values[index].label, kPathFontSize,
                                           crumb_weight(index, values.size())) +
                     10.0f;
            if (index + 1 < values.size()) {
                width += 12.0f;
            }
        }
        return width;
    };

    if (specs.size() > 2 && specs_width(specs) > available) {
        Spec ellipsis_spec{ L"\u2026", L"", true };
        std::vector<Spec> best;
        int best_start = static_cast<int>(specs.size()) - 1;
        best.push_back(specs.front());
        best.push_back(ellipsis_spec);
        best.push_back(specs.back());

        for (int start = static_cast<int>(specs.size()) - 2; start >= 1; --start) {
            std::vector<Spec> candidate;
            candidate.push_back(specs.front());
            candidate.push_back(ellipsis_spec);
            for (std::size_t index = static_cast<std::size_t>(start); index < specs.size(); ++index) {
                candidate.push_back(specs[index]);
            }
            if (specs_width(candidate) <= available) {
                best = std::move(candidate);
                best_start = start;
            } else {
                break;
            }
        }
        for (int index = 1; index < best_start; ++index) {
            const Spec& hidden = specs[static_cast<std::size_t>(index)];
            overflow_crumbs_.push_back({ hidden.label, hidden.path });
        }
        specs = std::move(best);
    }

    float crumb_x = text_rect_.left;
    for (std::size_t index = 0; index < specs.size(); ++index) {
        const float label_width = renderer.measure_text(
            specs[index].label, kPathFontSize, crumb_weight(index, specs.size()));
        const float width = label_width + 10.0f;
        Crumb crumb;
        crumb.label = specs[index].label;
        crumb.path = specs[index].path;
        crumb.ellipsis = specs[index].ellipsis;
        crumb.rect = D2D1::RectF(crumb_x, pill_rect_.top + 4.0f, crumb_x + width,
                                 pill_rect_.bottom - 4.0f);
        if (crumb.ellipsis) {
            overflow_rect_ = crumb.rect;
        }
        crumbs_.push_back(std::move(crumb));
        crumb_x += width + 12.0f;
    }
}

void Toolbar::Paint(Renderer& renderer, const Theme& theme) {
    ID2D1HwndRenderTarget* target = renderer.target();
    if (target == nullptr) {
        return;
    }

    if (ID2D1SolidColorBrush* background = renderer.brush(theme.content)) {
        target->FillRectangle(bounds_, background);
    }
    if (ID2D1SolidColorBrush* border = renderer.brush(theme.border)) {
        target->DrawLine(D2D1::Point2F(bounds_.left, bounds_.bottom - 0.5f),
                         D2D1::Point2F(bounds_.right, bounds_.bottom - 0.5f), border, 1.0f);
    }

    auto draw_nav = [&](D2D1_RECT_F rect, Icon icon, TargetType type, bool enabled) {
        const bool hovered = hovered_.type == type && enabled;
        const bool pressed = pressed_.type == type && enabled;
        if ((hovered || pressed) && enabled) {
            if (ID2D1SolidColorBrush* brush =
                    renderer.brush(pressed ? theme.active : theme.hover)) {
                target->FillRoundedRectangle(D2D1::RoundedRect(rect, 7.0f, 7.0f), brush);
            }
        }
        const D2D1_RECT_F icon_rect = D2D1::RectF(
            rect.left + (kButtonSize - 16.0f) * 0.5f, rect.top + (kButtonSize - 16.0f) * 0.5f,
            rect.left + (kButtonSize + 16.0f) * 0.5f, rect.top + (kButtonSize + 16.0f) * 0.5f);
        D2D1_COLOR_F color = theme.text_muted;
        if (enabled) {
            color = hovered ? theme.text : theme.text_secondary;
        }
        draw_icon(renderer, icon, icon_rect, color, 1.35f);
    };

    draw_nav(back_rect_, Icon::Back, TargetType::Back, state_.can_back);
    draw_nav(forward_rect_, Icon::Forward, TargetType::Forward, state_.can_forward);
    draw_nav(up_rect_, Icon::Up, TargetType::Up, state_.can_up);
    draw_nav(refresh_rect_, Icon::Refresh, TargetType::Refresh, true);

    const bool pill_hovered = hovered_.type == TargetType::Pill;
    const bool filter_display = FilterDisplay();
    D2D1_COLOR_F pill_fill = theme.raised;
    D2D1_COLOR_F pill_border =
        (editing_ || filtering_)
            ? theme.accent
            : (filter_display ? theme.border_strong
                              : (pill_hovered ? theme.border_strong : theme.border));
    if (ID2D1SolidColorBrush* brush = renderer.brush(pill_fill)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(pill_rect_, 8.0f, 8.0f), brush);
    }
    if (ID2D1SolidColorBrush* brush = renderer.brush(pill_border)) {
        target->DrawRoundedRectangle(D2D1::RoundedRect(pill_rect_, 8.0f, 8.0f), brush, 1.0f);
    }
    if (filter_display) {
        draw_icon(renderer, Icon::Search,
                  D2D1::RectF(pill_rect_.left + 11.0f, pill_rect_.top + 9.0f,
                              pill_rect_.left + 27.0f, pill_rect_.top + 25.0f),
                  filtering_ ? theme.accent : theme.text_muted, 1.2f);
    }

    renderer.push_clip(text_rect_);
    if (filter_display) {
        const std::wstring_view shown =
            filtering_ ? std::wstring_view(edit_buffer_) : std::wstring_view(state_.filter);
        if (filtering_) {
            EnsureCaretVisible(renderer);
            const std::size_t selection_start = std::min(caret_, anchor_);
            const std::size_t selection_end = std::max(caret_, anchor_);
            if (selection_start != selection_end) {
                const float start_x =
                    text_rect_.left - edit_scroll_ + MeasurePrefix(renderer, selection_start);
                const float end_x =
                    text_rect_.left - edit_scroll_ + MeasurePrefix(renderer, selection_end);
                if (ID2D1SolidColorBrush* selection = renderer.brush(theme.accent_soft)) {
                    target->FillRectangle(D2D1::RectF(start_x, pill_rect_.top + 7.0f, end_x,
                                                      pill_rect_.bottom - 7.0f),
                                          selection);
                }
            }
        }
        if (shown.empty()) {
            const wchar_t* placeholder =
                state_.search_archive ? L"Search inside this archive"
                : state_.search_scope ? L"Search this folder and subfolders"
                                      : L"Filter this folder";
            renderer.draw_text(core::tr(placeholder),
                               D2D1::RectF(text_rect_.left, pill_rect_.top, text_rect_.right,
                                           pill_rect_.bottom),
                               kPathFontSize, kPathFontWeight, theme.text_muted);
        } else {
            renderer.draw_text(shown,
                               D2D1::RectF(text_rect_.left - edit_scroll_, pill_rect_.top,
                                           text_rect_.left - edit_scroll_ + 8192.0f,
                                           pill_rect_.bottom),
                               kPathFontSize, kPathFontWeight,
                               filtering_ ? theme.text : theme.text_secondary);
        }
        if (filtering_ && caret_visible_) {
            const float visible_caret =
                shown.empty() ? text_rect_.left
                              : text_rect_.left - edit_scroll_ + MeasurePrefix(renderer, caret_);
            if (ID2D1SolidColorBrush* caret_brush = renderer.brush(theme.accent)) {
                target->DrawLine(D2D1::Point2F(visible_caret, pill_rect_.top + 9.0f),
                                 D2D1::Point2F(visible_caret, pill_rect_.bottom - 9.0f),
                                 caret_brush, 1.35f);
            }
        }
    } else if (editing_) {
        EnsureCaretVisible(renderer);
        const std::size_t selection_start = std::min(caret_, anchor_);
        const std::size_t selection_end = std::max(caret_, anchor_);
        if (selection_start != selection_end) {
            const float start_x =
                text_rect_.left - edit_scroll_ + MeasurePrefix(renderer, selection_start);
            const float end_x =
                text_rect_.left - edit_scroll_ + MeasurePrefix(renderer, selection_end);
            if (ID2D1SolidColorBrush* selection = renderer.brush(theme.accent_soft)) {
                target->FillRectangle(D2D1::RectF(start_x, pill_rect_.top + 7.0f, end_x,
                                                  pill_rect_.bottom - 7.0f),
                                      selection);
            }
        }

        renderer.draw_text(edit_buffer_,
                           D2D1::RectF(text_rect_.left - edit_scroll_, pill_rect_.top,
                                       text_rect_.left - edit_scroll_ + 8192.0f,
                                       pill_rect_.bottom),
                           kPathFontSize, kPathFontWeight, theme.text);
        if (caret_visible_) {
            const float caret_x =
                text_rect_.left - edit_scroll_ + MeasurePrefix(renderer, caret_);
            if (ID2D1SolidColorBrush* caret_brush = renderer.brush(theme.accent)) {
                target->DrawLine(D2D1::Point2F(caret_x, pill_rect_.top + 9.0f),
                                 D2D1::Point2F(caret_x, pill_rect_.bottom - 9.0f),
                                 caret_brush, 1.35f);
            }
        }
    } else if (crumbs_.empty()) {
        renderer.draw_text(core::tr(L"Select a folder"),
                           D2D1::RectF(text_rect_.left, pill_rect_.top,
                                       text_rect_.right, pill_rect_.bottom),
                           kPathFontSize, kPathFontWeight, theme.text_muted);
    } else {
        for (std::size_t index = 0; index < crumbs_.size(); ++index) {
            const Crumb& crumb = crumbs_[index];
            const bool hovered = hovered_.type == TargetType::Crumb &&
                                 hovered_.index == static_cast<int>(index);
            if (hovered) {
                if (ID2D1SolidColorBrush* brush = renderer.brush(theme.hover)) {
                    target->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(crumb.rect.left - 1.0f, crumb.rect.top,
                                                      crumb.rect.right, crumb.rect.bottom),
                                          5.0f, 5.0f),
                        brush);
                }
            }
            const bool last = index + 1 == crumbs_.size();
            renderer.draw_text(crumb.label,
                               D2D1::RectF(crumb.rect.left + 5.0f, crumb.rect.top,
                                           crumb.rect.right - 3.0f, crumb.rect.bottom),
                               kPathFontSize,
                               last ? DWRITE_FONT_WEIGHT_SEMI_BOLD : kPathFontWeight,
                               crumb.ellipsis ? theme.text_muted
                                              : (last ? theme.text : theme.text_secondary));
            if (!last) {
                const D2D1_RECT_F chevron = D2D1::RectF(crumb.rect.right + 2.0f,
                                                        pill_rect_.top + 11.0f,
                                                        crumb.rect.right + 12.0f,
                                                        pill_rect_.top + 21.0f);
                draw_icon(renderer, Icon::ChevronRight, chevron, theme.text_muted, 1.2f);
            }
        }
    }
    renderer.pop_clip();

    if (filter_display) {
        const bool has_text = state_.search_scope ||
                              (filtering_ ? !edit_buffer_.empty() : !state_.filter.empty());
        if (has_text) {
            const bool clear_hovered = hovered_.type == TargetType::ClearFilter;
            if (clear_hovered) {
                if (ID2D1SolidColorBrush* brush = renderer.brush(theme.hover)) {
                    target->FillRoundedRectangle(
                        D2D1::RoundedRect(
                            D2D1::RectF(pencil_rect_.left, pencil_rect_.top + 4.0f,
                                        pencil_rect_.right, pencil_rect_.bottom - 4.0f),
                            5.0f, 5.0f),
                        brush);
                }
            }
            const D2D1_RECT_F clear_icon =
                D2D1::RectF(pencil_rect_.left + 5.0f, pencil_rect_.top + 9.0f,
                            pencil_rect_.left + 19.0f, pencil_rect_.top + 23.0f);
            draw_icon(renderer, Icon::Close, clear_icon,
                      clear_hovered ? theme.text : theme.text_muted, 1.15f);
        }
    } else if (!editing_) {
        const bool pencil_hovered = hovered_.type == TargetType::Pencil;
        const D2D1_RECT_F pencil_icon = D2D1::RectF(
            pencil_rect_.left + 4.0f, pencil_rect_.top + 8.0f, pencil_rect_.left + 20.0f,
            pencil_rect_.top + 24.0f);
        if (pencil_hovered) {
            if (ID2D1SolidColorBrush* brush = renderer.brush(theme.hover)) {
                target->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(pencil_rect_.left, pencil_rect_.top + 4.0f,
                                                  pencil_rect_.right, pencil_rect_.bottom - 4.0f),
                                      5.0f, 5.0f),
                    brush);
            }
        }
        draw_icon(renderer, Icon::Pencil, pencil_icon,
                  pencil_hovered ? theme.text : theme.text_muted, 1.15f);
    }

    const bool split_hovered = hovered_.type == TargetType::SplitView;
    if (split_hovered || state_.split) {
        if (ID2D1SolidColorBrush* brush =
                renderer.brush(state_.split ? theme.accent_soft : theme.hover)) {
            target->FillRoundedRectangle(D2D1::RoundedRect(split_rect_, 7.0f, 7.0f), brush);
        }
    }
    const D2D1_RECT_F split_icon = D2D1::RectF(
        split_rect_.left + 7.0f, split_rect_.top + 7.0f, split_rect_.left + 23.0f,
        split_rect_.top + 23.0f);
    draw_icon(renderer, Icon::Split, split_icon,
              state_.split ? theme.accent : (split_hovered ? theme.text : theme.text_secondary),
              1.25f);

    const bool gear_hovered = hovered_.type == TargetType::Gear;
    if (gear_hovered) {
        if (ID2D1SolidColorBrush* brush = renderer.brush(theme.hover)) {
            target->FillRoundedRectangle(D2D1::RoundedRect(gear_rect_, 7.0f, 7.0f), brush);
        }
    }
    const D2D1_RECT_F gear_icon = D2D1::RectF(
        gear_rect_.left + 7.0f, gear_rect_.top + 7.0f, gear_rect_.left + 23.0f,
        gear_rect_.top + 23.0f);
    draw_icon(renderer, Icon::Gear, gear_icon, gear_hovered ? theme.text : theme.text_secondary,
              1.25f);
}

bool Toolbar::OnMouseMove(float x, float y) {
    const Target target = HitTest(x, y);
    if (target == hovered_) {
        return false;
    }
    hovered_ = target;
    return true;
}

bool Toolbar::OnRightClick(float x, float y) {
    if (state_.can_back && callbacks_.back_history && contains(back_rect_, x, y)) {
        callbacks_.back_history(D2D1::Point2F(back_rect_.left, back_rect_.bottom + 4.0f));
        return true;
    }
    if (state_.can_forward && callbacks_.forward_history &&
        contains(forward_rect_, x, y)) {
        callbacks_.forward_history(
            D2D1::Point2F(forward_rect_.left, forward_rect_.bottom + 4.0f));
        return true;
    }
    return false;
}

bool Toolbar::OnMouseDown(float x, float y) {
    const Target target = HitTest(x, y);
    if ((editing_ || filtering_) && target.type == TargetType::Pill) {
        // The editor opens with the whole value selected. Keep that selection
        // when the field is clicked again, otherwise a second click turns
        // "type a new value" into "append to the old one". A further click
        // still places the caret for editing part of the value.
        const bool all_selected =
            anchor_ == 0 && caret_ == edit_buffer_.size() && !edit_buffer_.empty();
        if (!all_selected) {
            SetCaretFromX(x);
        }
        pressed_ = {};
        return true;
    }
    if (FilterDisplay() && !filtering_ && target.type == TargetType::Pill) {
        BeginFilter();
        return true;
    }
    if (FilterDisplay() && target.type == TargetType::ClearFilter) {
        pressed_ = target;
        return true;
    }
    if (target.type == TargetType::None || !IsEnabled(target)) {
        pressed_ = {};
        return false;
    }
    pressed_ = target;
    return true;
}

bool Toolbar::OnMouseUp(float x, float y) {
    const Target target = HitTest(x, y);
    const Target pressed = pressed_;
    pressed_ = {};
    if (pressed.type == TargetType::None) {
        return false;
    }
    if (!(target == pressed)) {
        return true;
    }

    switch (pressed.type) {
    case TargetType::Back:
        CancelEditing();
        if (callbacks_.back) {
            callbacks_.back();
        }
        break;
    case TargetType::Forward:
        CancelEditing();
        if (callbacks_.forward) {
            callbacks_.forward();
        }
        break;
    case TargetType::Up:
        CancelEditing();
        if (callbacks_.up) {
            callbacks_.up();
        }
        break;
    case TargetType::Refresh:
        CancelEditing();
        if (callbacks_.refresh) {
            callbacks_.refresh();
        }
        break;
    case TargetType::Crumb:
        if (pressed.index >= 0 && static_cast<std::size_t>(pressed.index) < crumbs_.size()) {
            const Crumb& crumb = crumbs_[static_cast<std::size_t>(pressed.index)];
            if (crumb.ellipsis) {
                if (callbacks_.hidden_crumbs) {
                    callbacks_.hidden_crumbs(crumb.rect);
                } else {
                    BeginEditing(true);
                }
            } else if (callbacks_.navigate) {
                callbacks_.navigate(crumb.path);
            }
        }
        break;
    case TargetType::Pill:
        if (FilterDisplay()) {
            BeginFilter();
        } else {
            BeginEditing(true);
        }
        break;
    case TargetType::Pencil:
        BeginEditing(true);
        break;
    case TargetType::ClearFilter:
        ClearFilter();
        break;
    case TargetType::Gear:
        DismissActiveEditing();
        if (callbacks_.settings) {
            callbacks_.settings();
        }
        break;
    case TargetType::SplitView:
        DismissActiveEditing();
        if (callbacks_.toggle_split) {
            callbacks_.toggle_split();
        }
        break;
    case TargetType::None:
        break;
    }
    return true;
}

void Toolbar::OnMouseLeave() {
    hovered_ = {};
    suggestion_hovered_ = -1;
}

void Toolbar::SetCaretVisible(bool visible) {
    if (caret_visible_ == visible) {
        return;
    }
    caret_visible_ = visible;
}

void Toolbar::CancelEditing() {
    if (filtering_) {
        ClearFilter();
        return;
    }
    if (!editing_) {
        return;
    }
    ClearPathSuggestions();
    editing_ = false;
    edit_buffer_.clear();
    caret_ = 0;
    anchor_ = 0;
    edit_scroll_ = 0.0f;
    NotifyEditingChanged(false);
}

void Toolbar::CommitActiveEditing() {
    if (filtering_) {
        CommitFilterEditing();
        return;
    }
    if (!editing_) {
        return;
    }
    const std::wstring normalized = core::normalize_path(edit_buffer_, state_.path);
    if (normalized.empty() || core::paths_equal(normalized, state_.path)) {
        CancelEditing();
        return;
    }
    CommitEditing();
}

void Toolbar::DismissActiveEditing() {
    if (filtering_) {
        CommitFilterEditing();
        return;
    }
    CancelEditing();
}

void Toolbar::FocusPathForEditing() {
    if (filtering_) {
        CommitFilterEditing();
    }
    BeginEditing(true);
}

void Toolbar::FocusFilter() {
    BeginFilter();
}

void Toolbar::CommitFilterEditing() {
    if (!filtering_) {
        return;
    }
    ClearPathSuggestions();
    filtering_ = false;
    edit_buffer_.clear();
    caret_ = 0;
    anchor_ = 0;
    edit_scroll_ = 0.0f;
    NotifyEditingChanged(false);
}

void Toolbar::ClearFilter() {
    const bool was_filtering = filtering_;
    const bool had_filter = !state_.filter.empty();
    const bool exit_scope = state_.search_scope;
    ClearPathSuggestions();
    filtering_ = false;
    edit_buffer_.clear();
    caret_ = 0;
    anchor_ = 0;
    edit_scroll_ = 0.0f;
    state_.filter.clear();
    if ((had_filter || was_filtering || exit_scope) && callbacks_.filter_changed) {
        callbacks_.filter_changed(L"");
    }
    if (was_filtering) {
        NotifyEditingChanged(false);
    }
}

bool Toolbar::IsFiltering() const noexcept {
    return filtering_;
}

bool Toolbar::HasActiveFilter() const noexcept {
    return !state_.filter.empty();
}

bool Toolbar::FilterDisplay() const noexcept {
    // An address edit temporarily takes over the pill even while a filter or
    // search is active, otherwise typing a path would be invisible.
    return !editing_ && (filtering_ || state_.search_scope || !state_.filter.empty());
}

void Toolbar::BeginFilter() {
    if (editing_) {
        CancelEditing();
    }
    filtering_ = true;
    edit_buffer_ = state_.filter;
    edit_scroll_ = 0.0f;
    hovered_ = {};
    pressed_ = {};
    caret_ = edit_buffer_.size();
    anchor_ = 0;
    caret_visible_ = true;
    NotifyEditingChanged(true);
}

void Toolbar::AfterFilterEdit() {
    state_.filter = edit_buffer_;
    if (callbacks_.filter_changed) {
        callbacks_.filter_changed(edit_buffer_);
    }
}

bool Toolbar::OnKeyDown(UINT virtual_key, bool ctrl, bool shift, bool alt) {
    if ((!editing_ && !filtering_) || alt) {
        return false;
    }
    caret_visible_ = true;

    if (!filtering_ && showing_path_suggestions()) {
        switch (virtual_key) {
        case VK_DOWN:
            MoveSuggestionSelection(1);
            return true;
        case VK_UP:
            MoveSuggestionSelection(-1);
            return true;
        case VK_RETURN:
            if (suggestion_selected_ >= 0) {
                AcceptSuggestion(static_cast<std::size_t>(suggestion_selected_));
                return true;
            }
            break;
        case VK_TAB:
            CompleteSuggestion(suggestion_selected_ >= 0
                                   ? static_cast<std::size_t>(suggestion_selected_)
                                   : 0);
            return true;
        case VK_ESCAPE:
            ClearPathSuggestions();
            return true;
        default:
            break;
        }
    }

    if (ctrl && virtual_key == 'F' && editing_) {
        BeginFilter();
        return true;
    }
    if (ctrl && virtual_key == 'L' && filtering_) {
        FocusPathForEditing();
        return true;
    }

    switch (virtual_key) {
    case VK_RETURN:
        if (filtering_) {
            CommitFilterEditing();
        } else {
            CommitEditing();
        }
        return true;
    case VK_ESCAPE:
        if (filtering_) {
            ClearFilter();
        } else {
            CancelEditing();
        }
        return true;
    case VK_LEFT:
        if (caret_ > 0) {
            --caret_;
        }
        if (!shift) {
            anchor_ = caret_;
        }
        return true;
    case VK_RIGHT:
        if (caret_ < edit_buffer_.size()) {
            ++caret_;
        }
        if (!shift) {
            anchor_ = caret_;
        }
        return true;
    case VK_HOME:
        caret_ = 0;
        if (!shift) {
            anchor_ = caret_;
        }
        return true;
    case VK_END:
        caret_ = edit_buffer_.size();
        if (!shift) {
            anchor_ = caret_;
        }
        return true;
    case VK_BACK:
        if (caret_ != anchor_) {
            DeleteSelection();
        } else if (caret_ > 0) {
            edit_buffer_.erase(caret_ - 1, 1);
            --caret_;
            anchor_ = caret_;
        }
        if (filtering_) {
            AfterFilterEdit();
        }
        return true;
    case VK_DELETE:
        if (caret_ != anchor_) {
            DeleteSelection();
        } else if (caret_ < edit_buffer_.size()) {
            edit_buffer_.erase(caret_, 1);
        }
        if (filtering_) {
            AfterFilterEdit();
        }
        return true;
    default:
        break;
    }

    if (!ctrl) {
        return false;
    }

    if (virtual_key == 'A') {
        anchor_ = 0;
        caret_ = edit_buffer_.size();
        return true;
    }
    if (virtual_key == 'C' || virtual_key == 'X') {
        if (caret_ != anchor_) {
            platform::set_clipboard_text(nullptr, SelectedText());
            if (virtual_key == 'X') {
                DeleteSelection();
                if (filtering_) {
                    AfterFilterEdit();
                }
            }
        }
        return true;
    }
    if (virtual_key == 'V') {
        std::wstring text = platform::get_clipboard_text(nullptr);
        if (!text.empty()) {
            InsertText(text);
            if (filtering_) {
                AfterFilterEdit();
            }
        }
        return true;
    }
    return false;
}

bool Toolbar::OnChar(wchar_t character) {
    if ((!editing_ && !filtering_) || character < 32 || character == 127) {
        return false;
    }
    caret_visible_ = true;
    InsertText(std::wstring_view(&character, 1));
    if (filtering_) {
        AfterFilterEdit();
    }
    return true;
}

bool Toolbar::IsEditing() const noexcept {
    return editing_ || filtering_;
}

bool Toolbar::WantsTextCursor(float x, float y) const {
    return (editing_ || filtering_) && contains(pill_rect_, x, y);
}

D2D1_RECT_F Toolbar::bounds() const noexcept {
    return bounds_;
}

D2D1_RECT_F Toolbar::editor_rect() const noexcept {
    return pill_rect_;
}

D2D1_RECT_F Toolbar::path_rect() const noexcept {
    return text_rect_;
}

D2D1_RECT_F Toolbar::filter_rect() const noexcept {
    return text_rect_;
}

D2D1_RECT_F Toolbar::clear_filter_rect() const noexcept {
    return pencil_rect_;
}

std::wstring Toolbar::path_text() const {
    return editing_ ? edit_buffer_ : state_.path;
}

std::wstring Toolbar::filter_text() const {
    return filtering_ ? edit_buffer_ : state_.filter;
}

const std::vector<Toolbar::PathSegment>& Toolbar::overflow_crumbs() const noexcept {
    return overflow_crumbs_;
}

D2D1_RECT_F Toolbar::overflow_rect() const noexcept {
    return overflow_rect_;
}

bool Toolbar::showing_path_suggestions() const noexcept {
    return editing_ && !filtering_ && !suggestions_.empty() &&
           suggestion_query_ == edit_buffer_;
}

D2D1_RECT_F Toolbar::suggestions_rect() const noexcept {
    return suggestions_rect_;
}

void Toolbar::SetPathSuggestions(std::wstring query,
                                 std::vector<PathSuggestion> suggestions) {
    if (!editing_ || filtering_ || query != edit_buffer_) {
        return;
    }
    if (suggestions.size() > kMaxSuggestions) {
        suggestions.resize(kMaxSuggestions);
    }
    if (query == suggestion_query_ && suggestions.size() == suggestions_.size()) {
        bool identical = true;
        for (std::size_t index = 0; index < suggestions.size(); ++index) {
            if (suggestions[index].path != suggestions_[index].path) {
                identical = false;
                break;
            }
        }
        if (identical) {
            return;
        }
    }
    suggestion_query_ = std::move(query);
    suggestions_ = std::move(suggestions);
    suggestion_hovered_ = -1;
    suggestion_pressed_ = -1;
    suggestion_selected_ = -1;
    LayoutSuggestions();
}

void Toolbar::ClearPathSuggestions() {
    if (suggestions_.empty() && suggestion_query_.empty()) {
        return;
    }
    suggestion_query_.clear();
    suggestions_.clear();
    suggestion_rects_.clear();
    suggestions_rect_ = {};
    suggestion_hovered_ = -1;
    suggestion_pressed_ = -1;
    suggestion_selected_ = -1;
}

void Toolbar::LayoutSuggestions() {
    suggestions_rect_ = {};
    suggestion_rects_.clear();
    if (suggestions_.empty()) {
        return;
    }
    const float available = std::max(160.0f, bounds_.right - bounds_.left - 16.0f);
    float width = std::max(280.0f, pill_rect_.right - pill_rect_.left);
    width = std::min(width, available);
    float left = pill_rect_.left;
    if (left + width > bounds_.right - 8.0f) {
        left = std::max(bounds_.left + 8.0f, bounds_.right - 8.0f - width);
    }
    const float height =
        kSuggestionPadding * 2.0f + kSuggestionRowHeight * static_cast<float>(suggestions_.size());
    suggestions_rect_ =
        D2D1::RectF(left, pill_rect_.bottom + 6.0f, left + width,
                    pill_rect_.bottom + 6.0f + height);
    for (std::size_t index = 0; index < suggestions_.size(); ++index) {
        const float top = suggestions_rect_.top + kSuggestionPadding +
                          kSuggestionRowHeight * static_cast<float>(index);
        suggestion_rects_.push_back(D2D1::RectF(
            suggestions_rect_.left + 6.0f, top, suggestions_rect_.right - 6.0f,
            top + kSuggestionRowHeight));
    }
}

std::vector<Toolbar::AccessibilitySuggestion> Toolbar::accessibility_suggestions() const {
    std::vector<AccessibilitySuggestion> result;
    if (!showing_path_suggestions()) {
        return result;
    }
    for (std::size_t index = 0; index < suggestions_.size(); ++index) {
        AccessibilitySuggestion entry;
        entry.name = suggestions_[index].name;
        entry.path = suggestions_[index].path;
        if (index < suggestion_rects_.size()) {
            entry.rect = suggestion_rects_[index];
        }
        entry.selected = suggestion_selected_ == static_cast<int>(index);
        result.push_back(std::move(entry));
    }
    return result;
}

bool Toolbar::ActivatePathSuggestion(std::size_t index) {
    if (!showing_path_suggestions() || index >= suggestions_.size()) {
        return false;
    }
    AcceptSuggestion(index);
    return true;
}

bool Toolbar::SelectPathSuggestion(std::size_t index) {
    if (!showing_path_suggestions() || index >= suggestions_.size()) {
        return false;
    }
    suggestion_selected_ = static_cast<int>(index);
    suggestion_hovered_ = -1;
    return true;
}

int Toolbar::SuggestionAt(float x, float y) const {
    if (!showing_path_suggestions()) {
        return -1;
    }
    for (std::size_t index = 0; index < suggestion_rects_.size(); ++index) {
        if (contains(suggestion_rects_[index], x, y)) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

void Toolbar::MoveSuggestionSelection(int direction) {
    if (suggestions_.empty()) {
        return;
    }
    int next = suggestion_selected_ + direction;
    next = std::clamp(next, -1, static_cast<int>(suggestions_.size()) - 1);
    suggestion_selected_ = next;
    suggestion_hovered_ = -1;
}

void Toolbar::AcceptSuggestion(std::size_t index) {
    if (index >= suggestions_.size()) {
        return;
    }
    edit_buffer_ = suggestions_[index].path;
    caret_ = edit_buffer_.size();
    anchor_ = caret_;
    CommitEditing();
}

void Toolbar::CompleteSuggestion(std::size_t index) {
    if (index >= suggestions_.size()) {
        return;
    }
    edit_buffer_ = suggestions_[index].path;
    if (!edit_buffer_.empty() && edit_buffer_.back() != L'\\') {
        edit_buffer_.push_back(L'\\');
    }
    caret_ = edit_buffer_.size();
    anchor_ = caret_;
    ClearPathSuggestions();
    if (callbacks_.path_edited) {
        callbacks_.path_edited(edit_buffer_);
    }
}

bool Toolbar::OnSuggestionMouseMove(float x, float y) {
    if (!showing_path_suggestions()) {
        return false;
    }
    const int hit = SuggestionAt(x, y);
    if (hit == suggestion_hovered_) {
        return false;
    }
    suggestion_hovered_ = hit;
    return true;
}

bool Toolbar::OnSuggestionMouseDown(float x, float y) {
    if (!showing_path_suggestions()) {
        return false;
    }
    const int hit = SuggestionAt(x, y);
    if (hit < 0) {
        return false;
    }
    suggestion_pressed_ = hit;
    suggestion_hovered_ = hit;
    return true;
}

bool Toolbar::OnSuggestionMouseUp(float x, float y) {
    if (suggestion_pressed_ < 0) {
        return false;
    }
    const int pressed = suggestion_pressed_;
    suggestion_pressed_ = -1;
    if (showing_path_suggestions() && SuggestionAt(x, y) == pressed &&
        pressed < static_cast<int>(suggestions_.size())) {
        AcceptSuggestion(static_cast<std::size_t>(pressed));
    }
    return true;
}

void Toolbar::PaintPathSuggestions(Renderer& renderer, const Theme& theme) {
    if (!showing_path_suggestions()) {
        return;
    }
    ID2D1HwndRenderTarget* target = renderer.target();
    if (target == nullptr) {
        return;
    }

    for (int layer = 4; layer >= 1; --layer) {
        const float spread = static_cast<float>(layer) * 1.6f + 2.0f;
        D2D1_COLOR_F shadow = theme.shadow;
        shadow.a *= 0.05f + 0.012f * static_cast<float>(4 - layer);
        if (ID2D1SolidColorBrush* brush = renderer.brush(shadow)) {
            target->FillRoundedRectangle(
                D2D1::RoundedRect(
                    D2D1::RectF(suggestions_rect_.left - spread, suggestions_rect_.top - spread,
                                suggestions_rect_.right + spread,
                                suggestions_rect_.bottom + spread),
                    10.0f + spread * 0.35f, 10.0f + spread * 0.35f),
                brush);
        }
    }
    if (ID2D1SolidColorBrush* fill = renderer.brush(theme.raised)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(suggestions_rect_, 9.0f, 9.0f), fill);
    }
    if (ID2D1SolidColorBrush* border = renderer.brush(theme.border_strong)) {
        target->DrawRoundedRectangle(D2D1::RoundedRect(suggestions_rect_, 9.0f, 9.0f), border,
                                     1.0f);
    }

    renderer.push_clip(suggestions_rect_);
    for (std::size_t index = 0; index < suggestions_.size(); ++index) {
        const D2D1_RECT_F rect = suggestion_rects_[index];
        const bool selected = suggestion_selected_ == static_cast<int>(index);
        const bool hovered = suggestion_hovered_ == static_cast<int>(index);
        if (selected || hovered) {
            if (ID2D1SolidColorBrush* brush =
                    renderer.brush(selected ? theme.accent_soft : theme.hover)) {
                target->FillRoundedRectangle(D2D1::RoundedRect(rect, 6.0f, 6.0f), brush);
            }
        }
        draw_icon(renderer, Icon::Folder,
                  D2D1::RectF(rect.left + 8.0f, rect.top + 7.0f, rect.left + 24.0f,
                              rect.top + 23.0f),
                  selected ? theme.accent : theme.text_muted, 1.3f);
        renderer.draw_text(
            suggestions_[index].name,
            D2D1::RectF(rect.left + 32.0f, rect.top, rect.right - 8.0f, rect.bottom),
            kPathFontSize, kPathFontWeight, theme.text);
    }
    renderer.pop_clip();
}

std::vector<Toolbar::AccessibilityButton> Toolbar::accessibility_buttons() const {
    std::vector<AccessibilityButton> buttons;
    buttons.push_back({ L"back", core::tr(L"Back"), back_rect_, state_.can_back });
    buttons.push_back({ L"forward", core::tr(L"Forward"), forward_rect_, state_.can_forward });
    buttons.push_back({ L"up", core::tr(L"Up"), up_rect_, state_.can_up });
    buttons.push_back({ L"refresh", core::tr(L"Refresh"), refresh_rect_, !state_.loading });
    buttons.push_back({ L"split",
                        state_.split ? core::tr(L"Close split view")
                                     : core::tr(L"Split view"),
                        split_rect_, true });
    buttons.push_back({ L"settings", core::tr(L"Settings"), gear_rect_, true });
    return buttons;
}

void Toolbar::BeginEditing(bool select_all) {
    if (filtering_) {
        CommitFilterEditing();
    }
    if (!editing_) {
        editing_ = true;
        edit_buffer_ = state_.path;
        edit_scroll_ = 0.0f;
        hovered_ = {};
        pressed_ = {};
        NotifyEditingChanged(true);
    }
    // Calling edit again while the editor is open must still select everything,
    // otherwise typed text is appended to the previous path.
    caret_ = edit_buffer_.size();
    anchor_ = select_all ? 0 : caret_;
    caret_visible_ = true;
}

void Toolbar::CommitEditing() {
    std::wstring normalized = core::normalize_path(edit_buffer_, state_.path);
    if (normalized.empty()) {
        MessageBeep(MB_ICONWARNING);
        return;
    }
    ClearPathSuggestions();
    editing_ = false;
    edit_buffer_.clear();
    caret_ = 0;
    anchor_ = 0;
    edit_scroll_ = 0.0f;
    NotifyEditingChanged(false);
    if (callbacks_.navigate) {
        callbacks_.navigate(normalized);
    }
}

void Toolbar::NotifyEditingChanged(bool editing) {
    if (callbacks_.editing_changed) {
        callbacks_.editing_changed(editing);
    }
}

void Toolbar::SetCaretFromX(float x) {
    if (!editing_ || renderer_ == nullptr) {
        return;
    }
    const float local = x - text_rect_.left + edit_scroll_;
    std::size_t best = 0;
    float best_distance = std::abs(local);
    for (std::size_t index = 0; index <= edit_buffer_.size(); ++index) {
        const float width = MeasurePrefix(*renderer_, index);
        const float distance = std::abs(width - local);
        if (distance < best_distance) {
            best = index;
            best_distance = distance;
        }
    }
    caret_ = best;
    anchor_ = caret_;
    caret_visible_ = true;
}

void Toolbar::DeleteSelection() {
    if (caret_ == anchor_) {
        return;
    }
    const std::size_t start = std::min(caret_, anchor_);
    const std::size_t end = std::max(caret_, anchor_);
    edit_buffer_.erase(start, end - start);
    caret_ = start;
    anchor_ = start;
    if (editing_ && !filtering_ && callbacks_.path_edited) {
        callbacks_.path_edited(edit_buffer_);
    }
}

void Toolbar::InsertText(std::wstring_view text) {
    std::wstring sanitized;
    sanitized.reserve(text.size());
    for (wchar_t character : text) {
        sanitized.push_back(character == L'\r' || character == L'\n' || character == L'\t'
                                ? L' '
                                : character);
    }
    if (sanitized.empty()) {
        return;
    }
    DeleteSelection();
    edit_buffer_.insert(caret_, sanitized);
    caret_ += sanitized.size();
    anchor_ = caret_;
    if (editing_ && !filtering_ && callbacks_.path_edited) {
        callbacks_.path_edited(edit_buffer_);
    }
}

void Toolbar::EnsureCaretVisible(Renderer& renderer) {
    if (!editing_) {
        return;
    }
    const float available = rect_width(text_rect_);
    const float caret_x = MeasurePrefix(renderer, caret_);
    const float total_width = MeasurePrefix(renderer, edit_buffer_.size());
    if (caret_x - edit_scroll_ > available - 2.0f) {
        edit_scroll_ = caret_x - available + 2.0f;
    } else if (caret_x < edit_scroll_) {
        edit_scroll_ = caret_x;
    }
    edit_scroll_ = std::clamp(edit_scroll_, 0.0f, std::max(0.0f, total_width - available + 2.0f));
}

std::wstring Toolbar::SelectedText() const {
    const std::size_t start = std::min(caret_, anchor_);
    const std::size_t end = std::max(caret_, anchor_);
    if (start >= edit_buffer_.size()) {
        return {};
    }
    return edit_buffer_.substr(start, end - start);
}

float Toolbar::MeasurePrefix(const Renderer& renderer, std::size_t length) const {
    length = std::min(length, edit_buffer_.size());
    if (length == 0) {
        return 0.0f;
    }
    return renderer.measure_text(std::wstring_view(edit_buffer_).substr(0, length), kPathFontSize,
                                 kPathFontWeight);
}

Toolbar::Target Toolbar::HitTest(float x, float y) const {
    if (!contains(bounds_, x, y)) {
        return {};
    }
    if (contains(back_rect_, x, y)) {
        return { TargetType::Back, -1 };
    }
    if (contains(forward_rect_, x, y)) {
        return { TargetType::Forward, -1 };
    }
    if (contains(up_rect_, x, y)) {
        return { TargetType::Up, -1 };
    }
    if (contains(refresh_rect_, x, y)) {
        return { TargetType::Refresh, -1 };
    }
    if (contains(split_rect_, x, y)) {
        return { TargetType::SplitView, -1 };
    }
    if (contains(gear_rect_, x, y)) {
        return { TargetType::Gear, -1 };
    }
    if (FilterDisplay()) {
        if (contains(pencil_rect_, x, y)) {
            return { TargetType::ClearFilter, -1 };
        }
        if (contains(pill_rect_, x, y)) {
            return { TargetType::Pill, -1 };
        }
        return {};
    }
    if (editing_) {
        if (contains(pill_rect_, x, y)) {
            return { TargetType::Pill, -1 };
        }
        return {};
    }
    for (std::size_t index = 0; index < crumbs_.size(); ++index) {
        if (contains(crumbs_[index].rect, x, y)) {
            return { TargetType::Crumb, static_cast<int>(index) };
        }
    }
    if (contains(pencil_rect_, x, y)) {
        return { TargetType::Pencil, -1 };
    }
    if (contains(pill_rect_, x, y)) {
        return { TargetType::Pill, -1 };
    }
    return {};
}

bool Toolbar::IsEnabled(Target target) const {
    switch (target.type) {
    case TargetType::Back:
        return state_.can_back;
    case TargetType::Forward:
        return state_.can_forward;
    case TargetType::Up:
        return state_.can_up;
    case TargetType::Refresh:
    case TargetType::Crumb:
    case TargetType::Pill:
    case TargetType::Pencil:
    case TargetType::ClearFilter:
    case TargetType::SplitView:
    case TargetType::Gear:
        return true;
    case TargetType::None:
        return false;
    }
    return false;
}

} // namespace uf::ui
