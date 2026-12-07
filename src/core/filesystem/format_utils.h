#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace uf::core {

/// Formats a byte count using binary units, e.g. "1.4 MB".
std::wstring format_file_size(std::uint64_t bytes);

/// "1 item" / "12 items".
std::wstring format_item_count(std::size_t count);

/// English short date and time matching the interface copy, with "Today" and
/// "Yesterday" where useful. Accepts a 64-bit FILETIME tick count; 0 renders
/// as an em dash.
std::wstring format_filetime(std::uint64_t filetime_ticks);

/// Two-decimal-free percentage, e.g. "0.0%" or "12.4%".
std::wstring format_percent(double value);

std::wstring lowercase_ascii(std::wstring_view input);

} // namespace uf::core
