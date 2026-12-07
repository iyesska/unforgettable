#pragma once

#include <windows.h>

#include <optional>
#include <string>
#include <vector>

namespace uf::platform {

struct FileClipboard {
    std::vector<std::wstring> paths;
    bool move = false;
    DWORD sequence = 0;
};

/// Places the paths on the clipboard as CF_HDROP with a Preferred DropEffect,
/// so Windows Explorer and other shell applications can paste them.
bool set_file_clipboard(HWND owner, const std::vector<std::wstring>& paths, bool move);

/// Reads CF_HDROP from the clipboard. Returns std::nullopt when the clipboard
/// does not contain files.
std::optional<FileClipboard> read_file_clipboard(HWND owner);

void clear_file_clipboard(HWND owner);

} // namespace uf::platform
