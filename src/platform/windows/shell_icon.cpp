#include "platform/windows/shell_icon.h"

#include <commctrl.h>
#include <shellapi.h>

namespace uf::platform {
namespace {

constexpr UINT kFileInfoFlags = SHGFI_SYSICONINDEX | SHGFI_SMALLICON;

} // namespace

int shell_icon_index(const std::wstring& path, bool is_directory, DWORD attributes) {
    if (path.empty()) {
        return -1;
    }
    SHFILEINFOW info{};
    UINT flags = kFileInfoFlags;
    DWORD file_attributes = attributes;
    if (!is_directory) {
        // Files are resolved by name and attributes, so a folder full of the
        // same extensions costs one shell lookup instead of one per row.
        flags |= SHGFI_USEFILEATTRIBUTES;
        if (file_attributes == 0) {
            file_attributes = FILE_ATTRIBUTE_NORMAL;
        }
    }
    if (SHGetFileInfoW(path.c_str(), file_attributes, &info, sizeof(info), flags) == 0) {
        return -1;
    }
    return info.iIcon;
}

HIMAGELIST shell_small_image_list() {
    static HIMAGELIST list = [] {
        SHFILEINFOW info{};
        const DWORD_PTR result = SHGetFileInfoW(L"C:\\", FILE_ATTRIBUTE_DIRECTORY, &info,
                                                sizeof(info), kFileInfoFlags);
        return reinterpret_cast<HIMAGELIST>(result);
    }();
    return list;
}

} // namespace uf::platform
