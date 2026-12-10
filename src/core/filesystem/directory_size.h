#pragma once

#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>

namespace uf::core {

/// Recursive total for a real folder on disk. Reparse points are counted but
/// never followed, so a junction or symlink cannot loop or pull another volume
/// into the result.
struct DirectorySize {
    std::uint64_t bytes = 0;
    std::uint64_t file_count = 0;
    std::uint64_t directory_count = 0;
    bool canceled = false;
    /// Non-zero only when the root itself could not be opened. Unreadable
    /// subfolders are skipped so a partial result still describes what exists.
    DWORD error_code = ERROR_SUCCESS;
};

/// Walks a directory tree without following reparse points. Blocking I/O: call
/// this from a worker thread. `is_canceled` is checked regularly so a preview
/// that is replaced or closed stops promptly.
[[nodiscard]] DirectorySize calculate_directory_size(
    const std::wstring& root,
    const std::function<bool()>& is_canceled = {});

} // namespace uf::core
