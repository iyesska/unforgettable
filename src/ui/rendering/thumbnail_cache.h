#pragma once

#include "core/filesystem/thumbnail.h"
#include "ui/rendering/renderer.h"

#include <d2d1.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace uf::ui {

/// Keeps shell thumbnails as CPU pixels and creates device bitmaps on demand,
/// so a lost Direct2D device only costs a re-upload, not a new shell lookup.
class ThumbnailCache {
public:
    [[nodiscard]] ID2D1Bitmap* Get(Renderer& renderer, const std::wstring& path);
    /// True once per path while it has neither a thumbnail nor a failed lookup.
    bool ShouldRequest(Renderer& renderer, const std::wstring& path);
    void Insert(core::ThumbnailImage image);
    void Clear();

private:
    struct Entry {
        core::ThumbnailImage image;
        Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
    };

    void EnsureGeneration(Renderer& renderer);

    std::unordered_map<std::wstring, Entry> entries_;
    std::unordered_set<std::wstring> attempted_;
    std::uint64_t generation_ = 0;
};

} // namespace uf::ui
