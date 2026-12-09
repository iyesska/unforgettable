#include "platform/windows/shell_actions.h"
#include "core/filesystem/path_utils.h"
#include "core/text/localization.h"
#include "platform/windows/win32_error.h"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlguid.h>
#include <wrl/client.h>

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

bool show_properties(HWND owner, const std::vector<std::wstring>& paths) {
    if (paths.empty()) {
        return false;
    }
    if (paths.size() == 1) {
        return show_properties(owner, paths.front());
    }

    std::vector<PIDLIST_ABSOLUTE> pidls;
    pidls.reserve(paths.size());
    for (const std::wstring& path : paths) {
        PIDLIST_ABSOLUTE pidl = nullptr;
        if (!path.empty() &&
            SUCCEEDED(SHParseDisplayName(path.c_str(), nullptr, &pidl, 0, nullptr))) {
            pidls.push_back(pidl);
        }
    }

    bool shown = false;
    // Do not show a partial sheet when one of the selected items disappeared
    // between the click and the shell call.
    if (pidls.size() == paths.size()) {
        std::vector<PCIDLIST_ABSOLUTE> absolute;
        absolute.reserve(pidls.size());
        for (PIDLIST_ABSOLUTE pidl : pidls) {
            absolute.push_back(pidl);
        }
        Microsoft::WRL::ComPtr<IShellItemArray> items;
        if (SUCCEEDED(SHCreateShellItemArrayFromIDLists(
                static_cast<UINT>(absolute.size()), absolute.data(), &items))) {
            Microsoft::WRL::ComPtr<IDataObject> data;
            if (SUCCEEDED(items->BindToHandler(nullptr, BHID_DataObject,
                                               IID_PPV_ARGS(&data)))) {
                shown = SUCCEEDED(SHMultiFileProperties(data.Get(), 0));
            }
        }
    }

    for (PIDLIST_ABSOLUTE pidl : pidls) {
        CoTaskMemFree(pidl);
    }
    return shown;
}

bool open_with(HWND owner, const std::wstring& path) {
    if (path.empty()) {
        return false;
    }
    OPENASINFO info{};
    info.pcszFile = path.c_str();
    info.oaifInFlags = OAIF_ALLOW_REGISTRATION | OAIF_EXEC;
    const HRESULT result = SHOpenWithDialog(owner, &info);
    return result != HRESULT_FROM_WIN32(ERROR_CANCELLED);
}

bool create_shortcut(const std::wstring& target, const std::wstring& shortcut_path,
                     std::wstring& error) {
    error.clear();
    if (target.empty() || shortcut_path.empty()) {
        error = core::tr(L"The target path is not valid.");
        return false;
    }

    Microsoft::WRL::ComPtr<IShellLinkW> link;
    HRESULT result = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(link.GetAddressOf()));
    if (FAILED(result)) {
        error = format_hresult(result);
        return false;
    }

    result = link->SetPath(target.c_str());
    if (SUCCEEDED(result)) {
        const std::wstring directory = core::parent_path(target);
        if (!directory.empty()) {
            result = link->SetWorkingDirectory(directory.c_str());
        }
    }
    if (SUCCEEDED(result)) {
        const std::wstring name = core::file_name(target);
        result = link->SetDescription(name.c_str());
    }

    Microsoft::WRL::ComPtr<IPersistFile> persist;
    if (SUCCEEDED(result)) {
        result = link.As(&persist);
    }
    if (SUCCEEDED(result)) {
        result = persist->Save(shortcut_path.c_str(), TRUE);
    }
    if (FAILED(result)) {
        error = format_hresult(result);
        return false;
    }
    return true;
}

} // namespace uf::platform
