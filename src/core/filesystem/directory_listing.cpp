#include "core/filesystem/directory_listing.h"

#include <windows.h>
#include <shlwapi.h>

#include <algorithm>
#include <numeric>

namespace uf::core {
namespace {

int natural_name_compare(const std::wstring& left, const std::wstring& right) {
    const int logical = StrCmpLogicalW(left.c_str(), right.c_str());
    if (logical < 0) {
        return -1;
    }
    if (logical > 0) {
        return 1;
    }
    const int ordinal = CompareStringOrdinal(left.c_str(), static_cast<int>(left.size()),
                                             right.c_str(), static_cast<int>(right.size()), TRUE);
    if (ordinal == CSTR_LESS_THAN) {
        return -1;
    }
    if (ordinal == CSTR_GREATER_THAN) {
        return 1;
    }
    return 0;
}

int compare_u64(std::uint64_t left, std::uint64_t right) {
    if (left < right) {
        return -1;
    }
    if (left > right) {
        return 1;
    }
    return 0;
}

int primary_compare(const FileEntry& left, const FileEntry& right, SortKey key) {
    switch (key) {
    case SortKey::Name:
        return natural_name_compare(left.name, right.name);
    case SortKey::Type: {
        const std::wstring left_type = left.type_label();
        const std::wstring right_type = right.type_label();
        const int result = natural_name_compare(left_type, right_type);
        if (result != 0) {
            return result;
        }
        return natural_name_compare(left.name, right.name);
    }
    case SortKey::Size: {
        const int result = compare_u64(left.size, right.size);
        if (result != 0) {
            return result;
        }
        return natural_name_compare(left.name, right.name);
    }
    case SortKey::DateModified: {
        const int result = compare_u64(left.last_write_ticks, right.last_write_ticks);
        if (result != 0) {
            return result;
        }
        return natural_name_compare(left.name, right.name);
    }
    }
    return 0;
}

} // namespace

std::wstring_view sort_key_id(SortKey key) {
    switch (key) {
    case SortKey::Name:
        return L"name";
    case SortKey::Type:
        return L"type";
    case SortKey::Size:
        return L"size";
    case SortKey::DateModified:
        return L"date";
    }
    return L"name";
}

bool sort_key_from_id(std::wstring_view id, SortKey& out) {
    if (id == L"name") {
        out = SortKey::Name;
        return true;
    }
    if (id == L"type") {
        out = SortKey::Type;
        return true;
    }
    if (id == L"size") {
        out = SortKey::Size;
        return true;
    }
    if (id == L"date") {
        out = SortKey::DateModified;
        return true;
    }
    return false;
}

const FileEntry& DirectoryListing::at(std::size_t row) const {
    return entries->at(order.at(row));
}

std::size_t DirectoryListing::size() const noexcept {
    return order.size();
}

std::vector<std::uint32_t> build_sorted_order(const std::vector<FileEntry>& entries,
                                              const SortSpec& sort) {
    std::vector<std::uint32_t> order(entries.size());
    std::iota(order.begin(), order.end(), 0U);

    std::sort(order.begin(), order.end(), [&](std::uint32_t left_index, std::uint32_t right_index) {
        const FileEntry& left = entries[left_index];
        const FileEntry& right = entries[right_index];

        if (sort.folders_first && left.is_directory != right.is_directory) {
            return left.is_directory;
        }

        const int result = primary_compare(left, right, sort.key);
        if (result == 0) {
            return natural_name_compare(left.name, right.name) < 0;
        }
        return sort.ascending ? result < 0 : result > 0;
    });

    return order;
}

std::shared_ptr<const DirectoryListing> make_listing(std::wstring path,
                                                     std::vector<FileEntry> entries,
                                                     SortSpec sort,
                                                     std::wstring error) {
    auto listing = std::make_shared<DirectoryListing>();
    listing->path = std::move(path);
    listing->sort = sort;
    listing->error = std::move(error);

    for (const FileEntry& entry : entries) {
        if (entry.is_directory) {
            ++listing->folder_count;
        } else {
            ++listing->file_count;
            listing->total_file_bytes += entry.size;
        }
    }

    listing->order = build_sorted_order(entries, sort);
    listing->entries = std::make_shared<const std::vector<FileEntry>>(std::move(entries));
    return listing;
}

std::shared_ptr<const DirectoryListing> resort_listing(const DirectoryListing& listing,
                                                       SortSpec sort) {
    auto sorted = std::make_shared<DirectoryListing>();
    sorted->path = listing.path;
    sorted->entries = listing.entries;
    sorted->sort = sort;
    sorted->folder_count = listing.folder_count;
    sorted->file_count = listing.file_count;
    sorted->total_file_bytes = listing.total_file_bytes;
    sorted->canceled = listing.canceled;
    sorted->error = listing.error;
    sorted->elapsed_microseconds = listing.elapsed_microseconds;
    if (sorted->entries) {
        sorted->order = build_sorted_order(*sorted->entries, sort);
    }
    return sorted;
}

} // namespace uf::core
