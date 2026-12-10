#pragma once

#include "core/filesystem/file_entry.h"
#include "services/preview_loader.h"
#include "ui/rendering/renderer.h"
#include "ui/theme/theme.h"

#include <d2d1.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace uf::ui {

/// A Quick Look overlay: one large, quiet card over the file area with the
/// selected item's shell thumbnail, image, readable text or metadata summary.
class QuickLook {
public:
    void ShowEntry(const core::FileEntry& entry, std::wstring full_path,
                   std::wstring search_query = {});
    void ShowSelection(std::size_t count, std::uint64_t bytes, bool includes_folders);
    void SetPreview(services::PreviewResult result);
    void Hide();

    [[nodiscard]] bool visible() const noexcept;
    [[nodiscard]] const std::wstring& path() const noexcept;
    [[nodiscard]] const std::wstring& search_query() const noexcept;
    [[nodiscard]] const std::wstring& title() const noexcept;
    [[nodiscard]] const std::wstring& subtitle() const noexcept;
    [[nodiscard]] const std::wstring& detail() const noexcept;
    [[nodiscard]] const std::wstring& text() const noexcept;
    [[nodiscard]] D2D1_RECT_F bounds() const noexcept;
    [[nodiscard]] D2D1_RECT_F close_rect() const noexcept;
    [[nodiscard]] D2D1_RECT_F open_rect() const noexcept;
    /// True when exactly one entry is previewed, so it can be opened.
    [[nodiscard]] bool can_open() const noexcept;
    /// Called when the Open button is clicked. The app performs the action.
    void SetOpenCallback(std::function<void()> callback);

    void Layout(D2D1_RECT_F content);
    void Paint(Renderer& renderer, const Theme& theme);

    bool OnMouseMove(float x, float y);
    bool OnMouseDown(float x, float y);
    bool OnMouseUp(float x, float y);
    bool OnDoubleClick(float x, float y);
    /// Scrolls a long text preview or zooms an image. Returns true when the
    /// offset or the zoom changed.
    bool OnMouseWheel(float x, float y, float delta);
    [[nodiscard]] bool CanScrollText() const noexcept;
    /// Moves a long text preview by wheel notches; negative scrolls up.
    bool ScrollText(float notches);
    /// Current image magnification in percent; 100 when the image fits.
    [[nodiscard]] int zoom_percent() const noexcept;
    /// Rounded scroll position of a scrollable text preview, 0 when unscrolled
    /// or when the preview does not scroll.
    [[nodiscard]] int scroll_percent() const noexcept;
    /// Keyboard magnification: steps around the centre or returns to fit.
    bool ZoomIn();
    bool ZoomOut();
    bool FitImage();
    /// True when an image is zoomed beyond fit and can be moved with the
    /// keyboard or the mouse.
    [[nodiscard]] bool CanPanImage() const noexcept;
    /// Moves the image by a viewport-relative offset, clamped so an edge never
    /// leaves the preview.
    bool PanImage(float dx, float dy);

private:
    [[nodiscard]] ID2D1Bitmap* EnsureBitmap(Renderer& renderer);
    [[nodiscard]] float ImageFitScale() const noexcept;
    [[nodiscard]] D2D1_RECT_F ImageRect() const;
    bool ZoomAt(float anchor_x, float anchor_y, float factor);
    void ClampImageOffset();
    void ResetImageZoom();
    /// Visible thumb and wider hit track for a scrollable text preview.
    bool TextScrollbarRects(D2D1_RECT_F& track, D2D1_RECT_F& thumb) const;
    void PaintHeader(Renderer& renderer, const Theme& theme);
    void PaintBody(Renderer& renderer, const Theme& theme);
    void PaintFooter(Renderer& renderer, const Theme& theme);

    bool visible_ = false;
    bool loading_ = false;
    bool is_directory_ = false;
    bool selection_summary_ = false;
    bool selection_includes_folders_ = false;
    bool close_hovered_ = false;
    bool open_hovered_ = false;
    bool open_pressed_ = false;
    std::function<void()> open_callback_;

    std::wstring title_;
    std::wstring subtitle_;
    std::wstring path_;
    std::wstring detail_;
    std::wstring text_;
    std::wstring search_query_;
    std::size_t match_offset_ = std::wstring::npos;
    bool reveal_match_ = false;
    bool match_announced_ = false;
    float image_zoom_ = 1.0f;
    float image_offset_x_ = 0.0f;
    float image_offset_y_ = 0.0f;
    bool image_dragging_ = false;
    float image_drag_x_ = 0.0f;
    float image_drag_y_ = 0.0f;
    bool text_dragging_ = false;
    float text_drag_grab_ = 0.0f;
    std::uint64_t summary_bytes_ = 0;
    float text_scroll_ = 0.0f;
    float max_text_scroll_ = 0.0f;

    services::PreviewKind kind_ = services::PreviewKind::None;
    std::uint32_t image_width_ = 0;
    std::uint32_t image_height_ = 0;
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
    std::uint32_t stride_ = 0;
    std::vector<std::uint8_t> pixels_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap_;
    std::uint64_t bitmap_generation_ = 0;
    bool bitmap_failed_ = false;

    D2D1_RECT_F content_{};
    D2D1_RECT_F panel_{};
    D2D1_RECT_F close_rect_{};
    D2D1_RECT_F open_rect_{};
    D2D1_RECT_F body_{};
};

} // namespace uf::ui
