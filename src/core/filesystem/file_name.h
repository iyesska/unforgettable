#pragma once

#include <string>
#include <string_view>

namespace uf::core {

enum class FileNameError {
    None,
    Empty,
    DotEntry,
    InvalidCharacter,
    ReservedName,
    TrailingDotOrSpace,
    TooLong,
};

/// Validates a single file or folder name (not a path). Windows silently
/// rewrites some names (trailing dots or spaces) and reserves device names, so
/// those are rejected before a rename or a new folder reaches the filesystem.
[[nodiscard]] FileNameError validate_file_name(std::wstring_view name);

/// Removes control characters (line breaks, tabs and other formatting) that
/// Clipboard text can carry but a Windows file name can never contain.
[[nodiscard]] std::wstring sanitize_file_name_input(std::wstring_view text);

[[nodiscard]] std::wstring file_name_error_message(FileNameError error);

} // namespace uf::core
