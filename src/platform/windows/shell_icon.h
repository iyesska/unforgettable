#pragma once

#include <windows.h>
#include <commctrl.h>

#include <string>

namespace uf::platform {

/// Index into the system small-icon image list for a file or folder, or -1 when
/// the shell has no icon for it. Safe to call from the directory worker thread.
int shell_icon_index(const std::wstring& path, bool is_directory, DWORD attributes);

/// Handle to the system small-icon image list, or nullptr. UI thread only.
HIMAGELIST shell_small_image_list();

} // namespace uf::platform
