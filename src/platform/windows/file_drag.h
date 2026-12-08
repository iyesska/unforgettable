#pragma once

#include <windows.h>
#include <objidl.h>

#include <functional>
#include <string>
#include <vector>

namespace uf::platform {

struct FileDropCallbacks {
    /// Resolves a screen position under the pointer to a destination folder.
    /// Return an empty string when the position is not a valid destination.
    std::function<std::wstring(POINT screen)> resolve_target;

    /// Called when the hovered destination changes. An empty string means the
    /// pointer is not over a valid destination.
    std::function<void(const std::wstring& destination)> hover_changed;

    /// Called when files are dropped. Sources have already been filtered of
    /// no-op items and the destination is never empty.
    std::function<void(const std::vector<std::wstring>& sources,
                       const std::wstring& destination, bool move)>
        drop;
};

/// Registers an OLE drop target for the window. Requires OleInitialize.
bool register_file_drop_target(HWND window, FileDropCallbacks callbacks, std::wstring& error);
void revoke_file_drop_target(HWND window);

/// Starts an OLE drag for the paths. Returns the effect applied by the target,
/// or DROPEFFECT_NONE when the drag was cancelled.
DWORD drag_files(HWND owner, const std::vector<std::wstring>& paths, DWORD allowed_effects);

/// Reads CF_HDROP paths from a data object.
std::vector<std::wstring> paths_from_data_object(IDataObject* data);

/// Deletes a temporary drag folder in the background, retrying while a drop
/// target may still be reading from it. Safe to call for a missing folder.
void schedule_directory_removal(std::wstring directory);

/// Removes drag folders left behind by earlier sessions. Call once at startup.
void cleanup_stale_drag_directories();

} // namespace uf::platform
