#include "ui/rendering/shell_icons.h"

#include "platform/windows/shell_icon.h"

#include <commctrl.h>

#include <cstdint>
#include <vector>

namespace uf::ui {
namespace {

constexpr std::size_t kMaxIcons = 512;

// The shell returns a thin white spinner while it is still resolving the icon
// for a file it cannot identify, and keeps returning it for broken files. On a
// light background it is invisible, so treat it as no icon and let the row fall
// back to its drawn file icon.
bool is_shell_placeholder(HICON icon) {
    ICONINFO info{};
    if (GetIconInfo(icon, &info) == FALSE) {
        return false;
    }
    BITMAP description{};
    const bool sized = info.hbmColor != nullptr &&
                       GetObjectW(info.hbmColor, sizeof(description), &description) != 0 &&
                       description.bmWidth > 0 && description.bmHeight > 0 &&
                       description.bmWidth <= 64 && description.bmHeight <= 64;
    if (!sized) {
        if (info.hbmColor != nullptr) {
            DeleteObject(info.hbmColor);
        }
        if (info.hbmMask != nullptr) {
            DeleteObject(info.hbmMask);
        }
        return false;
    }

    const std::uint32_t width = static_cast<std::uint32_t>(description.bmWidth);
    const std::uint32_t height = static_cast<std::uint32_t>(description.bmHeight);
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * height * 4);
    BITMAPINFO bitmap_info{};
    bitmap_info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmap_info.bmiHeader.biWidth = description.bmWidth;
    bitmap_info.bmiHeader.biHeight = -description.bmHeight;
    bitmap_info.bmiHeader.biPlanes = 1;
    bitmap_info.bmiHeader.biBitCount = 32;
    bitmap_info.bmiHeader.biCompression = BI_RGB;

    HDC device = CreateCompatibleDC(nullptr);
    const int lines =
        device == nullptr
            ? 0
            : GetDIBits(device, info.hbmColor, 0, height, pixels.data(), &bitmap_info,
                        DIB_RGB_COLORS);
    if (device != nullptr) {
        DeleteDC(device);
    }
    DeleteObject(info.hbmColor);
    DeleteObject(info.hbmMask);
    if (lines != static_cast<int>(height)) {
        return false;
    }

    std::size_t visible = 0;
    std::size_t near_white = 0;
    for (std::size_t index = 0; index < pixels.size(); index += 4) {
        if (pixels[index + 3] < 16) {
            continue;
        }
        ++visible;
        if (pixels[index] >= 225 && pixels[index + 1] >= 225 && pixels[index + 2] >= 225) {
            ++near_white;
        }
    }
    return visible > 0 && near_white * 10 >= visible * 9;
}

} // namespace

ID2D1Bitmap* ShellIconCache::Get(Renderer& renderer, int icon_index) {
    if (icon_index < 0) {
        return nullptr;
    }
    const std::uint64_t generation = renderer.target_generation();
    if (generation != generation_) {
        icons_.clear();
        generation_ = generation;
    }
    if (const auto found = icons_.find(icon_index); found != icons_.end()) {
        return found->second.Get();
    }

    ID2D1HwndRenderTarget* target = renderer.target();
    HIMAGELIST list = platform::shell_small_image_list();
    if (target == nullptr || list == nullptr) {
        return nullptr;
    }
    if (icons_.size() >= kMaxIcons) {
        icons_.clear();
    }

    HICON icon = ImageList_GetIcon(list, icon_index, ILD_TRANSPARENT);
    if (icon == nullptr) {
        return nullptr;
    }
    if (is_shell_placeholder(icon)) {
        DestroyIcon(icon);
        icons_[icon_index] = nullptr;
        return nullptr;
    }
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap = renderer.create_bitmap_from_hicon(icon);
    DestroyIcon(icon);
    if (!bitmap) {
        return nullptr;
    }
    const auto inserted = icons_.emplace(icon_index, std::move(bitmap));
    return inserted.first->second.Get();
}

void ShellIconCache::Clear() {
    icons_.clear();
}

} // namespace uf::ui
