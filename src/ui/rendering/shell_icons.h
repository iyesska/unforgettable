#pragma once

#include "ui/rendering/renderer.h"

#include <d2d1.h>
#include <wrl/client.h>

#include <cstdint>
#include <unordered_map>

namespace uf::ui {

/// Converts shell image-list indices into Direct2D bitmaps and keeps them for
/// the lifetime of the render target. Shell lookups happen on the directory
/// worker; this cache only performs the cheap image-list extraction.
class ShellIconCache {
public:
    [[nodiscard]] ID2D1Bitmap* Get(Renderer& renderer, int icon_index);
    void Clear();

private:
    std::unordered_map<int, Microsoft::WRL::ComPtr<ID2D1Bitmap>> icons_;
    std::uint64_t generation_ = 0;
};

} // namespace uf::ui
