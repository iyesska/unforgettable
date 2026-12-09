#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace uf::platform {

/// Opens a file or folder with its registered Windows action. This is only ever
/// called after an explicit user action.
bool shell_open(const std::wstring& path);

bool reveal_in_explorer(const std::wstring& path);

bool show_properties(HWND owner, const std::wstring& path);

/// Shows the merged Windows properties sheet for several selected items.
bool show_properties(HWND owner, const std::vector<std::wstring>& paths);

/// Shows the Windows "Open with" picker for a file.
bool open_with(HWND owner, const std::wstring& path);

/// Creates a .lnk file that points at target.
bool create_shortcut(const std::wstring& target, const std::wstring& shortcut_path,
                     std::wstring& error);

} // namespace uf::platform
