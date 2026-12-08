#include "platform/windows/shell_dialogs.h"

#include <commctrl.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <iterator>
#include <string>

namespace uf::platform {
namespace {

using Microsoft::WRL::ComPtr;

constexpr int kAcceptButton = 100;

TASKDIALOGCONFIG base_config(HWND owner, const std::wstring& instruction,
                             const std::wstring& content) {
    TASKDIALOGCONFIG config{};
    config.cbSize = sizeof(config);
    config.hwndParent = owner;
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    config.pszWindowTitle = L"Unforgettable";
    config.pszMainInstruction = instruction.c_str();
    config.pszContent = content.c_str();
    return config;
}

} // namespace

bool pick_folder(HWND owner, const std::wstring& title, const std::wstring& initial_folder,
                 std::wstring& selected) {
    ComPtr<IFileOpenDialog> dialog;
    HRESULT result =
        CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(dialog.GetAddressOf()));
    if (FAILED(result) || dialog == nullptr) {
        return false;
    }

    DWORD options = 0;
    if (SUCCEEDED(dialog->GetOptions(&options))) {
        dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    }
    if (!title.empty()) {
        dialog->SetTitle(title.c_str());
    }
    if (!initial_folder.empty()) {
        ComPtr<IShellItem> folder;
        if (SUCCEEDED(SHCreateItemFromParsingName(initial_folder.c_str(), nullptr,
                                                  IID_PPV_ARGS(folder.GetAddressOf())))) {
            dialog->SetFolder(folder.Get());
        }
    }
    if (FAILED(dialog->Show(owner))) {
        return false;
    }

    ComPtr<IShellItem> item;
    if (FAILED(dialog->GetResult(item.GetAddressOf())) || item == nullptr) {
        return false;
    }
    PWSTR path = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) || path == nullptr) {
        return false;
    }
    selected.assign(path);
    CoTaskMemFree(path);
    return !selected.empty();
}

bool confirm_dangerous_operation(HWND owner, const std::wstring& instruction,
                                 const std::wstring& content,
                                 const std::wstring& accept_label) {
    TASKDIALOG_BUTTON buttons[2]{};
    buttons[0].nButtonID = kAcceptButton;
    buttons[0].pszButtonText = accept_label.c_str();
    buttons[1].nButtonID = IDCANCEL;
    buttons[1].pszButtonText = L"Cancel";

    TASKDIALOGCONFIG config = base_config(owner, instruction, content);
    config.pszMainIcon = TD_WARNING_ICON;
    config.pButtons = buttons;
    config.cButtons = static_cast<UINT>(std::size(buttons));
    config.nDefaultButton = IDCANCEL;

    int pressed = IDCANCEL;
    const HRESULT shown = TaskDialogIndirect(&config, &pressed, nullptr, nullptr);
    if (FAILED(shown)) {
        const std::wstring text =
            instruction + L"\n\n" + content + L"\n\n" + accept_label + L"?";
        return MessageBoxW(owner, text.c_str(), L"Unforgettable",
                           MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) == IDYES;
    }
    return pressed == kAcceptButton;
}

void show_operation_error(HWND owner, const std::wstring& instruction,
                          const std::wstring& content) {
    TASKDIALOG_BUTTON close_button{};
    close_button.nButtonID = IDOK;
    close_button.pszButtonText = L"OK";

    TASKDIALOGCONFIG config = base_config(owner, instruction, content);
    config.pszMainIcon = TD_ERROR_ICON;
    config.pButtons = &close_button;
    config.cButtons = 1;
    config.nDefaultButton = IDOK;

    if (FAILED(TaskDialogIndirect(&config, nullptr, nullptr, nullptr))) {
        MessageBoxW(owner, content.c_str(), L"Unforgettable", MB_ICONERROR | MB_OK);
    }
}

} // namespace uf::platform
