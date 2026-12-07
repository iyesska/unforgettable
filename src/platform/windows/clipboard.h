#pragma once

#include <windows.h>

#include <string>

namespace uf::platform {

bool set_clipboard_text(HWND owner, const std::wstring& text);
std::wstring get_clipboard_text(HWND owner);

} // namespace uf::platform
