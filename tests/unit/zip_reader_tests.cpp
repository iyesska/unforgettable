#include "platform/windows/zip_reader.h"

#include "test_framework.h"
#include "test_helpers.h"

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

using uf::test::TempDirectory;

namespace {

struct TestEntry {
    std::string name;
    std::string data;
    std::string compressed;
    std::uint16_t method = 0;
    std::uint16_t flags = 0;
    bool directory = false;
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

void append_u64(std::string& out, std::uint64_t value) {
    append_u32(out, static_cast<std::uint32_t>(value & 0xFFFFFFFFULL));
    append_u32(out, static_cast<std::uint32_t>(value >> 32));
}

std::string deflated_note_fixture() {
    static const unsigned char kDeflated[] = {
        0x4b, 0x49, 0x4d, 0xcb, 0x49, 0x2c, 0x49, 0x4d, 0x51, 0x48, 0xce, 0xcf, 0x2b,
        0x49, 0xcd, 0x2b, 0x51, 0x28, 0xc9, 0x48, 0x2c, 0x51, 0x28, 0x4a, 0x2d, 0x48,
        0x4d, 0x2c, 0x29, 0xb6, 0x52, 0x48, 0x4c, 0x4a, 0xc6, 0x8a, 0x00
    };
    return std::string(reinterpret_cast<const char*>(kDeflated), sizeof(kDeflated));
}

std::string make_zip(const std::vector<TestEntry>& entries, bool zip64 = false) {
    struct CentralRecord {
        std::uint32_t offset = 0;
        std::uint32_t crc = 0;
        std::uint32_t compressed_size = 0;
        std::uint32_t size = 0;
        std::string name;
        std::uint16_t method = 0;
        std::uint16_t flags = 0;
        bool directory = false;
    };

    std::string out;
    std::vector<CentralRecord> central;
    for (const TestEntry& entry : entries) {
        const std::string payload = entry.method == 8 ? entry.compressed : entry.data;
        CentralRecord record;
        record.offset = static_cast<std::uint32_t>(out.size());
        record.compressed_size = static_cast<std::uint32_t>(payload.size());
        record.size = static_cast<std::uint32_t>(entry.data.size());
        record.name = entry.name;
        record.method = entry.method;
        record.flags = entry.flags;
        record.directory = entry.directory;

        append_u32(out, 0x04034b50);
        append_u16(out, zip64 ? 45 : 20);
        append_u16(out, entry.flags);
        append_u16(out, entry.method);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u32(out, 0);
        append_u32(out, record.compressed_size);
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
        append_u16(out, zip64 ? 45 : 20);
        append_u16(out, record.flags);
        append_u16(out, record.method);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u32(out, record.crc);
        append_u32(out, record.compressed_size);
        append_u32(out, record.size);
        append_u16(out, static_cast<std::uint16_t>(record.name.size()));
        append_u16(out, zip64 ? 12 : 0);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u32(out, 0);
        append_u32(out, zip64 ? 0xFFFFFFFFU : record.offset);
        out += record.name;
        if (zip64) {
            append_u16(out, 0x0001);
            append_u16(out, 8);
            append_u64(out, record.offset);
        }
    }

    const std::uint32_t central_size = static_cast<std::uint32_t>(out.size()) - central_offset;
    if (zip64) {
        const std::uint64_t zip64_offset = out.size();
        append_u32(out, 0x06064b50);
        append_u64(out, 44);
        append_u16(out, 45);
        append_u16(out, 45);
        append_u32(out, 0);
        append_u32(out, 0);
        append_u64(out, entries.size());
        append_u64(out, entries.size());
        append_u64(out, central_size);
        append_u64(out, central_offset);
        append_u32(out, 0x07064b50);
        append_u32(out, 0);
        append_u64(out, zip64_offset);
        append_u32(out, 1);
    }

    append_u32(out, 0x06054b50);
    append_u16(out, 0);
    append_u16(out, 0);
    append_u16(out, zip64 ? 0xFFFF : static_cast<std::uint16_t>(entries.size()));
    append_u16(out, zip64 ? 0xFFFF : static_cast<std::uint16_t>(entries.size()));
    append_u32(out, zip64 ? 0xFFFFFFFFU : central_size);
    append_u32(out, zip64 ? 0xFFFFFFFFU : central_offset);
    append_u16(out, 0);
    return out;
}

std::string read_entry_bytes(const uf::platform::ZipReader& reader, const std::wstring& name) {
    std::vector<std::uint8_t> bytes;
    std::wstring error;
    if (!reader.read_path(name, bytes, 1024U * 1024U, error)) {
        return {};
    }
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

} // namespace

UF_TEST(zip_reader_lists_and_reads_stored_entries) {
    const std::string bytes = make_zip({ { "a.txt", "alpha", {}, 0, 0, false },
                                         { "folder/", "", {}, 0, 0, true },
                                         { "folder/b.txt", "beta", {}, 0, 0, false } });
    std::wstring error;
    const auto reader = uf::platform::ZipReader::open_memory(
        std::vector<std::uint8_t>(bytes.begin(), bytes.end()), error);
    UF_REQUIRE(reader != nullptr);
    UF_CHECK(reader->entries().size() == 3);
    UF_CHECK(reader->entries()[0].name == L"a.txt");
    UF_CHECK(reader->entries()[1].name == L"folder");
    UF_CHECK(reader->entries()[1].is_directory);
    UF_CHECK(reader->entries()[2].name == L"folder/b.txt");
    UF_REQUIRE(reader->find_entry(L"A.TXT") != nullptr);
    UF_CHECK(read_entry_bytes(*reader, L"a.txt") == "alpha");
    UF_CHECK(read_entry_bytes(*reader, L"FOLDER\\B.TXT") == "beta");
}

UF_TEST(zip_reader_decompresses_deflated_entries) {
    const std::string data = "deflated content that repeats: abcabcabcabcabcabcabcabc";
    const std::string compressed = deflated_note_fixture();
    const std::string bytes = make_zip({ { "note.txt", data, compressed, 8, 0, false } });
    std::wstring error;
    const auto reader = uf::platform::ZipReader::open_memory(
        std::vector<std::uint8_t>(bytes.begin(), bytes.end()), error);
    UF_REQUIRE(reader != nullptr);
    UF_CHECK(read_entry_bytes(*reader, L"note.txt") == data);
}

UF_TEST(zip_reader_streams_deflated_entries) {
    const std::string data = "deflated content that repeats: abcabcabcabcabcabcabcabc";
    const std::string compressed = deflated_note_fixture();
    const std::string bytes = make_zip({ { "note.txt", data, compressed, 8, 0, false } });
    std::wstring error;
    const auto reader = uf::platform::ZipReader::open_memory(
        std::vector<std::uint8_t>(bytes.begin(), bytes.end()), error);
    UF_REQUIRE(reader != nullptr);
    const uf::platform::ZipReaderEntry* entry = reader->find_entry(L"note.txt");
    UF_REQUIRE(entry != nullptr);

    std::string streamed;
    int calls = 0;
    UF_CHECK(reader->stream_entry(
        *entry,
        [&](const std::uint8_t* chunk, std::size_t size) {
            ++calls;
            streamed.append(reinterpret_cast<const char*>(chunk), size);
            return true;
        },
        error));
    UF_CHECK(streamed == data);
    UF_CHECK(calls > 0);

    UF_CHECK(!reader->stream_entry(
        *entry, [](const std::uint8_t*, std::size_t) { return false; }, error));
}

UF_TEST(zip_reader_reads_zip64_directory) {
    const std::string bytes =
        make_zip({ { "zip64.txt", "zip64 data", {}, 0, 0, false } }, true);
    std::wstring error;
    const auto reader = uf::platform::ZipReader::open_memory(
        std::vector<std::uint8_t>(bytes.begin(), bytes.end()), error);
    UF_REQUIRE(reader != nullptr);
    UF_REQUIRE(reader->entries().size() == 1);
    UF_CHECK(reader->entries()[0].name == L"zip64.txt");
    UF_CHECK(read_entry_bytes(*reader, L"zip64.txt") == "zip64 data");
}

UF_TEST(zip_reader_opens_nested_archive) {
    const std::string inner = make_zip({ { "inside.txt", "nested content", {}, 0, 0, false } });
    const std::string outer = make_zip({ { "inner.zip", inner, {}, 0, 0, false } });

    std::wstring error;
    const auto outer_reader = uf::platform::ZipReader::open_memory(
        std::vector<std::uint8_t>(outer.begin(), outer.end()), error);
    UF_REQUIRE(outer_reader != nullptr);

    std::vector<std::uint8_t> inner_bytes;
    UF_REQUIRE(outer_reader->read_path(L"inner.zip", inner_bytes, 1024U * 1024U, error));
    const auto inner_reader = uf::platform::ZipReader::open_memory(std::move(inner_bytes), error);
    UF_REQUIRE(inner_reader != nullptr);
    UF_CHECK(read_entry_bytes(*inner_reader, L"inside.txt") == "nested content");
}

UF_TEST(zip_reader_rejects_encrypted_entries) {
    const std::string bytes = make_zip({ { "secret.txt", "secret", {}, 0, 1, false } });
    std::wstring error;
    const auto reader = uf::platform::ZipReader::open_memory(
        std::vector<std::uint8_t>(bytes.begin(), bytes.end()), error);
    UF_REQUIRE(reader != nullptr);
    std::vector<std::uint8_t> out;
    UF_CHECK(!reader->read_path(L"secret.txt", out, 1024U, error));
    UF_CHECK(!error.empty());
}

UF_TEST(zip_reader_opens_file_on_disk) {
    TempDirectory temp;
    const std::string bytes = make_zip({ { "disk.txt", "on disk", {}, 0, 0, false } });
    UF_REQUIRE(temp.write_file(L"archive.zip", bytes));

    std::wstring error;
    const auto reader = uf::platform::ZipReader::open_file(temp.child(L"archive.zip"), error);
    UF_REQUIRE(reader != nullptr);
    UF_REQUIRE(reader->entries().size() == 1);
    UF_CHECK(read_entry_bytes(*reader, L"disk.txt") == "on disk");
}

UF_TEST(zip_reader_deletes_a_temporary_file_when_it_closes) {
    TempDirectory temp;
    const std::string bytes = make_zip({ { "temp.txt", "temporary", {}, 0, 0, false } });
    UF_REQUIRE(temp.write_file(L"temporary.zip", bytes));
    const std::wstring path = temp.child(L"temporary.zip");

    std::wstring error;
    {
        const auto reader = uf::platform::ZipReader::open_file(path, error, true);
        UF_REQUIRE(reader != nullptr);
        UF_CHECK(read_entry_bytes(*reader, L"temp.txt") == "temporary");
        UF_CHECK(std::filesystem::exists(path));
    }
    UF_CHECK(!std::filesystem::exists(path));
}

UF_TEST(zip_reader_rejects_missing_entry) {
    const std::string bytes = make_zip({ { "a.txt", "alpha", {}, 0, 0, false } });
    std::wstring error;
    const auto reader = uf::platform::ZipReader::open_memory(
        std::vector<std::uint8_t>(bytes.begin(), bytes.end()), error);
    UF_REQUIRE(reader != nullptr);
    std::vector<std::uint8_t> out;
    UF_CHECK(!reader->read_path(L"missing.txt", out, 1024U, error));
}
