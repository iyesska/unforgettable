#include "test_framework.h"

#include "core/filesystem/directory_listing.h"
#include "core/filesystem/file_entry.h"

#include <string>
#include <vector>

using namespace uf::core;
namespace {

FileEntry file(std::wstring name, std::uint64_t size, std::uint64_t date) {
    FileEntry entry;
    entry.name = std::move(name);
    entry.size = size;
    entry.last_write_ticks = date;
    return entry;
}

FileEntry folder(std::wstring name, std::uint64_t date = 100) {
    FileEntry entry;
    entry.name = std::move(name);
    entry.is_directory = true;
    entry.attributes = FILE_ATTRIBUTE_DIRECTORY;
    entry.last_write_ticks = date;
    return entry;
}

std::vector<FileEntry> sample_entries() {
    return {
        file(L"file10.txt", 10, 10),
        folder(L"folderB", 30),
        file(L"file2.txt", 2, 20),
        folder(L"folderA", 40),
        file(L"file1.bin", 1, 50),
    };
}

} // namespace

UF_TEST(name_sort_is_natural_and_folders_first) {
    const auto entries = sample_entries();
    SortSpec sort;
    const auto order = build_sorted_order(entries, sort);
    UF_REQUIRE(order.size() == 5);
    UF_CHECK(entries[order[0]].name == L"folderA");
    UF_CHECK(entries[order[1]].name == L"folderB");
    UF_CHECK(entries[order[2]].name == L"file1.bin");
    UF_CHECK(entries[order[3]].name == L"file2.txt");
    UF_CHECK(entries[order[4]].name == L"file10.txt");
}

UF_TEST(descending_name_sort_keeps_folders_first) {
    const auto entries = sample_entries();
    SortSpec sort;
    sort.ascending = false;
    const auto order = build_sorted_order(entries, sort);
    UF_REQUIRE(order.size() == 5);
    UF_CHECK(entries[order[0]].name == L"folderB");
    UF_CHECK(entries[order[1]].name == L"folderA");
    UF_CHECK(entries[order[2]].name == L"file10.txt");
    UF_CHECK(entries[order[3]].name == L"file2.txt");
    UF_CHECK(entries[order[4]].name == L"file1.bin");
}

UF_TEST(size_sort) {
    const auto entries = sample_entries();
    SortSpec sort;
    sort.key = SortKey::Size;
    const auto order = build_sorted_order(entries, sort);
    UF_CHECK(entries[order[0]].is_directory);
    UF_CHECK(entries[order[1]].is_directory);
    UF_CHECK(entries[order[2]].size == 1);
    UF_CHECK(entries[order[3]].size == 2);
    UF_CHECK(entries[order[4]].size == 10);
}

UF_TEST(date_sort) {
    const auto entries = sample_entries();
    SortSpec sort;
    sort.key = SortKey::DateModified;
    sort.ascending = false;
    sort.folders_first = false;
    const auto order = build_sorted_order(entries, sort);
    UF_CHECK(entries[order[0]].last_write_ticks == 50);
    UF_CHECK(entries[order[4]].last_write_ticks == 10);
}

UF_TEST(type_sort_groups_equal_extensions) {
    const auto entries = sample_entries();
    SortSpec sort;
    sort.key = SortKey::Type;
    sort.folders_first = false;
    const auto order = build_sorted_order(entries, sort);
    UF_REQUIRE(order.size() == 5);
    // "PNG/TXT" labels: BIN file, TXT files, File folders... all names begin with f.
    UF_CHECK(entries[order[0]].name == L"file1.bin");
}

UF_TEST(listing_statistics_are_exact) {
    auto listing = make_listing(L"C:\\Test", sample_entries(), SortSpec{});
    UF_CHECK(listing->folder_count == 2);
    UF_CHECK(listing->file_count == 3);
    UF_CHECK(listing->total_file_bytes == 13);
    UF_CHECK(listing->size() == 5);
    UF_CHECK(listing->path == L"C:\\Test");
}

UF_TEST(resort_shares_entry_storage) {
    auto listing = make_listing(L"C:\\Test", sample_entries(), SortSpec{});
    SortSpec sort;
    sort.key = SortKey::Size;
    sort.ascending = false;
    auto sorted = resort_listing(*listing, sort);
    UF_CHECK(sorted->entries.get() == listing->entries.get());
    UF_CHECK(sorted->order != listing->order);
    UF_CHECK(sorted->file_count == listing->file_count);
}

UF_TEST(file_type_labels) {
    UF_CHECK(file_type_label(L"photo.PNG", false) == L"PNG image");
    UF_CHECK(file_type_label(L"archive.zip", false) == L"ZIP archive");
    UF_CHECK(file_type_label(L"unknown.ufcustom", false) == L"UFCUSTOM file");
    UF_CHECK(file_type_label(L"README", false) == L"File");
    UF_CHECK(file_type_label(L"Folder", true) == L"Folder");
}

UF_TEST(file_entry_extension_lower) {
    FileEntry entry;
    entry.name = L"Report.Final.PDF";
    UF_CHECK(entry.extension_lower() == L"pdf");
    entry.name = L".gitignore";
    UF_CHECK(entry.extension_lower().empty());
    entry.name = L"no extension";
    UF_CHECK(entry.extension_lower().empty());
}

UF_TEST(file_entry_attributes) {
    FileEntry entry;
    entry.attributes = FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_READONLY;
    UF_CHECK(entry.is_hidden());
    UF_CHECK(entry.is_read_only());
    UF_CHECK(!entry.is_system());
    UF_CHECK(!entry.is_reparse_point());
}
