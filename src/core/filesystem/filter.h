#pragma once

#include <string_view>

namespace uf::core {

/// Case-insensitive, whitespace-separated filter. Every term must appear in
/// the name, so "pro rep" matches "Project Report.txt". A term containing `*`
/// or `?` is matched as a whole-name wildcard instead, so "*.txt" keeps text
/// files and "report ?.pdf" matches one-character suffixes. An empty or
/// whitespace-only query matches everything.
[[nodiscard]] bool matches_filter(std::wstring_view name, std::wstring_view query);

/// True when `text` contains `term`, compared with ordinal case-insensitive
/// rules. Empty terms always match.
[[nodiscard]] bool contains_filter_term(std::wstring_view text, std::wstring_view term);

/// Case-insensitive prefix test used by type-ahead selection.
[[nodiscard]] bool matches_prefix(std::wstring_view name, std::wstring_view prefix);

} // namespace uf::core
