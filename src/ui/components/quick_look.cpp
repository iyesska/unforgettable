#include "ui/components/quick_look.h"

#include "core/filesystem/format_utils.h"
#include "core/filesystem/search.h"
#include "core/text/localization.h"
#include "ui/rendering/icons.h"
#include "ui/ui_geometry.h"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>

namespace uf::ui {
namespace {

std::wstring ellipsize(Renderer& renderer, std::wstring text, float size,
                       DWRITE_FONT_WEIGHT weight, float max_width) {
    if (max_width <= 0.0f) {
        return {};
    }
    if (renderer.measure_text(text, size, weight) <= max_width) {
        return text;
    }
    constexpr std::wstring_view kEllipsis = L"\u2026";
    while (!text.empty() &&
           renderer.measure_text(text + std::wstring(kEllipsis), size, weight) > max_width) {
        text.pop_back();
    }
    text += kEllipsis;
    return text;
}

} // namespace

void QuickLook::ShowEntry(const core::FileEntry& entry, std::wstring full_path,
                          std::wstring search_query) {
    visible_ = true;
    loading_ = true;
    is_directory_ = entry.is_directory;
    selection_summary_ = false;
    selection_includes_folders_ = false;
    close_hovered_ = false;
    open_hovered_ = false;
    open_pressed_ = false;
    title_ = entry.name;
    subtitle_ = entry.is_directory ? core::tr(L"Folder") : entry.type_label();
    if (!entry.is_directory) {
        subtitle_ += L"  \u00B7  " + core::format_file_size(entry.size);
    }
    subtitle_ += L"  \u00B7  " + core::format_filetime(entry.last_write_ticks);
    path_ = std::move(full_path);
    search_query_ = std::move(search_query);
    match_offset_ = std::wstring::npos;
    reveal_match_ = false;
    match_announced_ = false;
    ResetImageZoom();
    detail_.clear();
    text_.clear();
    kind_ = services::PreviewKind::None;
    text_scroll_ = 0.0f;
    max_text_scroll_ = 0.0f;
    text_dragging_ = false;
    image_width_ = 0;
    image_height_ = 0;
    width_ = 0;
    height_ = 0;
    stride_ = 0;
    pixels_.clear();
    bitmap_.Reset();
    bitmap_failed_ = false;
    summary_bytes_ = 0;
}

void QuickLook::ShowSelection(std::size_t count, std::uint64_t bytes,
                              bool includes_folders) {
    visible_ = true;
    loading_ = false;
    is_directory_ = false;
    selection_summary_ = true;
    selection_includes_folders_ = includes_folders;
    close_hovered_ = false;
    open_hovered_ = false;
    open_pressed_ = false;
    title_ = core::count_message(count, L"1 item selected", L"{} items selected");
    subtitle_ = core::tr(L"Selection summary");
    path_.clear();
    search_query_.clear();
    match_offset_ = std::wstring::npos;
    reveal_match_ = false;
    match_announced_ = false;
    ResetImageZoom();
    detail_.clear();
    if (includes_folders) {
        // selected_bytes only sums files, so never present it as the total.
        if (bytes > 0) {
            detail_ = core::tr(L"Files only: {}",
                               { core::format_file_size(bytes) }) +
                      L"\n";
        }
        detail_ += core::tr(L"Folder contents aren't included.");
    } else {
        detail_ = core::tr(L"Total size: {}", { core::format_file_size(bytes) });
    }
    text_.clear();
    kind_ = services::PreviewKind::None;
    text_scroll_ = 0.0f;
    max_text_scroll_ = 0.0f;
    text_dragging_ = false;
    image_width_ = 0;
    image_height_ = 0;
    width_ = 0;
    height_ = 0;
    stride_ = 0;
    pixels_.clear();
    bitmap_.Reset();
    bitmap_failed_ = false;
    summary_bytes_ = bytes;
}

void QuickLook::SetPreview(services::PreviewResult result) {
    if (!visible_ || result.path != path_) {
        return;
    }
    loading_ = false;
    kind_ = result.kind;
    detail_ = result.detail;
    text_ = std::move(result.text);
    text_scroll_ = 0.0f;
    max_text_scroll_ = 0.0f;
    match_offset_ = std::wstring::npos;
    reveal_match_ = false;
    if (kind_ == services::PreviewKind::Text && !text_.empty() && !search_query_.empty()) {
        const core::ContentMatch match = core::FindContentMatch(text_, search_query_);
        if (match.line > 0) {
            match_offset_ = match.offset;
            reveal_match_ = true;
            if (!match_announced_) {
                match_announced_ = true;
                if (!subtitle_.empty()) {
                    subtitle_ += L"  \u00B7  ";
                }
                subtitle_ += core::tr(L"Match on line {}", { std::to_wstring(match.line) });
            }
        }
    }
    image_width_ = result.image_width;
    image_height_ = result.image_height;
    width_ = result.width;
    height_ = result.height;
    stride_ = result.stride;
    pixels_ = std::move(result.pixels);
    bitmap_.Reset();
    bitmap_failed_ = false;
    if (kind_ == services::PreviewKind::Image && image_width_ > 0 && image_height_ > 0) {
        subtitle_ += L"  \u00B7  " + std::to_wstring(image_width_) + L" \u00D7 " +
                     std::to_wstring(image_height_);
    }
}

void QuickLook::Hide() {
    visible_ = false;
    loading_ = false;
    selection_summary_ = false;
    close_hovered_ = false;
    open_hovered_ = false;
    open_pressed_ = false;
    title_.clear();
    subtitle_.clear();
    path_.clear();
    detail_.clear();
    text_.clear();
    search_query_.clear();
    match_offset_ = std::wstring::npos;
    reveal_match_ = false;
    match_announced_ = false;
    ResetImageZoom();
    pixels_.clear();
    bitmap_.Reset();
    bitmap_failed_ = false;
    text_scroll_ = 0.0f;
    max_text_scroll_ = 0.0f;
    text_dragging_ = false;
    kind_ = services::PreviewKind::None;
}

bool QuickLook::visible() const noexcept {
    return visible_;
}

const std::wstring& QuickLook::path() const noexcept {
    return path_;
}

const std::wstring& QuickLook::search_query() const noexcept {
    return search_query_;
}

const std::wstring& QuickLook::title() const noexcept {
    return title_;
}

const std::wstring& QuickLook::subtitle() const noexcept {
    return subtitle_;
}

const std::wstring& QuickLook::detail() const noexcept {
    return detail_;
}

const std::wstring& QuickLook::text() const noexcept {
    return text_;
}

D2D1_RECT_F QuickLook::bounds() const noexcept {
    return panel_;
}

D2D1_RECT_F QuickLook::close_rect() const noexcept {
    return close_rect_;
}

D2D1_RECT_F QuickLook::open_rect() const noexcept {
    return open_rect_;
}

bool QuickLook::can_open() const noexcept {
    return visible_ && !selection_summary_ && !path_.empty();
}

void QuickLook::SetOpenCallback(std::function<void()> callback) {
    open_callback_ = std::move(callback);
}

void QuickLook::Layout(D2D1_RECT_F content) {
    content_ = content;
    const float available_width = std::max(240.0f, rect_width(content_) - 48.0f);
    const float available_height = std::max(160.0f, rect_height(content_) - 40.0f);
    const float width = std::min(800.0f, available_width);
    const float height = std::min(540.0f, available_height);
    const float left = content_.left + (rect_width(content_) - width) * 0.5f;
    const float top = content_.top + (rect_height(content_) - height) * 0.5f;
    panel_ = D2D1::RectF(left, top, left + width, top + height);
    close_rect_ = D2D1::RectF(panel_.right - 44.0f, panel_.top + 14.0f,
                              panel_.right - 16.0f, panel_.top + 42.0f);
    open_rect_ = D2D1::RectF(close_rect_.left - 68.0f, close_rect_.top,
                             close_rect_.left - 10.0f, close_rect_.bottom);
    body_ = D2D1::RectF(panel_.left + 24.0f, panel_.top + 88.0f, panel_.right - 24.0f,
                        panel_.bottom - 56.0f);
}

void QuickLook::Paint(Renderer& renderer, const Theme& theme) {
    if (!visible_ || content_.right <= content_.left || panel_.right <= panel_.left) {
        return;
    }
    ID2D1HwndRenderTarget* target = renderer.target();
    if (target == nullptr) {
        return;
    }

    if (ID2D1SolidColorBrush* dim =
            renderer.brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, theme.dark ? 0.55f : 0.30f))) {
        target->FillRectangle(content_, dim);
    }

    for (int layer = 8; layer >= 1; --layer) {
        const float spread = static_cast<float>(layer) * 2.4f + 3.0f;
        const float alpha = theme.shadow.a * (0.035f + 0.010f * static_cast<float>(8 - layer));
        D2D1_COLOR_F shadow_color = theme.shadow;
        shadow_color.a = alpha;
        if (ID2D1SolidColorBrush* shadow = renderer.brush(shadow_color)) {
            const D2D1_ROUNDED_RECT ring =
                D2D1::RoundedRect(D2D1::RectF(panel_.left - spread, panel_.top - spread,
                                              panel_.right + spread, panel_.bottom + spread),
                                  16.0f + spread * 0.4f, 16.0f + spread * 0.4f);
            target->FillRoundedRectangle(ring, shadow);
        }
    }

    if (ID2D1SolidColorBrush* fill = renderer.brush(theme.raised)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(panel_, 16.0f, 16.0f), fill);
    }
    if (ID2D1SolidColorBrush* border = renderer.brush(theme.border_strong)) {
        target->DrawRoundedRectangle(D2D1::RoundedRect(panel_, 16.0f, 16.0f), border, 1.0f);
    }

    PaintHeader(renderer, theme);
    PaintBody(renderer, theme);
    PaintFooter(renderer, theme);
}

void QuickLook::PaintHeader(Renderer& renderer, const Theme& theme) {
    ID2D1HwndRenderTarget* target = renderer.target();
    if (target == nullptr) {
        return;
    }

    const D2D1_RECT_F tile =
        D2D1::RectF(panel_.left + 24.0f, panel_.top + 20.0f, panel_.left + 58.0f,
                    panel_.top + 54.0f);
    if (ID2D1SolidColorBrush* soft = renderer.brush(theme.accent_soft)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(tile, 9.0f, 9.0f), soft);
    }
    const bool container =
        is_directory_ || kind_ == services::PreviewKind::Archive;
    const Icon icon = selection_summary_ ? Icon::Info
                                         : (container ? Icon::Folder : Icon::File);
    draw_icon(renderer, icon, D2D1::RectF(tile.left + 10.0f, tile.top + 10.0f,
                                          tile.right - 10.0f, tile.bottom - 10.0f),
              theme.accent, 1.35f);

    const float title_left = tile.right + 14.0f;
    const float title_right = (can_open() ? open_rect_.left : close_rect_.left) - 12.0f;
    renderer.draw_text(ellipsize(renderer, title_, 15.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                 title_right - title_left),
                       D2D1::RectF(title_left, panel_.top + 17.0f, title_right,
                                   panel_.top + 39.0f),
                       15.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.text,
                       DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    renderer.draw_text(ellipsize(renderer, subtitle_, 11.5f, DWRITE_FONT_WEIGHT_NORMAL,
                                 title_right - title_left),
                       D2D1::RectF(title_left, panel_.top + 40.0f, title_right,
                                   panel_.top + 60.0f),
                       11.5f, DWRITE_FONT_WEIGHT_NORMAL, theme.text_muted,
                       DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    if (can_open()) {
        if (open_hovered_ || open_pressed_) {
            if (ID2D1SolidColorBrush* hover = renderer.brush(theme.hover)) {
                target->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(open_rect_.left + 1.0f,
                                                  open_rect_.top + 1.0f,
                                                  open_rect_.right - 1.0f,
                                                  open_rect_.bottom - 1.0f),
                                      7.0f, 7.0f),
                    hover);
            }
        }
        renderer.draw_text(core::tr(L"Open"), open_rect_, 11.5f,
                           DWRITE_FONT_WEIGHT_MEDIUM,
                           open_hovered_ || open_pressed_ ? theme.text : theme.accent,
                           DWRITE_TEXT_ALIGNMENT_CENTER,
                           DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    if (close_hovered_) {
        if (ID2D1SolidColorBrush* hover = renderer.brush(theme.hover)) {
            target->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(close_rect_.left + 1.0f, close_rect_.top + 1.0f,
                                              close_rect_.right - 1.0f, close_rect_.bottom - 1.0f),
                                  7.0f, 7.0f),
                hover);
        }
    }
    draw_icon(renderer, Icon::Close,
              D2D1::RectF(close_rect_.left + 8.0f, close_rect_.top + 8.0f,
                          close_rect_.right - 8.0f, close_rect_.bottom - 8.0f),
              close_hovered_ ? theme.text : theme.text_muted, 1.2f);

    if (ID2D1SolidColorBrush* border = renderer.brush(theme.border)) {
        target->DrawLine(D2D1::Point2F(panel_.left + 24.0f, panel_.top + 76.0f),
                         D2D1::Point2F(panel_.right - 24.0f, panel_.top + 76.0f), border, 1.0f);
    }
}

void QuickLook::PaintBody(Renderer& renderer, const Theme& theme) {
    ID2D1HwndRenderTarget* target = renderer.target();
    if (target == nullptr || body_.right <= body_.left || body_.bottom <= body_.top) {
        return;
    }

    if (selection_summary_) {
        if (selection_includes_folders_) {
            const float center_x = (body_.left + body_.right) * 0.5f;
            const float center_y = (body_.top + body_.bottom) * 0.5f;
            draw_icon(renderer, Icon::Folder,
                      D2D1::RectF(center_x - 28.0f, center_y - 66.0f, center_x + 28.0f,
                                  center_y - 10.0f),
                      theme.text_muted, 1.1f);
            renderer.draw_text(detail_,
                               D2D1::RectF(body_.left + 24.0f, center_y + 2.0f,
                                           body_.right - 24.0f, center_y + 70.0f),
                               11.5f, DWRITE_FONT_WEIGHT_NORMAL, theme.text_muted,
                               DWRITE_TEXT_ALIGNMENT_CENTER,
                               DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
            return;
        }
        const std::wstring hero = core::format_file_size(summary_bytes_);
        const float center_y = (body_.top + body_.bottom) * 0.5f;
        renderer.draw_text(hero, D2D1::RectF(body_.left, center_y - 34.0f, body_.right,
                                             center_y + 10.0f),
                           32.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.text,
                           DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        renderer.draw_text(core::tr(L"total size"), D2D1::RectF(body_.left, center_y + 14.0f,
                                                      body_.right, center_y + 38.0f),
                           11.5f, DWRITE_FONT_WEIGHT_NORMAL, theme.text_muted,
                           DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        return;
    }

    if (loading_) {
        const float center_x = (body_.left + body_.right) * 0.5f;
        const float center_y = (body_.top + body_.bottom) * 0.5f;
        draw_icon(renderer, is_directory_ ? Icon::Folder : Icon::File,
                  D2D1::RectF(center_x - 24.0f, center_y - 52.0f, center_x + 24.0f,
                              center_y - 4.0f),
                  theme.text_muted, 1.2f);
        renderer.draw_text(core::tr(L"Loading preview…"),
                           D2D1::RectF(body_.left, center_y + 12.0f, body_.right,
                                       center_y + 36.0f),
                           11.5f, DWRITE_FONT_WEIGHT_NORMAL, theme.text_muted,
                           DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        return;
    }

    if (kind_ == services::PreviewKind::Text && !text_.empty()) {
        const D2D1_RECT_F card =
            D2D1::RectF(body_.left, body_.top, body_.right, body_.bottom);
        if (ID2D1SolidColorBrush* fill = renderer.brush(theme.content)) {
            target->FillRoundedRectangle(D2D1::RoundedRect(card, 10.0f, 10.0f), fill);
        }
        if (ID2D1SolidColorBrush* border = renderer.brush(theme.border)) {
            target->DrawRoundedRectangle(D2D1::RoundedRect(card, 10.0f, 10.0f), border, 1.0f);
        }
        const D2D1_RECT_F inset =
            D2D1::RectF(card.left + 18.0f, card.top + 16.0f, card.right - 18.0f,
                        card.bottom - 14.0f);
        const float view_height = rect_height(inset);
        const float content_height = renderer.measure_wrapped_text_height(
            text_, rect_width(inset), 11.5f, DWRITE_FONT_WEIGHT_NORMAL);
        max_text_scroll_ = std::max(0.0f, content_height - view_height);

        std::size_t match_line_start = std::wstring::npos;
        float match_prefix_height = 0.0f;
        if (match_offset_ != std::wstring::npos && match_offset_ < text_.size()) {
            if (match_offset_ == 0) {
                match_line_start = 0;
            } else {
                match_line_start = text_.rfind(L'\n', match_offset_ - 1);
                match_line_start =
                    match_line_start == std::wstring::npos ? 0 : match_line_start + 1;
            }
            if (match_line_start != 0) {
                std::wstring_view prefix =
                    std::wstring_view(text_).substr(0, match_line_start);
                while (!prefix.empty() &&
                       (prefix.back() == L'\n' || prefix.back() == L'\r')) {
                    prefix.remove_suffix(1);
                }
                match_prefix_height = renderer.measure_wrapped_text_height(
                    prefix, rect_width(inset), 11.5f, DWRITE_FONT_WEIGHT_NORMAL);
            }
        }
        if (reveal_match_ && match_line_start != std::wstring::npos) {
            text_scroll_ = std::clamp(match_prefix_height - view_height * 0.12f, 0.0f,
                                      max_text_scroll_);
            reveal_match_ = false;
        }
        text_scroll_ = std::clamp(text_scroll_, 0.0f, max_text_scroll_);

        renderer.push_clip(inset);
        if (match_line_start != std::wstring::npos) {
            const std::size_t match_line_end = text_.find(L'\n', match_offset_);
            std::wstring_view match_line = std::wstring_view(text_).substr(
                match_line_start,
                (match_line_end == std::wstring::npos ? text_.size() : match_line_end) -
                    match_line_start);
            while (!match_line.empty() && match_line.back() == L'\r') {
                match_line.remove_suffix(1);
            }
            const float line_height = std::max(
                14.0f, renderer.measure_wrapped_text_height(
                           match_line, rect_width(inset), 11.5f, DWRITE_FONT_WEIGHT_NORMAL));
            const float top = inset.top - text_scroll_ + match_prefix_height;
            const float bottom = top + line_height;
            if (bottom > inset.top && top < inset.bottom) {
                if (ID2D1SolidColorBrush* highlight = renderer.brush(theme.accent_soft)) {
                    target->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(inset.left, top, inset.right, bottom),
                                          3.0f, 3.0f),
                        highlight);
                }
            }
        }
        const float draw_height = std::max(content_height, view_height);
        renderer.draw_text(
            text_,
            D2D1::RectF(inset.left, inset.top - text_scroll_, inset.right,
                        inset.top - text_scroll_ + draw_height),
            11.5f, DWRITE_FONT_WEIGHT_NORMAL, theme.text, DWRITE_TEXT_ALIGNMENT_LEADING,
            DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
        renderer.pop_clip();
        D2D1_RECT_F scroll_track{};
        D2D1_RECT_F scroll_thumb{};
        if (TextScrollbarRects(scroll_track, scroll_thumb)) {
            if (ID2D1SolidColorBrush* thumb = renderer.brush(theme.text_muted)) {
                target->FillRoundedRectangle(
                    D2D1::RoundedRect(scroll_thumb, 2.0f, 2.0f), thumb);
            }
        }
        return;
    }

    if ((kind_ == services::PreviewKind::Image ||
         kind_ == services::PreviewKind::Thumbnail) &&
        !pixels_.empty() && width_ > 0 && height_ > 0) {
        ID2D1Bitmap* bitmap = EnsureBitmap(renderer);
        if (bitmap == nullptr) {
            bitmap_failed_ = true;
        } else {
            const bool thumbnail = kind_ == services::PreviewKind::Thumbnail;
            D2D1_RECT_F destination{};
            if (thumbnail) {
                const float max_width = rect_width(body_) - 16.0f;
                const float max_height = rect_height(body_) - 16.0f;
                float scale = std::min(max_width / static_cast<float>(width_),
                                       max_height / static_cast<float>(height_));
                scale = std::min(scale, 210.0f / static_cast<float>(std::max(width_, height_)));
                const D2D1_RECT_F tile = D2D1::RectF(
                    (body_.left + body_.right) * 0.5f - 118.0f,
                    (body_.top + body_.bottom) * 0.5f - 118.0f,
                    (body_.left + body_.right) * 0.5f + 118.0f,
                    (body_.top + body_.bottom) * 0.5f + 118.0f);
                if (ID2D1SolidColorBrush* fill = renderer.brush(theme.content)) {
                    target->FillRoundedRectangle(D2D1::RoundedRect(tile, 18.0f, 18.0f), fill);
                }
                if (ID2D1SolidColorBrush* border = renderer.brush(theme.border)) {
                    target->DrawRoundedRectangle(D2D1::RoundedRect(tile, 18.0f, 18.0f),
                                                 border, 1.0f);
                }
                const float draw_width = static_cast<float>(width_) * scale;
                const float draw_height = static_cast<float>(height_) * scale;
                const float left = (body_.left + body_.right) * 0.5f - draw_width * 0.5f;
                const float top = (body_.top + body_.bottom) * 0.5f - draw_height * 0.5f;
                destination = D2D1::RectF(left, top, left + draw_width, top + draw_height);
            } else {
                destination = ImageRect();
            }
            renderer.push_clip(body_);
            target->DrawBitmap(bitmap, destination, 1.0f,
                               D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            if (!thumbnail) {
                if (ID2D1SolidColorBrush* border = renderer.brush(theme.border)) {
                    target->DrawRectangle(destination, border, 1.0f);
                }
            }
            renderer.pop_clip();
            if (!thumbnail && image_zoom_ > 1.0f) {
                const std::wstring label = std::to_wstring(zoom_percent()) + L"%";
                const float label_width =
                    renderer.measure_text(label, 10.5f, DWRITE_FONT_WEIGHT_MEDIUM);
                const D2D1_RECT_F pill =
                    D2D1::RectF(body_.right - label_width - 32.0f,
                                body_.bottom - 36.0f, body_.right - 12.0f,
                                body_.bottom - 12.0f);
                if (ID2D1SolidColorBrush* fill = renderer.brush(theme.raised)) {
                    target->FillRoundedRectangle(D2D1::RoundedRect(pill, 12.0f, 12.0f),
                                                 fill);
                }
                if (ID2D1SolidColorBrush* outline = renderer.brush(theme.border_strong)) {
                    target->DrawRoundedRectangle(D2D1::RoundedRect(pill, 12.0f, 12.0f),
                                                 outline, 1.0f);
                }
                renderer.draw_text(label, pill, 10.5f, DWRITE_FONT_WEIGHT_MEDIUM, theme.text,
                                   DWRITE_TEXT_ALIGNMENT_CENTER,
                                   DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
            return;
        }
    }

    const float center_x = (body_.left + body_.right) * 0.5f;
    const float center_y = (body_.top + body_.bottom) * 0.5f;
    const std::wstring message =
        bitmap_failed_ ? core::tr(L"This preview could not be shown.")
                       : (detail_.empty()
                              ? (is_directory_ ? L"" : core::tr(L"No preview available."))
                              : detail_);
    const bool has_message = !message.empty();
    const bool container =
        is_directory_ || kind_ == services::PreviewKind::Archive;
    draw_icon(renderer, container ? Icon::Folder : Icon::File,
              D2D1::RectF(center_x - 28.0f, has_message ? center_y - 70.0f : center_y - 34.0f,
                          center_x + 28.0f,
                          has_message ? center_y - 14.0f : center_y + 34.0f),
              theme.text_muted, 1.1f);
    if (has_message) {
        renderer.draw_text(message,
                           D2D1::RectF(body_.left + 24.0f, center_y + 2.0f, body_.right - 24.0f,
                                       center_y + 54.0f),
                           11.5f, DWRITE_FONT_WEIGHT_NORMAL, theme.text_muted,
                           DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                           true);
    }
}

float QuickLook::ImageFitScale() const noexcept {
    if (width_ == 0 || height_ == 0 || body_.right <= body_.left ||
        body_.bottom <= body_.top) {
        return 0.0f;
    }
    const float max_width = std::max(1.0f, rect_width(body_) - 16.0f);
    const float max_height = std::max(1.0f, rect_height(body_) - 16.0f);
    return std::min({ max_width / static_cast<float>(width_),
                      max_height / static_cast<float>(height_), 1.0f });
}

D2D1_RECT_F QuickLook::ImageRect() const {
    const float scale = ImageFitScale() * image_zoom_;
    if (scale <= 0.0f) {
        return {};
    }
    const float draw_width = static_cast<float>(width_) * scale;
    const float draw_height = static_cast<float>(height_) * scale;
    const float center_x = (body_.left + body_.right) * 0.5f + image_offset_x_;
    const float center_y = (body_.top + body_.bottom) * 0.5f + image_offset_y_;
    return D2D1::RectF(center_x - draw_width * 0.5f, center_y - draw_height * 0.5f,
                       center_x + draw_width * 0.5f, center_y + draw_height * 0.5f);
}

void QuickLook::ClampImageOffset() {
    if (image_zoom_ <= 1.0f || kind_ != services::PreviewKind::Image || width_ == 0 ||
        height_ == 0) {
        image_offset_x_ = 0.0f;
        image_offset_y_ = 0.0f;
        return;
    }
    const float scale = ImageFitScale() * image_zoom_;
    const float max_offset_x = std::max(
        0.0f, (static_cast<float>(width_) * scale - std::max(1.0f, rect_width(body_) - 16.0f)) *
                  0.5f);
    const float max_offset_y = std::max(
        0.0f, (static_cast<float>(height_) * scale - std::max(1.0f, rect_height(body_) - 16.0f)) *
                  0.5f);
    image_offset_x_ = std::clamp(image_offset_x_, -max_offset_x, max_offset_x);
    image_offset_y_ = std::clamp(image_offset_y_, -max_offset_y, max_offset_y);
}

void QuickLook::ResetImageZoom() {
    image_zoom_ = 1.0f;
    image_offset_x_ = 0.0f;
    image_offset_y_ = 0.0f;
    image_dragging_ = false;
}

bool QuickLook::CanPanImage() const noexcept {
    return visible_ && kind_ == services::PreviewKind::Image && image_zoom_ > 1.0f &&
           width_ > 0 && height_ > 0;
}

bool QuickLook::PanImage(float dx, float dy) {
    if (!CanPanImage()) {
        return false;
    }
    image_offset_x_ += dx;
    image_offset_y_ += dy;
    ClampImageOffset();
    return true;
}

void QuickLook::PaintFooter(Renderer& renderer, const Theme& theme) {
    ID2D1HwndRenderTarget* target = renderer.target();
    if (target == nullptr) {
        return;
    }
    if (ID2D1SolidColorBrush* border = renderer.brush(theme.border)) {
        target->DrawLine(D2D1::Point2F(panel_.left + 24.0f, panel_.bottom - 46.0f),
                         D2D1::Point2F(panel_.right - 24.0f, panel_.bottom - 46.0f), border,
                         1.0f);
    }
    const float footer_top = panel_.bottom - 40.0f;
    const bool image = kind_ == services::PreviewKind::Image;
    const bool openable = can_open();
    const float hint_width = image ? (openable ? 380.0f : 292.0f)
                                   : (openable ? 268.0f : 176.0f);
    const std::wstring hint =
        image ? (openable ? core::tr(L"Enter to open \u00B7 scroll to zoom \u00B7 "
                                     L"double-click to fit")
                          : core::tr(L"Scroll to zoom \u00B7 double-click to fit"))
              : (openable ? core::tr(L"Enter to open \u00B7 Space / Esc to close")
                          : core::tr(L"Space / Esc to close"));
    if (!path_.empty()) {
        const float path_right = panel_.right - hint_width;
        renderer.draw_text(
            ellipsize(renderer, path_, 10.5f, DWRITE_FONT_WEIGHT_NORMAL,
                      path_right - panel_.left - 24.0f),
            D2D1::RectF(panel_.left + 24.0f, footer_top, path_right, panel_.bottom - 12.0f),
            10.5f, DWRITE_FONT_WEIGHT_NORMAL, theme.text_muted,
            DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    renderer.draw_text(
        hint,
        D2D1::RectF(panel_.right - hint_width, footer_top, panel_.right - 24.0f,
                    panel_.bottom - 12.0f),
        10.5f, DWRITE_FONT_WEIGHT_NORMAL, theme.text_muted,
        DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

ID2D1Bitmap* QuickLook::EnsureBitmap(Renderer& renderer) {
    if (!bitmap_ || bitmap_generation_ != renderer.target_generation()) {
        bitmap_ = renderer.create_bitmap_from_pixels(pixels_.data(), width_, height_, stride_);
        bitmap_generation_ = renderer.target_generation();
    }
    return bitmap_.Get();
}

bool QuickLook::TextScrollbarRects(D2D1_RECT_F& track, D2D1_RECT_F& thumb) const {
    if (kind_ != services::PreviewKind::Text || text_.empty() ||
        max_text_scroll_ <= 0.0f) {
        return false;
    }
    const D2D1_RECT_F inset =
        D2D1::RectF(body_.left + 18.0f, body_.top + 16.0f, body_.right - 18.0f,
                    body_.bottom - 14.0f);
    const float view_height = rect_height(inset);
    if (view_height <= 1.0f || inset.right <= inset.left) {
        return false;
    }
    const float content_height = view_height + max_text_scroll_;
    const float thumb_height =
        std::max(28.0f, view_height * view_height / content_height);
    const float travel = std::max(0.0f, view_height - thumb_height);
    const float progress =
        std::clamp(text_scroll_ / max_text_scroll_, 0.0f, 1.0f);
    const float thumb_top = inset.top + travel * progress;
    // The visible thumb stays slim, while the drag target is comfortably wide.
    track = D2D1::RectF(body_.right - 20.0f, inset.top, body_.right - 4.0f, inset.bottom);
    thumb = D2D1::RectF(body_.right - 13.0f, thumb_top, body_.right - 9.0f,
                        thumb_top + thumb_height);
    return true;
}

bool QuickLook::OnMouseMove(float x, float y) {
    if (!visible_) {
        return false;
    }
    bool changed = false;
    if (image_dragging_) {
        image_offset_x_ += x - image_drag_x_;
        image_offset_y_ += y - image_drag_y_;
        image_drag_x_ = x;
        image_drag_y_ = y;
        ClampImageOffset();
        changed = true;
    }
    if (text_dragging_) {
        D2D1_RECT_F track{};
        D2D1_RECT_F thumb{};
        if (TextScrollbarRects(track, thumb)) {
            const float thumb_height = rect_height(thumb);
            const float travel = rect_height(track) - thumb_height;
            if (travel > 0.0f) {
                const float top =
                    std::clamp(y - text_drag_grab_, track.top, track.bottom - thumb_height);
                text_scroll_ =
                    std::clamp((top - track.top) / travel, 0.0f, 1.0f) * max_text_scroll_;
                changed = true;
            }
        }
    }
    const bool hovered = contains(close_rect_, x, y);
    if (hovered != close_hovered_) {
        close_hovered_ = hovered;
        changed = true;
    }
    const bool open_hovered = can_open() && contains(open_rect_, x, y);
    if (open_hovered != open_hovered_) {
        open_hovered_ = open_hovered;
        changed = true;
    }
    return changed;
}

bool QuickLook::OnMouseDown(float x, float y) {
    if (!visible_ || !contains(content_, x, y)) {
        return false;
    }
    if (can_open() && contains(open_rect_, x, y)) {
        open_pressed_ = true;
        return true;
    }
    if (contains(close_rect_, x, y) || !contains(panel_, x, y)) {
        Hide();
        return true;
    }
    if (kind_ == services::PreviewKind::Text && CanScrollText()) {
        D2D1_RECT_F track{};
        D2D1_RECT_F thumb{};
        if (TextScrollbarRects(track, thumb) && contains(track, x, y)) {
            if (contains(thumb, x, y)) {
                text_dragging_ = true;
                text_drag_grab_ = y - thumb.top;
            } else {
                // Clicking the track pages by roughly one preview viewport.
                const float page = std::max(1.0f, rect_height(track) / 54.0f);
                ScrollText(y < thumb.top ? -page : page);
            }
            return true;
        }
    }
    if (kind_ == services::PreviewKind::Image && image_zoom_ > 1.0f &&
        contains(body_, x, y)) {
        image_dragging_ = true;
        image_drag_x_ = x;
        image_drag_y_ = y;
    }
    return true;
}

bool QuickLook::OnMouseUp(float x, float y) {
    if (open_pressed_) {
        open_pressed_ = false;
        if (can_open() && contains(open_rect_, x, y) && open_callback_) {
            open_callback_();
        }
        return true;
    }
    if (text_dragging_) {
        text_dragging_ = false;
        return true;
    }
    if (!visible_ || !image_dragging_) {
        return false;
    }
    image_dragging_ = false;
    return true;
}

bool QuickLook::OnDoubleClick(float x, float y) {
    if (!visible_ || kind_ != services::PreviewKind::Image || width_ == 0 ||
        height_ == 0 || !contains(body_, x, y)) {
        return false;
    }
    if (image_zoom_ > 1.0f) {
        return FitImage();
    }
    const float center_x = (body_.left + body_.right) * 0.5f;
    const float center_y = (body_.top + body_.bottom) * 0.5f;
    return ZoomAt(center_x, center_y, 2.0f);
}

bool QuickLook::ZoomIn() {
    if (kind_ != services::PreviewKind::Image) {
        return false;
    }
    return ZoomAt((body_.left + body_.right) * 0.5f, (body_.top + body_.bottom) * 0.5f,
                  1.15f);
}

bool QuickLook::ZoomOut() {
    if (kind_ != services::PreviewKind::Image) {
        return false;
    }
    return ZoomAt((body_.left + body_.right) * 0.5f, (body_.top + body_.bottom) * 0.5f,
                  1.0f / 1.15f);
}

bool QuickLook::FitImage() {
    if (kind_ != services::PreviewKind::Image || image_zoom_ <= 1.0f) {
        return false;
    }
    ResetImageZoom();
    return true;
}

bool QuickLook::ZoomAt(float anchor_x, float anchor_y, float factor) {
    if (kind_ != services::PreviewKind::Image || width_ == 0 || height_ == 0 ||
        factor <= 0.0f) {
        return false;
    }
    const float next = std::clamp(image_zoom_ * factor, 1.0f, 8.0f);
    if (next == image_zoom_) {
        return false;
    }
    const float center_x = (body_.left + body_.right) * 0.5f;
    const float center_y = (body_.top + body_.bottom) * 0.5f;
    const float ratio = next / image_zoom_;
    image_offset_x_ = image_offset_x_ * ratio + (anchor_x - center_x) * (1.0f - ratio);
    image_offset_y_ = image_offset_y_ * ratio + (anchor_y - center_y) * (1.0f - ratio);
    image_zoom_ = next;
    ClampImageOffset();
    return true;
}

bool QuickLook::OnMouseWheel(float x, float y, float delta) {
    if (!visible_ || !contains(body_, x, y)) {
        return false;
    }
    if (kind_ == services::PreviewKind::Image && width_ > 0 && height_ > 0) {
        if (delta == 0.0f) {
            return false;
        }
        return ZoomAt(x, y, delta > 0.0f ? 1.15f : 1.0f / 1.15f);
    }
    return ScrollText(-delta / 120.0f);
}

int QuickLook::zoom_percent() const noexcept {
    return kind_ == services::PreviewKind::Image
               ? static_cast<int>(std::lround(image_zoom_ * 100.0f))
               : 100;
}

int QuickLook::scroll_percent() const noexcept {
    if (kind_ != services::PreviewKind::Text || max_text_scroll_ <= 0.0f) {
        return 0;
    }
    const float progress =
        std::clamp(text_scroll_ / max_text_scroll_, 0.0f, 1.0f);
    return static_cast<int>(std::lround(progress * 100.0f));
}

bool QuickLook::CanScrollText() const noexcept {
    return visible_ && kind_ == services::PreviewKind::Text && !text_.empty() &&
           max_text_scroll_ > 0.0f;
}

bool QuickLook::ScrollText(float notches) {
    if (!CanScrollText()) {
        return false;
    }
    constexpr float kWheelLine = 18.0f;
    constexpr float kWheelLines = 3.0f;
    const float next =
        std::clamp(text_scroll_ + notches * kWheelLine * kWheelLines, 0.0f,
                   max_text_scroll_);
    if (next == text_scroll_) {
        return false;
    }
    text_scroll_ = next;
    return true;
}

} // namespace uf::ui
