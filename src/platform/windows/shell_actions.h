#pragma once

#include <windows.h>

#include <string>

namespace uf::platform {

/// Opens a file or folder with its registered Windows action. This is only ever
/// called after an explicit user action.
bool shell_open(const std::wstring& path);

bool reveal_in_explorer(const std::wstring& path);

bool show_properties(HWND owner, const std::wstring& path);

} // namespace uf::platform
