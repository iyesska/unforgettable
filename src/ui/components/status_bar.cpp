#include "ui/components/status_bar.h"

#include "core/filesystem/format_utils.h"
#include "core/text/localization.h"

namespace uf::ui {
namespace {

std::wstring build_left_text(const StatusInfo& info) {
    if (!info.message.empty()) {
        return info.message;
    }

    std::wstring text = core::format_item_count(info.item_count);
    if (info.selected_count > 0) {
        text += L"  \u00B7  " +
                core::count_message(info.selected_count, L"1 item selected",
                                    L"{} items selected");
        if (info.selected_bytes > 0) {
            text += L"  \u00B7  " +
                    (info.selection_includes_folders
                         ? core::tr(L"Files only: {}",
                                    { core::format_file_size(info.selected_bytes) })
                         : core::format_file_size(info.selected_bytes));
        }
    } else if (info.item_count > 0) {
        text += L"  \u00B7  " +
                core::count_message(info.folder_count, L"1 folder", L"{} folders") + L", " +
                core::count_message(info.file_count, L"1 file", L"{} files");
    }
    return text;
}

std::wstring build_right_text(const StatusInfo& info) {
    std::wstring text;
    if (info.has_free_space) {
        text += core::tr(L"{} free", { core::format_file_size(info.free_bytes) });
    }
    if (info.working_set_bytes > 0) {
        if (!text.empty()) {
            text += L"  \u00B7  ";
        }
        text += core::format_file_size(info.working_set_bytes) + L" RAM";
        text += L"  \u00B7  " + core::format_percent(info.cpu_percent) + L" CPU";
    }
    return text;
}

} // namespace

void StatusBar::Layout(D2D1_RECT_F bounds) {
    bounds_ = bounds;
}

void StatusBar::Paint(Renderer& renderer, const Theme& theme, const StatusInfo& info) {
    ID2D1HwndRenderTarget* target = renderer.target();
    if (target == nullptr) {
        return;
    }

    ID2D1SolidColorBrush* background = renderer.brush(theme.chrome);
    ID2D1SolidColorBrush* border = renderer.brush(theme.border);
    if (background != nullptr) {
        target->FillRectangle(bounds_, background);
    }
    if (border != nullptr) {
        target->DrawLine(D2D1::Point2F(bounds_.left, bounds_.top + 0.5f),
                         D2D1::Point2F(bounds_.right, bounds_.top + 0.5f), border, 1.0f);
    }

    const std::wstring right_text = build_right_text(info);
    const float right_width =
        right_text.empty() ? 0.0f
                           : renderer.measure_text(right_text, 10.5f, DWRITE_FONT_WEIGHT_MEDIUM);
    const float right_left =
        std::max(bounds_.left + 120.0f, bounds_.right - 20.0f - right_width - 2.0f);
    if (!right_text.empty()) {
        renderer.draw_text(right_text,
                           D2D1::RectF(right_left, bounds_.top, bounds_.right - 12.0f,
                                       bounds_.bottom),
                           10.5f, DWRITE_FONT_WEIGHT_MEDIUM, theme.text_muted,
                           DWRITE_TEXT_ALIGNMENT_TRAILING);
    }

    const D2D1_RECT_F left_rect =
        D2D1::RectF(bounds_.left + 16.0f, bounds_.top, right_left - 20.0f, bounds_.bottom);
    renderer.push_clip(left_rect);
    renderer.draw_text(info.loading ? core::tr(L"Reading folder…") : build_left_text(info),
                       left_rect, 10.5f, DWRITE_FONT_WEIGHT_MEDIUM,
                       info.loading ? theme.accent : theme.text_muted);
    renderer.pop_clip();
}

D2D1_RECT_F StatusBar::bounds() const noexcept {
    return bounds_;
}

std::wstring StatusBar::Describe(const StatusInfo& info) {
    std::wstring text =
        info.loading ? core::tr(L"Reading folder.") : build_left_text(info);
    const std::wstring right = build_right_text(info);
    if (!right.empty()) {
        if (!text.empty()) {
            text += L"  \u00B7  ";
        }
        text += right;
    }
    return text;
}

} // namespace uf::ui
