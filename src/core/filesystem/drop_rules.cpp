#include "core/filesystem/drop_rules.h"

#include "core/filesystem/path_utils.h"

#include <algorithm>

namespace uf::core {

std::vector<std::wstring> filter_drop_sources(const std::vector<std::wstring>& sources,
                                              const std::wstring& destination,
                                              bool allow_same_folder) {
    std::vector<std::wstring> accepted;
    if (destination.empty()) {
        return accepted;
    }

    accepted.reserve(sources.size());
    for (const std::wstring& raw : sources) {
        const std::wstring source = normalize_path(raw);
        if (source.empty()) {
            continue;
        }
        if (paths_equal(source, destination) || path_is_within(destination, source)) {
            return {};
        }
        if (!allow_same_folder && paths_equal(parent_path(source), destination)) {
            continue;
        }

        const bool duplicate =
            std::ranges::any_of(accepted, [&](const std::wstring& existing) {
                return paths_equal(existing, source);
            });
        if (!duplicate) {
            accepted.push_back(source);
        }
    }
    return accepted;
}

bool drop_defaults_to_move(const std::vector<std::wstring>& sources,
                           const std::wstring& destination) {
    if (destination.empty()) {
        return false;
    }
    const std::wstring destination_volume = volume_root_for_path(destination);
    if (destination_volume.empty()) {
        return false;
    }

    bool has_source = false;
    for (const std::wstring& raw : sources) {
        const std::wstring source = normalize_path(raw);
        if (source.empty()) {
            continue;
        }
        has_source = true;
        if (!paths_equal(volume_root_for_path(source), destination_volume)) {
            return false;
        }
    }
    return has_source;
}

} // namespace uf::core
