#include "core/filesystem/thumbnail.h"

#include <algorithm>
#include <array>
#include <cwctype>

namespace uf::core {
namespace {

constexpr std::array<std::wstring_view, 43> kThumbnailExtensions{
    L"png",  L"jpg",  L"jpeg", L"jpe",  L"jfif", L"bmp",  L"gif",  L"tif",
    L"tiff", L"ico",  L"webp", L"heic", L"heif", L"avif", L"dib",  L"wdp",
    L"svg",  L"psd",  L"ai",   L"pdf",  L"mp4",  L"mkv",  L"avi",  L"mov",
    L"webm", L"wmv",  L"m4v",  L"mpg",  L"mpeg", L"3gp",  L"ts",   L"m2ts",
    L"flv",  L"ogv",  L"epub", L"cr2",  L"nef",  L"arw",  L"dng",  L"orf",
    L"rw2",  L"raf",  L"heics",
};

bool equals_ascii_case_insensitive(std::wstring_view left, std::wstring_view right) {
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t index = 0; index < left.size(); ++index) {
        if (std::towlower(left[index]) != std::towlower(right[index])) {
            return false;
        }
    }
    return true;
}

} // namespace

bool is_thumbnail_candidate(std::wstring_view name) {
    const std::size_t slash = name.find_last_of(L"\\/");
    if (slash != std::wstring_view::npos) {
        name.remove_prefix(slash + 1);
    }
    const std::size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring_view::npos || dot == 0 || dot + 1 >= name.size()) {
        return false;
    }
    const std::wstring_view extension = name.substr(dot + 1);
    return std::any_of(kThumbnailExtensions.begin(), kThumbnailExtensions.end(),
                       [extension](std::wstring_view candidate) {
                           return equals_ascii_case_insensitive(extension, candidate);
                       });
}

} // namespace uf::core
