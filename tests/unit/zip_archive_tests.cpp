#include "platform/windows/zip_archive.h"

#include "test_framework.h"
#include "test_helpers.h"

#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using uf::test::TempDirectory;

namespace {

struct FixtureEntry {
    std::string name;
    std::string data;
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

std::uint16_t read_u16(const std::string& bytes, std::size_t offset) {
    return static_cast<std::uint16_t>(
        static_cast<unsigned char>(bytes[offset]) |
        (static_cast<unsigned char>(bytes[offset + 1]) << 8));
}

std::uint32_t read_u32(const std::string& bytes, std::size_t offset) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[offset])) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[offset + 1])) << 8) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[offset + 2])) << 16) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[offset + 3])) << 24);
}

std::uint32_t crc32(const std::string& data) {
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const unsigned char byte : data) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
        }
    }
    return crc ^ 0xFFFFFFFFU;
}

std::string make_zip(const std::vector<FixtureEntry>& entries,
                     const std::string& comment = {}) {
    struct CentralRecord {
        std::uint32_t offset = 0;
        std::uint32_t crc = 0;
        std::uint32_t size = 0;
        std::string name;
    };

    std::string out;
    std::vector<CentralRecord> central;
    for (const FixtureEntry& entry : entries) {
        CentralRecord record;
        record.offset = static_cast<std::uint32_t>(out.size());
        record.crc = crc32(entry.data);
        record.size = static_cast<std::uint32_t>(entry.data.size());
        record.name = entry.name;

        append_u32(out, 0x04034b50);
        append_u16(out, 20);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u32(out, record.crc);
        append_u32(out, record.size);
        append_u32(out, record.size);
        append_u16(out, static_cast<std::uint16_t>(entry.name.size()));
        append_u16(out, 0);
        out += entry.name;
        out += entry.data;
        central.push_back(std::move(record));
    }

    const std::uint32_t central_offset = static_cast<std::uint32_t>(out.size());
    for (const CentralRecord& record : central) {
        append_u32(out, 0x02014b50);
        append_u16(out, 20);
        append_u16(out, 20);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u32(out, record.crc);
        append_u32(out, record.size);
        append_u32(out, record.size);
        append_u16(out, static_cast<std::uint16_t>(record.name.size()));
        append_u16(out, 0);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u32(out, 0);
        append_u32(out, record.offset);
        out += record.name;
    }

    const std::uint32_t central_size = static_cast<std::uint32_t>(out.size()) - central_offset;
    append_u32(out, 0x06054b50);
    append_u16(out, 0);
    append_u16(out, 0);
    append_u16(out, static_cast<std::uint16_t>(entries.size()));
    append_u16(out, static_cast<std::uint16_t>(entries.size()));
    append_u32(out, central_size);
    append_u32(out, central_offset);
    append_u16(out, static_cast<std::uint16_t>(comment.size()));
    out += comment;
    return out;
}

std::string read_archive(const std::wstring& path) {
    std::ifstream stream(std::filesystem::path(path), std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(stream),
                       std::istreambuf_iterator<char>());
}

struct ParsedZip {
    std::vector<std::string> names;
    std::vector<std::string> data;
};

ParsedZip parse_zip(const std::string& bytes) {
    ParsedZip parsed;
    if (bytes.size() < 22) {
        return parsed;
    }

    std::size_t eocd = std::string::npos;
    for (std::size_t index = bytes.size() - 22 + 1; index-- > 0;) {
        if (read_u32(bytes, index) == 0x06054b50) {
            eocd = index;
            break;
        }
    }
    if (eocd == std::string::npos || eocd + 22 > bytes.size()) {
        return parsed;
    }

    const std::uint16_t count = read_u16(bytes, eocd + 10);
    const std::uint32_t central_size = read_u32(bytes, eocd + 12);
    const std::uint32_t central_offset = read_u32(bytes, eocd + 16);
    if (static_cast<std::uint64_t>(central_offset) + central_size > bytes.size()) {
        return parsed;
    }

    std::size_t position = central_offset;
    for (std::uint16_t index = 0; index < count; ++index) {
        if (position + 46 > bytes.size() || read_u32(bytes, position) != 0x02014b50) {
            break;
        }
        const std::uint16_t name_size = read_u16(bytes, position + 28);
        const std::uint16_t extra_size = read_u16(bytes, position + 30);
        const std::uint16_t comment_size = read_u16(bytes, position + 32);
        const std::uint32_t local_offset = read_u32(bytes, position + 42);
        const std::uint32_t compressed_size = read_u32(bytes, position + 20);
        if (position + 46 + name_size + extra_size + comment_size > bytes.size() ||
            local_offset + 30 > bytes.size()) {
            break;
        }

        const std::string name = bytes.substr(position + 46, name_size);
        parsed.names.push_back(name);

        const std::uint16_t local_name_size = read_u16(bytes, local_offset + 26);
        const std::uint16_t local_extra_size = read_u16(bytes, local_offset + 28);
        const std::size_t data_offset =
            static_cast<std::size_t>(local_offset) + 30 + local_name_size + local_extra_size;
        if (data_offset + compressed_size <= bytes.size()) {
            parsed.data.push_back(bytes.substr(data_offset, compressed_size));
        } else {
            parsed.data.push_back({});
        }

        position += 46 + name_size + extra_size + comment_size;
    }
    return parsed;
}

void expect_names(const ParsedZip& parsed, const std::vector<std::string>& expected) {
    UF_CHECK(parsed.names == expected);
}

std::size_t directory_entries(const std::wstring& path) {
    std::error_code error;
    std::size_t count = 0;
    for (std::filesystem::directory_iterator it(std::filesystem::path(path), error), end;
         !error && it != end; it.increment(error)) {
        ++count;
    }
    return count;
}

} // namespace

UF_TEST(zip_rewrite_removes_root_entry) {
    TempDirectory temp;
    const std::string original =
        make_zip({ { "a.txt", "alpha" }, { "b.txt", "beta" }, { "sub/c.txt", "gamma" } });
    UF_REQUIRE(temp.write_file(L"archive.zip", original));

    const HRESULT result =
        uf::platform::remove_zip_entries(temp.child(L"archive.zip"), { L"a.txt" });
    UF_CHECK(result == S_OK);

    const ParsedZip parsed = parse_zip(read_archive(temp.child(L"archive.zip")));
    expect_names(parsed, { "b.txt", "sub/c.txt" });
    UF_REQUIRE(parsed.data.size() == 2);
    UF_CHECK(parsed.data[0] == "beta");
    UF_CHECK(parsed.data[1] == "gamma");
}

UF_TEST(zip_rewrite_removes_folder_recursively) {
    TempDirectory temp;
    const std::string original = make_zip({ { "keep.txt", "keep" },
                                            { "tree/one.txt", "one" },
                                            { "tree/nested/two.txt", "two" } });
    UF_REQUIRE(temp.write_file(L"archive.zip", original));

    UF_REQUIRE(uf::platform::remove_zip_entries(temp.child(L"archive.zip"), { L"tree" }) == S_OK);
    expect_names(parse_zip(read_archive(temp.child(L"archive.zip"))), { "keep.txt" });
}

UF_TEST(zip_rewrite_accepts_backslash_nested_path) {
    TempDirectory temp;
    const std::string original = make_zip({ { "keep.txt", "keep" },
                                            { "tree/one.txt", "one" },
                                            { "tree/nested/two.txt", "two" } });
    UF_REQUIRE(temp.write_file(L"archive.zip", original));

    UF_REQUIRE(uf::platform::remove_zip_entries(temp.child(L"archive.zip"),
                                                { L"tree\\nested\\two.txt" }) == S_OK);
    expect_names(parse_zip(read_archive(temp.child(L"archive.zip"))),
                 { "keep.txt", "tree/one.txt" });
}

UF_TEST(zip_rewrite_matches_names_case_insensitively) {
    TempDirectory temp;
    const std::string original =
        make_zip({ { "Keep.txt", "keep" }, { "Tree/One.txt", "one" } });
    UF_REQUIRE(temp.write_file(L"archive.zip", original));

    UF_REQUIRE(uf::platform::remove_zip_entries(temp.child(L"archive.zip"), { L"tREE" }) ==
               S_OK);
    expect_names(parse_zip(read_archive(temp.child(L"archive.zip"))), { "Keep.txt" });
}

UF_TEST(zip_rewrite_removes_multiple_entries) {
    TempDirectory temp;
    const std::string original = make_zip({ { "a.txt", "a" },
                                            { "keep.txt", "keep" },
                                            { "b.txt", "b" } });
    UF_REQUIRE(temp.write_file(L"archive.zip", original));

    UF_REQUIRE(uf::platform::remove_zip_entries(temp.child(L"archive.zip"),
                                                { L"a.txt", L"b.txt" }) == S_OK);
    expect_names(parse_zip(read_archive(temp.child(L"archive.zip"))), { "keep.txt" });
}

UF_TEST(zip_rewrite_missing_entry_keeps_archive) {
    TempDirectory temp;
    const std::string original = make_zip({ { "a.txt", "alpha" } });
    UF_REQUIRE(temp.write_file(L"archive.zip", original));

    const HRESULT result =
        uf::platform::remove_zip_entries(temp.child(L"archive.zip"), { L"missing.txt" });
    UF_CHECK(result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
    UF_CHECK(read_archive(temp.child(L"archive.zip")) == original);
}

UF_TEST(zip_rewrite_rejects_empty_targets) {
    TempDirectory temp;
    const std::string original = make_zip({ { "a.txt", "alpha" } });
    UF_REQUIRE(temp.write_file(L"archive.zip", original));

    UF_CHECK(uf::platform::remove_zip_entries(temp.child(L"archive.zip"), {}) == E_INVALIDARG);
    UF_CHECK(read_archive(temp.child(L"archive.zip")) == original);
}

UF_TEST(zip_rewrite_preserves_archive_comment) {
    TempDirectory temp;
    const std::string comment = "keep this comment";
    const std::string original =
        make_zip({ { "a.txt", "alpha" }, { "b.txt", "beta" } }, comment);
    UF_REQUIRE(temp.write_file(L"archive.zip", original));

    UF_REQUIRE(uf::platform::remove_zip_entries(temp.child(L"archive.zip"), { L"a.txt" }) ==
               S_OK);
    const std::string rewritten = read_archive(temp.child(L"archive.zip"));
    UF_CHECK(rewritten.size() > comment.size());
    UF_CHECK(rewritten.substr(rewritten.size() - comment.size()) == comment);
}

UF_TEST(zip_rewrite_leaves_no_temporary_file) {
    TempDirectory temp;
    const std::string original = make_zip({ { "a.txt", "alpha" }, { "b.txt", "beta" } });
    UF_REQUIRE(temp.write_file(L"archive.zip", original));

    UF_REQUIRE(uf::platform::remove_zip_entries(temp.child(L"archive.zip"), { L"a.txt" }) ==
               S_OK);
    UF_CHECK(directory_entries(temp.path()) == 1);
}
