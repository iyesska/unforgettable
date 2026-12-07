#pragma once

#include "core/filesystem/file_entry.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace uf::core {

enum class SortKey {
    Name,
    Type,
    Size,
    DateModified,
};

struct SortSpec {
    SortKey key = SortKey::Name;
    bool ascending = true;
    bool folders_first = true;

    [[nodiscard]] bool operator==(const SortSpec&) const = default;
};

std::wstring_view sort_key_id(SortKey key);
bool sort_key_from_id(std::wstring_view id, SortKey& out);

struct DirectoryListing {
    std::wstring path;
    std::shared_ptr<const std::vector<FileEntry>> entries;
    std::vector<std::uint32_t> order;
    SortSpec sort;
    std::size_t folder_count = 0;
    std::size_t file_count = 0;
    std::uint64_t total_file_bytes = 0;
    bool canceled = false;
    std::wstring error;
    std::uint64_t elapsed_microseconds = 0;

    [[nodiscard]] const FileEntry& at(std::size_t row) const;
    [[nodiscard]] std::size_t size() const noexcept;
};

/// Builds the display order as indices into entries. Directories group first when
/// requested; name comparisons use Explorer's natural sort.
std::vector<std::uint32_t> build_sorted_order(const std::vector<FileEntry>& entries,
                                              const SortSpec& sort);

std::shared_ptr<const DirectoryListing> make_listing(std::wstring path,
                                                     std::vector<FileEntry> entries,
                                                     SortSpec sort,
                                                     std::wstring error = {});

/// Reuses the entry storage and statistics of a listing and only rebuilds the order.
std::shared_ptr<const DirectoryListing> resort_listing(const DirectoryListing& listing,
                                                       SortSpec sort);

} // namespace uf::core
