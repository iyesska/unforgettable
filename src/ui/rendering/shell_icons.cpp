#include "ui/rendering/shell_icons.h"

#include "platform/windows/shell_icon.h"

#include <commctrl.h>

namespace uf::ui {
namespace {

constexpr std::size_t kMaxIcons = 512;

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
