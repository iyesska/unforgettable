#include "platform/windows/shell_actions.h"
#include "core/filesystem/path_utils.h"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

namespace uf::platform {
namespace {

bool is_directory(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

} // namespace

bool shell_open(const std::wstring& path) {
    if (path.empty()) {
        return false;
    }
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = L"open";
    info.lpFile = path.c_str();
    info.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&info) != FALSE;
}

bool reveal_in_explorer(const std::wstring& path) {
    if (path.empty()) {
        return false;
    }

    if (is_directory(path)) {
        std::wstring parameters = L"/e,\"" + path + L"\"";
        return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", L"explorer.exe",
                                                      parameters.c_str(), nullptr, SW_SHOWNORMAL)) > 32;
    }

    PIDLIST_ABSOLUTE item = ILCreateFromPathW(path.c_str());
    if (item == nullptr) {
        return false;
    }
    const HRESULT result = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
    ILFree(item);
    return SUCCEEDED(result);
}

bool show_properties(HWND owner, const std::wstring& path) {
    if (path.empty()) {
        return false;
    }
    return SHObjectProperties(owner, SHOP_FILEPATH, path.c_str(), nullptr) != FALSE;
}

} // namespace uf::platform
