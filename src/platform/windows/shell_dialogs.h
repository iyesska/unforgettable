#pragma once

#include <windows.h>

#include <string>

namespace uf::platform {

/// Shows a native file dialog in folder-picking mode. Returns false when the
/// user cancels; `selected` is then untouched.
bool pick_folder(HWND owner, const std::wstring& title, const std::wstring& initial_folder,
                 std::wstring& selected);

/// Shows a native task dialog with a destructive action and a cancel button.
/// Returns true only when the user explicitly accepts.
bool confirm_dangerous_operation(HWND owner, const std::wstring& instruction,
                                 const std::wstring& content,
                                 const std::wstring& accept_label);

void show_operation_error(HWND owner, const std::wstring& instruction,
                          const std::wstring& content);

} // namespace uf::platform
