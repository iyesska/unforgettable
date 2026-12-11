#pragma once

#include <string>
#include <vector>

namespace uf::core {

/// Filters a drag source list for a drop into `destination`.
///
/// A move into the item's own folder is a no-op, so those sources are dropped.
/// A copy is allowed: the shell gives it an Explorer-style "- Copy" name. The
/// whole drop is still rejected (empty result) when an item would be copied or
/// moved into itself or into one of its descendants.
std::vector<std::wstring> filter_drop_sources(const std::vector<std::wstring>& sources,
                                              const std::wstring& destination,
                                              bool allow_same_folder = false);

/// Whether a drop between these locations should default to a move. Windows
/// uses a move inside one volume and a copy across volumes.
bool drop_defaults_to_move(const std::vector<std::wstring>& sources,
                           const std::wstring& destination);

} // namespace uf::core
