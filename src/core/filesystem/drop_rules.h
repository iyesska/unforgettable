#pragma once

#include <string>
#include <vector>

namespace uf::core {

/// Filters a drag source list for a drop into `destination`.
///
/// Sources that already live in the destination are dropped as no-ops. The
/// whole drop is rejected (empty result) when an item would be moved into
/// itself or into one of its descendants.
std::vector<std::wstring> filter_drop_sources(const std::vector<std::wstring>& sources,
                                              const std::wstring& destination);

/// Whether a drop between these locations should default to a move. Windows
/// uses a move inside one volume and a copy across volumes.
bool drop_defaults_to_move(const std::vector<std::wstring>& sources,
                           const std::wstring& destination);

} // namespace uf::core
