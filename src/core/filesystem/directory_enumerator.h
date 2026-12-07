#pragma once

#include "core/filesystem/file_entry.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace uf::core {

struct EnumerationOptions {
    bool include_hidden = false;
    bool include_system = false;
};

struct EnumerationResult {
    std::vector<FileEntry> entries;
    DWORD error_code = ERROR_SUCCESS;
    std::wstring error_message;
    std::uint64_t elapsed_microseconds = 0;
    bool canceled = false;
};

class DirectoryEnumerator {
public:
    /// Enumerates a canonical directory path without "." or "..". This function
    /// performs blocking I/O and must be called on a worker thread.
    static EnumerationResult Enumerate(const std::wstring& canonical_path,
                                       const EnumerationOptions& options,
                                       const std::function<bool()>& is_canceled = {});
};

} // namespace uf::core
