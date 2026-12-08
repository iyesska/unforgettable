#include "ui/rendering/thumbnail_cache.h"

#include <algorithm>
#include <utility>

namespace uf::ui {
namespace {

constexpr std::size_t kMaxThumbnails = 300;
constexpr std::size_t kMaxAttempts = 4096;

} // namespace

void ThumbnailCache::EnsureGeneration(Renderer& renderer) {
    const std::uint64_t generation = renderer.target_generation();
    if (generation == generation_) {
        return;
    }
    for (auto& [path, entry] : entries_) {
        entry.bitmap.Reset();
    }
    generation_ = generation;
}

ID2D1Bitmap* ThumbnailCache::Get(Renderer& renderer, const std::wstring& path) {
    EnsureGeneration(renderer);
    const auto found = entries_.find(path);
    if (found == entries_.end()) {
        return nullptr;
    }
    Entry& entry = found->second;
    if (!entry.bitmap && !entry.image.pixels.empty()) {
        entry.bitmap = renderer.create_bitmap_from_pixels(entry.image.pixels.data(),
                                                          entry.image.width, entry.image.height,
                                                          entry.image.stride);
    }
    return entry.bitmap.Get();
}

bool ThumbnailCache::ShouldRequest(Renderer& renderer, const std::wstring& path) {
    EnsureGeneration(renderer);
    if (entries_.find(path) != entries_.end()) {
        return false;
    }
    return attempted_.insert(path).second;
}

void ThumbnailCache::Insert(core::ThumbnailImage image) {
    if (image.path.empty() || image.pixels.empty()) {
        return;
    }
    const std::wstring path = image.path;
    if (entries_.size() >= kMaxThumbnails && entries_.find(path) == entries_.end()) {
        entries_.clear();
        attempted_.clear();
    }
    if (attempted_.size() > kMaxAttempts) {
        attempted_.clear();
    }
    Entry& entry = entries_[path];
    entry.image = std::move(image);
    entry.bitmap.Reset();
}

void ThumbnailCache::Clear() {
    entries_.clear();
    attempted_.clear();
}

} // namespace uf::ui
