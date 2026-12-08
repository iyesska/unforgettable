#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace uf::core {

/// A decoded thumbnail ready for the renderer. Pixels are top-down BGRA; when
/// `has_alpha` is false every alpha byte is 255, otherwise the shell's
/// premultiplied alpha is kept.
struct ThumbnailImage {
    std::wstring path;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t stride = 0;
    bool has_alpha = false;
    std::vector<std::uint8_t> pixels;
};

/// Whether the shell can reasonably produce a visual thumbnail for this name.
/// Folders and plain documents keep their icons.
[[nodiscard]] bool is_thumbnail_candidate(std::wstring_view name);

} // namespace uf::core
