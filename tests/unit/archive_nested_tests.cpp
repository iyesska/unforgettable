#include "test_framework.h"
#include "test_helpers.h"

#include "platform/windows/archive.h"
#include "platform/windows/zip_archive.h"

#include <objbase.h>

#include <cstdint>
#include <string>
#include <vector>

using namespace uf::platform;
using uf::test::TempDirectory;

namespace {

struct TestEntry {
    std::string name;
    std::string data;
    bool directory = false;
    std::uint16_t method = 0;
    std::string compressed;
};

void append_u16(std::string& out, std::uint16_t value) {
    out.push_back(static_cast<char>(value & 0xFF));
    out.push_back(static_cast<char>((value >> 8) & 0xFF));
}

void append_u32(std::string& out, std::uint32_t value) {
    out.push_back(static_cast<char>(value & 0xFF));
    out.push_back(static_cast<char>((value >> 8) & 0xFF));
    out.push_back(static_cast<char>((value >> 16) & 0xFF));
    out.push_back(static_cast<char>((value >> 24) & 0xFF));
}

/// Wraps bytes in a single final stored DEFLATE block, producing a valid raw
/// DEFLATE stream without needing a compressor in the test.
std::string deflate_stored(const std::string& data) {
    std::string out;
    out.push_back(static_cast<char>(0x01));
    const std::uint16_t length = static_cast<std::uint16_t>(data.size());
    append_u16(out, length);
    append_u16(out, static_cast<std::uint16_t>(~length));
    out += data;
    return out;
}

/// Builds a stored-only ZIP archive; the reader doesn't verify CRCs.
std::string make_zip(const std::vector<TestEntry>& entries) {
    struct CentralRecord {
        std::uint32_t offset = 0;
        std::uint32_t size = 0;
        std::uint32_t compressed_size = 0;
        std::uint16_t method = 0;
        std::string name;
        bool directory = false;
    };

    std::string out;
    std::vector<CentralRecord> central;
    for (const TestEntry& entry : entries) {
        const std::string& payload = entry.method == 8 ? entry.compressed : entry.data;
        CentralRecord record;
        record.offset = static_cast<std::uint32_t>(out.size());
        record.size = static_cast<std::uint32_t>(entry.data.size());
        record.compressed_size = static_cast<std::uint32_t>(payload.size());
        record.method = entry.method;
        record.name = entry.name;
        record.directory = entry.directory;

        append_u32(out, 0x04034b50);
        append_u16(out, 20);
        append_u16(out, 0x0800);
        append_u16(out, entry.method);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u32(out, 0);
        append_u32(out, static_cast<std::uint32_t>(payload.size()));
        append_u32(out, record.size);
        append_u16(out, static_cast<std::uint16_t>(entry.name.size()));
        append_u16(out, 0);
        out += entry.name;
        out += payload;
        central.push_back(std::move(record));
    }

    const std::uint32_t central_offset = static_cast<std::uint32_t>(out.size());
    for (const CentralRecord& record : central) {
        append_u32(out, 0x02014b50);
        append_u16(out, 20);
        append_u16(out, 20);
        append_u16(out, 0x0800);
        append_u16(out, record.method);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u32(out, 0);
        append_u32(out, record.compressed_size);
        append_u32(out, record.size);
        append_u16(out, static_cast<std::uint16_t>(record.name.size()));
        append_u16(out, 0);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u32(out, record.directory ? 0x10U : 0U);
        append_u32(out, record.offset);
        out += record.name;
    }

    const std::uint32_t central_size = static_cast<std::uint32_t>(out.size()) - central_offset;
    append_u32(out, 0x06054b50);
    append_u16(out, 0);
    append_u16(out, 0);
    append_u16(out, static_cast<std::uint16_t>(central.size()));
    append_u16(out, static_cast<std::uint16_t>(central.size()));
    append_u32(out, central_size);
    append_u32(out, central_offset);
    append_u16(out, 0);
    return out;
}

std::string deflated_note() {
    static const unsigned char kDeflated[] = {
        0x4b, 0x49, 0x4d, 0xcb, 0x49, 0x2c, 0x49, 0x4d, 0x51, 0x48, 0xce, 0xcf, 0x2b,
        0x49, 0xcd, 0x2b, 0x51, 0x28, 0xc9, 0x48, 0x2c, 0x51, 0x28, 0x4a, 0x2d, 0x48,
        0x4d, 0x2c, 0x29, 0xb6, 0x52, 0x48, 0x4c, 0x4a, 0xc6, 0x8a, 0x00,
    };
    return std::string(reinterpret_cast<const char*>(kDeflated), sizeof(kDeflated));
}

std::vector<std::string> entry_names(const std::vector<uf::core::FileEntry>& entries) {
    std::vector<std::string> names;
    for (const uf::core::FileEntry& entry : entries) {
        std::string name;
        name.reserve(entry.name.size());
        for (const wchar_t character : entry.name) {
            name.push_back(static_cast<char>(character));
        }
        names.push_back(std::move(name));
    }
    return names;
}

std::string read_entry(const std::wstring& path) {
    std::vector<std::uint8_t> bytes;
    if (!read_archive_bytes(path, 1024U * 1024U, bytes)) {
        return {};
    }
    return std::string(bytes.begin(), bytes.end());
}

std::string read_file(const std::wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return {};
    }
    LARGE_INTEGER size{};
    GetFileSizeEx(file, &size);
    std::string bytes(static_cast<std::size_t>(size.QuadPart), '\0');
    DWORD read = 0;
    const BOOL ok = bytes.empty() ||
                    ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr);
    CloseHandle(file);
    if (ok == FALSE) {
        return {};
    }
    bytes.resize(read);
    return bytes;
}

struct NestedArchive {
    TempDirectory temp;
    std::wstring outer;

    NestedArchive() {
        const std::string inner = make_zip({ { "inside.txt", "nested content" },
                                             { "packed.txt",
                                               "deflated content that repeats: abcabcabcabcabcabcabcabc",
                                               false, 8, deflated_note() },
                                             { "deep/", {}, true },
                                             { "deep/leaf.txt", "leaf" } });
        const std::string outer_bytes = make_zip({ { "a.txt", "alpha" },
                                                   { "folder/", {}, true },
                                                   { "folder/b.txt", "beta" },
                                                   { "folder.zip/", {}, true },
                                                   { "folder.zip/note.txt", "note" },
                                                   { "inner.zip", inner },
                                                   { "packed.zip", inner, false, 8,
                                                     deflate_stored(inner) } });
        temp.write_file(L"outer.zip", outer_bytes);
        outer = temp.child(L"outer.zip");
    }
};

} // namespace

UF_TEST(archive_enumerates_zip_root) {
    NestedArchive fixture;
    std::vector<uf::core::FileEntry> entries;
    std::wstring error;
    UF_REQUIRE(enumerate_archive(fixture.outer, entries, error));
    UF_CHECK(entry_names(entries) ==
             std::vector<std::string>({ "a.txt", "folder", "folder.zip", "inner.zip",
                                        "packed.zip" }));
    UF_CHECK(!entries[0].is_directory);
    UF_CHECK(entries[1].is_directory);
    UF_CHECK(entries[2].is_directory);
    UF_CHECK(!entries[3].is_directory);
    UF_CHECK(entries[3].size > 0);
}

UF_TEST(archive_enumerates_a_deflated_nested_zip) {
    NestedArchive fixture;
    std::vector<uf::core::FileEntry> entries;
    std::wstring error;
    UF_REQUIRE(enumerate_archive(fixture.outer + L"\\packed.zip", entries, error));
    UF_CHECK(entry_names(entries) ==
             std::vector<std::string>({ "deep", "inside.txt", "packed.txt" }));
    UF_CHECK(entries[0].is_directory);
    UF_CHECK(!entries[1].is_directory);
    UF_CHECK(entries[1].size == 14);
}

UF_TEST(archive_reads_an_entry_from_a_deflated_nested_zip) {
    NestedArchive fixture;
    UF_CHECK(read_entry(fixture.outer + L"\\packed.zip\\inside.txt") == "nested content");
    UF_CHECK(read_entry(fixture.outer + L"\\packed.zip\\packed.txt") ==
             "deflated content that repeats: abcabcabcabcabcabcabcabc");
}

UF_TEST(archive_enumerates_nested_zip_root) {
    NestedArchive fixture;
    std::vector<uf::core::FileEntry> entries;
    std::wstring error;
    UF_REQUIRE(enumerate_archive(fixture.outer + L"\\inner.zip", entries, error));
    UF_CHECK(entry_names(entries) ==
             std::vector<std::string>({ "deep", "inside.txt", "packed.txt" }));
    UF_CHECK(entries[0].is_directory);
    UF_CHECK(!entries[1].is_directory);
    UF_CHECK(entries[1].size == 14);
}

UF_TEST(archive_enumerates_folder_in_nested_zip) {
    NestedArchive fixture;
    std::vector<uf::core::FileEntry> entries;
    std::wstring error;
    UF_REQUIRE(enumerate_archive(fixture.outer + L"\\inner.zip\\deep", entries, error));
    UF_CHECK(entry_names(entries) == std::vector<std::string>({ "leaf.txt" }));
}

UF_TEST(archive_reads_nested_entry) {
    NestedArchive fixture;
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\inside.txt") == "nested content");
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\packed.txt") ==
             "deflated content that repeats: abcabcabcabcabcabcabcabc");
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\deep\\leaf.txt") == "leaf");
    UF_CHECK(read_entry(fixture.outer + L"\\a.txt") == "alpha");
}

UF_TEST(archive_detects_nested_paths) {
    NestedArchive fixture;
    UF_CHECK(!is_nested_archive_path(fixture.outer + L"\\a.txt"));
    UF_CHECK(!is_nested_archive_path(fixture.outer + L"\\inner.zip"));
    UF_CHECK(is_nested_archive_path(fixture.outer + L"\\inner.zip\\inside.txt"));
    UF_CHECK(is_nested_archive_path(fixture.outer + L"\\inner.zip\\deep"));
    UF_CHECK(!is_nested_archive_path(fixture.outer + L"\\folder.zip\\note.txt"));
}

UF_TEST(archive_treats_zip_named_folders_as_folders) {
    NestedArchive fixture;
    std::vector<uf::core::FileEntry> entries;
    std::wstring error;
    UF_REQUIRE(enumerate_archive(fixture.outer + L"\\folder.zip", entries, error));
    UF_CHECK(entry_names(entries) == std::vector<std::string>({ "note.txt" }));
    UF_CHECK(read_entry(fixture.outer + L"\\folder.zip\\note.txt") == "note");
}

UF_TEST(archive_extracts_nested_file_and_folder) {
    NestedArchive fixture;
    TempDirectory output;
    const std::wstring destination = output.child(L"out");
    UF_REQUIRE(output.make_directory(L"out"));

    std::wstring error;
    const std::vector<std::wstring> items = { fixture.outer + L"\\inner.zip\\inside.txt",
                                              fixture.outer + L"\\inner.zip\\deep" };
    UF_REQUIRE(extract_nested_archive_items(items, destination, error) == S_OK);
    UF_CHECK(read_file(destination + L"\\inside.txt") == "nested content");
    UF_CHECK(read_file(destination + L"\\deep\\leaf.txt") == "leaf");
}

UF_TEST(archive_extracts_nested_archive_contents) {
    NestedArchive fixture;
    TempDirectory output;
    const std::wstring destination = output.child(L"out");
    UF_REQUIRE(output.make_directory(L"out"));

    std::wstring error;
    UF_REQUIRE(extract_nested_archive(fixture.outer + L"\\inner.zip", destination, error) ==
               S_OK);
    UF_CHECK(read_file(destination + L"\\inside.txt") == "nested content");
    UF_CHECK(read_file(destination + L"\\packed.txt") ==
             "deflated content that repeats: abcabcabcabcabcabcabcabc");
    UF_CHECK(read_file(destination + L"\\deep\\leaf.txt") == "leaf");
}

UF_TEST(archive_extracts_a_subfolder_contents) {
    NestedArchive fixture;
    TempDirectory output;
    const std::wstring destination = output.child(L"out");
    UF_REQUIRE(output.make_directory(L"out"));

    std::wstring error;
    UF_REQUIRE(extract_nested_archive(fixture.outer + L"\\inner.zip\\deep", destination,
                                      error) == S_OK);
    UF_CHECK(read_file(destination + L"\\leaf.txt") == "leaf");
    UF_CHECK(GetFileAttributesW((destination + L"\\deep").c_str()) ==
             INVALID_FILE_ATTRIBUTES);
}

UF_TEST(archive_extracts_an_empty_stored_entry) {
    TempDirectory temp;
    UF_REQUIRE(temp.write_file(L"seed.zip", make_zip({ { "empty.bin", "" } })));
    TempDirectory output;
    const std::wstring destination = output.child(L"out");
    UF_REQUIRE(output.make_directory(L"out"));

    std::wstring error;
    UF_REQUIRE(extract_nested_archive_items({ temp.child(L"seed.zip") + L"\\empty.bin" },
                                            destination, error) == S_OK);
    UF_CHECK(GetFileAttributesW((destination + L"\\empty.bin").c_str()) !=
             INVALID_FILE_ATTRIBUTES);
    UF_CHECK(read_file(destination + L"\\empty.bin").empty());
}

UF_TEST(archive_extract_rejects_existing_items) {
    NestedArchive fixture;
    TempDirectory output;
    const std::wstring destination = output.child(L"out");
    UF_REQUIRE(output.make_directory(L"out"));

    std::wstring error;
    const std::vector<std::wstring> items = { fixture.outer + L"\\inner.zip\\inside.txt" };
    UF_REQUIRE(extract_nested_archive_items(items, destination, error) == S_OK);
    error.clear();
    UF_CHECK(FAILED(extract_nested_archive_items(items, destination, error)));
    UF_CHECK(!error.empty());
}

UF_TEST(archive_renames_nested_entry) {
    NestedArchive fixture;
    std::wstring error;
    UF_REQUIRE(archive_rename_item(fixture.outer + L"\\inner.zip\\inside.txt",
                                   L"renamed.txt", error) == S_OK);
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\renamed.txt") == "nested content");
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\inside.txt").empty());
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\deep\\leaf.txt") == "leaf");
}

UF_TEST(archive_renames_nested_folder) {
    NestedArchive fixture;
    std::wstring error;
    UF_REQUIRE(archive_rename_item(fixture.outer + L"\\inner.zip\\deep", L"deeper", error) ==
               S_OK);
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\deeper\\leaf.txt") == "leaf");
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\deep\\leaf.txt").empty());
}

UF_TEST(archive_deletes_nested_entry) {
    NestedArchive fixture;
    std::wstring error;
    UF_REQUIRE(archive_delete_items({ fixture.outer + L"\\inner.zip\\packed.txt" }, error) ==
               S_OK);
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\packed.txt").empty());
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\inside.txt") == "nested content");
}

UF_TEST(archive_deletes_nested_folder) {
    NestedArchive fixture;
    std::wstring error;
    UF_REQUIRE(archive_delete_items({ fixture.outer + L"\\inner.zip\\deep" }, error) == S_OK);
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\deep\\leaf.txt").empty());
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\inside.txt") == "nested content");
}

UF_TEST(archive_pastes_into_nested_folder) {
    NestedArchive fixture;
    TempDirectory source;
    UF_REQUIRE(source.write_file(L"dropped.txt", "dropped"));
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED |
                                                    COINIT_DISABLE_OLE1DDE);
    std::wstring error;
    const HRESULT result =
        archive_paste_items(fixture.outer + L"\\inner.zip\\deep",
                            { source.child(L"dropped.txt") }, error);
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
    UF_REQUIRE(result == S_OK);
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\deep\\dropped.txt") == "dropped");
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\inside.txt") == "nested content");
}

UF_TEST(archive_creates_empty_zip) {
    TempDirectory temp;
    const std::wstring path = temp.child(L"empty.zip");
    UF_REQUIRE(create_empty_zip(path) == S_OK);

    std::vector<uf::core::FileEntry> entries;
    std::wstring error;
    UF_REQUIRE(enumerate_archive(path, entries, error));
    UF_CHECK(entries.empty());
}

UF_TEST(archive_creates_zip_from_files_and_folders) {
    TempDirectory temp;
    UF_REQUIRE(temp.write_file(L"one.txt", "one"));
    UF_REQUIRE(temp.make_directory(L"folder"));
    UF_REQUIRE(temp.write_file(L"folder\\two.txt", "two"));

    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED |
                                                    COINIT_DISABLE_OLE1DDE);
    std::wstring error;
    const HRESULT result =
        create_zip_from_items(temp.child(L"created.zip"),
                              { temp.child(L"one.txt"), temp.child(L"folder") }, error);
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
    UF_REQUIRE(result == S_OK);
    UF_CHECK(read_entry(temp.child(L"created.zip") + L"\\one.txt") == "one");
    UF_CHECK(read_entry(temp.child(L"created.zip") + L"\\folder\\two.txt") == "two");
}

UF_TEST(archive_create_rejects_existing_archive) {
    TempDirectory temp;
    UF_REQUIRE(temp.write_file(L"existing.zip", "not a zip"));
    UF_REQUIRE(temp.write_file(L"one.txt", "one"));

    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED |
                                                    COINIT_DISABLE_OLE1DDE);
    std::wstring error;
    const HRESULT result =
        create_zip_from_items(temp.child(L"existing.zip"), { temp.child(L"one.txt") }, error);
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
    UF_CHECK(FAILED(result));
    UF_CHECK(!error.empty());
    UF_CHECK(read_file(temp.child(L"existing.zip")) == "not a zip");
}

UF_TEST(archive_replaces_file_contents_at_the_root) {
    TempDirectory temp;
    UF_REQUIRE(temp.write_file(L"note.txt", "first"));
    UF_REQUIRE(temp.make_directory(L"folder"));
    UF_REQUIRE(temp.write_file(L"folder\\other.txt", "other"));

    const std::wstring archive = temp.child(L"edited.zip");
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED |
                                                    COINIT_DISABLE_OLE1DDE);
    std::wstring error;
    const HRESULT created =
        create_zip_from_items(archive, { temp.child(L"note.txt"), temp.child(L"folder") }, error);
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
    UF_REQUIRE(created == S_OK);
    UF_REQUIRE(temp.write_file(L"note.txt", "second version"));

    error.clear();
    UF_REQUIRE(archive_update_item_content(archive + L"\\note.txt", temp.child(L"note.txt"),
                                           error) == S_OK);
    UF_CHECK(read_entry(archive + L"\\note.txt") == "second version");
    UF_CHECK(read_entry(archive + L"\\folder\\other.txt") == "other");
}

UF_TEST(archive_replaces_file_contents_inside_nested_archive) {
    NestedArchive fixture;
    TempDirectory source;
    UF_REQUIRE(source.write_file(L"leaf.txt", "updated leaf"));

    std::wstring error;
    UF_REQUIRE(archive_update_item_content(fixture.outer + L"\\inner.zip\\deep\\leaf.txt",
                                           source.child(L"leaf.txt"), error) == S_OK);
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\deep\\leaf.txt") == "updated leaf");
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\inside.txt") == "nested content");
    UF_CHECK(read_entry(fixture.outer + L"\\a.txt") == "alpha");
}

UF_TEST(archive_update_rejects_missing_entry) {
    NestedArchive fixture;
    TempDirectory source;
    UF_REQUIRE(source.write_file(L"leaf.txt", "updated leaf"));

    std::wstring error;
    UF_CHECK(FAILED(archive_update_item_content(fixture.outer + L"\\inner.zip\\missing.txt",
                                                source.child(L"leaf.txt"), error)));
    UF_CHECK(!error.empty());
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\deep\\leaf.txt") == "leaf");
}

UF_TEST(archive_creates_folders_and_text_files) {
    TempDirectory temp;
    UF_REQUIRE(temp.write_file(L"seed.zip", make_zip({ { "seed.txt", "x" } })));
    const std::wstring archive = temp.child(L"seed.zip");

    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED |
                                                    COINIT_DISABLE_OLE1DDE);
    std::wstring error;
    const HRESULT folder = archive_create_item(archive, L"New folder", true, error);
    const HRESULT file = archive_create_item(archive, L"New text document.txt", false, error);
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
    UF_REQUIRE(folder == S_OK);
    UF_REQUIRE(file == S_OK);

    std::vector<uf::core::FileEntry> entries;
    UF_REQUIRE(enumerate_archive(archive + L"\\New folder", entries, error));
    UF_CHECK(entries.empty());
    UF_CHECK(read_entry(archive + L"\\New text document.txt").empty());
    UF_CHECK(read_entry(archive + L"\\seed.txt") == "x");
}

UF_TEST(archive_creates_items_inside_nested_archives) {
    NestedArchive fixture;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED |
                                                    COINIT_DISABLE_OLE1DDE);
    std::wstring error;
    const HRESULT folder =
        archive_create_item(fixture.outer + L"\\inner.zip", L"New folder", true, error);
    const HRESULT file = archive_create_item(
        fixture.outer + L"\\inner.zip\\deep", L"New text document.txt", false, error);
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
    UF_REQUIRE(folder == S_OK);
    UF_REQUIRE(file == S_OK);
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\deep\\New text document.txt").empty());
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\inside.txt") == "nested content");
}

UF_TEST(archive_create_item_rejects_existing_name) {
    NestedArchive fixture;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED |
                                                    COINIT_DISABLE_OLE1DDE);
    std::wstring error;
    const HRESULT result =
        archive_create_item(fixture.outer + L"\\inner.zip", L"inside.txt", false, error);
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
    UF_CHECK(FAILED(result));
    UF_CHECK(!error.empty());
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\inside.txt") == "nested content");
}

UF_TEST(archive_create_item_rejects_existing_folder) {
    NestedArchive fixture;
    std::wstring error;
    UF_CHECK(FAILED(archive_create_item(fixture.outer + L"\\inner.zip", L"deep", true, error)));
    UF_CHECK(!error.empty());
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\deep\\leaf.txt") == "leaf");
}

UF_TEST(archive_adds_a_file_with_content) {
    TempDirectory temp;
    UF_REQUIRE(temp.write_file(L"seed.zip", make_zip({ { "a.txt", "alpha" } })));
    UF_REQUIRE(temp.write_file(L"payload.bin", "payload"));

    const std::wstring archive = temp.child(L"seed.zip");
    UF_REQUIRE(add_zip_entry(archive, L"docs/payload.bin", temp.child(L"payload.bin"), false) ==
               S_OK);
    UF_CHECK(read_entry(archive + L"\\docs\\payload.bin") == "payload");
    UF_CHECK(read_entry(archive + L"\\a.txt") == "alpha");
    UF_CHECK(add_zip_entry(archive, L"docs/payload.bin", temp.child(L"payload.bin"), false) ==
             HRESULT_FROM_WIN32(ERROR_FILE_EXISTS));
}

UF_TEST(archive_compresses_files_into_new_zip) {
    NestedArchive fixture;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED |
                                                    COINIT_DISABLE_OLE1DDE);
    std::wstring error;
    const HRESULT result = archive_compress_items(
        fixture.outer + L"\\inner.zip", { fixture.outer + L"\\inner.zip\\inside.txt" },
        L"Bundle.zip", error);
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
    UF_REQUIRE(result == S_OK);
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\Bundle.zip\\inside.txt") ==
             "nested content");

    const HRESULT duplicate = archive_compress_items(
        fixture.outer + L"\\inner.zip", { fixture.outer + L"\\inner.zip\\inside.txt" },
        L"Bundle.zip", error);
    UF_CHECK(duplicate == HRESULT_FROM_WIN32(ERROR_FILE_EXISTS));
    UF_CHECK(!error.empty());
}

UF_TEST(archive_compresses_folders_into_new_zip) {
    NestedArchive fixture;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED |
                                                    COINIT_DISABLE_OLE1DDE);
    std::wstring error;
    const HRESULT result = archive_compress_items(
        fixture.outer + L"\\inner.zip", { fixture.outer + L"\\inner.zip\\deep" },
        L"Deep.zip", error);
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
    UF_REQUIRE(result == S_OK);
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\Deep.zip\\deep\\leaf.txt") == "leaf");
    UF_CHECK(read_entry(fixture.outer + L"\\inner.zip\\inside.txt") == "nested content");
}
