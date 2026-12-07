#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace uf::core {

struct FileEntry {
    std::wstring name;
    std::uint64_t size = 0;
    std::uint64_t last_write_ticks = 0;
    DWORD attributes = 0;
    bool is_directory = false;
    int icon_index = -1;

    [[nodiscard]] bool is_hidden() const noexcept;
    [[nodiscard]] bool is_system() const noexcept;
    [[nodiscard]] bool is_reparse_point() const noexcept;
    [[nodiscard]] bool is_read_only() const noexcept;

    /// Lowercase extension without the dot; empty when there is none.
    [[nodiscard]] std::wstring extension_lower() const;
    [[nodiscard]] std::wstring type_label() const;
};

/// Human-readable type for a name. Directories are called "File folder".
std::wstring file_type_label(std::wstring_view name, bool is_directory);

} // namespace uf::core
