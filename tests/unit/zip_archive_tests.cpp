#include "platform/windows/zip_archive.h"
#include "platform/windows/archive.h"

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

void append_u64(std::string& out, std::uint64_t value) {
    append_u32(out, static_cast<std::uint32_t>(value & 0xFFFFFFFFULL));
    append_u32(out, static_cast<std::uint32_t>(value >> 32));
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

std::uint64_t read_u64(const std::string& bytes, std::size_t offset) {
    return static_cast<std::uint64_t>(read_u32(bytes, offset)) |
           (static_cast<std::uint64_t>(read_u32(bytes, offset + 4)) << 32);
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

std::string make_zip64(const std::vector<FixtureEntry>& entries,
                       const std::string& comment = {}, bool zip64_sizes = false) {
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
        append_u16(out, 45);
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
        append_u16(out, 45);
        append_u16(out, 45);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u32(out, record.crc);
        if (zip64_sizes) {
            append_u32(out, 0xFFFFFFFFU);
            append_u32(out, 0xFFFFFFFFU);
        } else {
            append_u32(out, record.size);
            append_u32(out, record.size);
        }
        append_u16(out, static_cast<std::uint16_t>(record.name.size()));
        append_u16(out, zip64_sizes ? 28 : 12);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u32(out, 0);
        append_u32(out, 0xFFFFFFFFU);
        out += record.name;
        append_u16(out, 0x0001);
        append_u16(out, zip64_sizes ? 24 : 8);
        if (zip64_sizes) {
            append_u64(out, record.size);
            append_u64(out, record.size);
        }
        append_u64(out, record.offset);
    }

    const std::uint32_t central_size =
        static_cast<std::uint32_t>(out.size()) - central_offset;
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
    append_u32(out, 0x06054b50);
    append_u16(out, 0);
    append_u16(out, 0);
    append_u16(out, 0xFFFF);
    append_u16(out, 0xFFFF);
    append_u32(out, 0xFFFFFFFFU);
    append_u32(out, 0xFFFFFFFFU);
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

    std::uint64_t count = read_u16(bytes, eocd + 10);
    std::uint64_t central_size = read_u32(bytes, eocd + 12);
    std::uint64_t central_offset = read_u32(bytes, eocd + 16);
    if (eocd >= 20 && read_u32(bytes, eocd - 20) == 0x07064b50) {
        const std::uint64_t zip64_offset = read_u64(bytes, eocd - 12);
        if (zip64_offset + 56 <= bytes.size() &&
            read_u32(bytes, static_cast<std::size_t>(zip64_offset)) == 0x06064b50) {
            count = read_u64(bytes, static_cast<std::size_t>(zip64_offset) + 32);
            central_size = read_u64(bytes, static_cast<std::size_t>(zip64_offset) + 40);
            central_offset = read_u64(bytes, static_cast<std::size_t>(zip64_offset) + 48);
        }
    }
    if (central_offset + central_size > bytes.size()) {
        return parsed;
    }

    std::size_t position = static_cast<std::size_t>(central_offset);
    for (std::uint64_t index = 0; index < count; ++index) {
        if (position + 46 > bytes.size() || read_u32(bytes, position) != 0x02014b50) {
            break;
        }
        const std::uint16_t name_size = read_u16(bytes, position + 28);
        const std::uint16_t extra_size = read_u16(bytes, position + 30);
        const std::uint16_t comment_size = read_u16(bytes, position + 32);
        std::uint64_t local_offset = read_u32(bytes, position + 42);
        std::uint64_t compressed_size = read_u32(bytes, position + 20);
        const std::size_t record_size = 46U + name_size + extra_size + comment_size;
        if (position + record_size > bytes.size()) {
            break;
        }

        bool offset_found = local_offset != 0xFFFFFFFFU;
        bool size_found = compressed_size != 0xFFFFFFFFU;
        if (!offset_found || !size_found) {
            std::size_t extra = position + 46 + name_size;
            const std::size_t extra_end = extra + extra_size;
            while (extra + 4 <= extra_end) {
                const std::uint16_t identifier = read_u16(bytes, extra);
                const std::uint16_t size = read_u16(bytes, extra + 2);
                if (extra + 4U + size > extra_end) {
                    break;
                }
                if (identifier == 0x0001) {
                    std::size_t payload = extra + 4;
                    const std::size_t payload_end = payload + size;
                    if (read_u32(bytes, position + 24) == 0xFFFFFFFFU) {
                        payload += 8;
                    }
                    if (read_u32(bytes, position + 20) == 0xFFFFFFFFU) {
                        if (payload + 8 <= payload_end) {
                            compressed_size = read_u64(bytes, payload);
                            size_found = true;
                        }
                        payload += 8;
                    }
                    if (read_u32(bytes, position + 42) == 0xFFFFFFFFU) {
                        if (payload + 8 <= payload_end) {
                            local_offset = read_u64(bytes, payload);
                            offset_found = true;
                        }
                    }
                    break;
                }
                extra += 4U + size;
            }
        }
        if (!offset_found || !size_found) {
            break;
        }

        const std::string name = bytes.substr(position + 46, name_size);
        parsed.names.push_back(name);

        if (local_offset + 30 > bytes.size()) {
            parsed.data.push_back({});
        } else {
            const std::uint16_t local_name_size =
                read_u16(bytes, static_cast<std::size_t>(local_offset) + 26);
            const std::uint16_t local_extra_size =
                read_u16(bytes, static_cast<std::size_t>(local_offset) + 28);
            const std::size_t data_offset = static_cast<std::size_t>(local_offset) + 30 +
                                            local_name_size + local_extra_size;
            if (data_offset + compressed_size <= bytes.size()) {
                parsed.data.push_back(bytes.substr(data_offset, compressed_size));
            } else {
                parsed.data.push_back({});
            }
        }

        position += record_size;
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

UF_TEST(archive_directory_size_totals_nested_entries) {
    TempDirectory temp;
    UF_REQUIRE(temp.write_file(
        L"bundle.zip", make_zip({ { "docs/a.txt", "aaaa" },
                                  { "docs/sub/b.txt", "bb" },
                                  { "docs/sub/c.txt", "c" },
                                  { "outside.txt", "outside" } })));

    const uf::core::DirectorySize size =
        uf::platform::calculate_archive_directory_size(temp.child(L"bundle.zip\\docs"));
    UF_CHECK(size.error_code == ERROR_SUCCESS);
    UF_CHECK(!size.canceled);
    UF_CHECK(size.file_count == 3);
    UF_CHECK(size.directory_count == 1);
    UF_CHECK(size.bytes == 7);
}

UF_TEST(archive_directory_size_can_be_canceled) {
    TempDirectory temp;
    UF_REQUIRE(temp.write_file(L"bundle.zip", make_zip({ { "docs/a.txt", "aaaa" } })));

    const uf::core::DirectorySize size = uf::platform::calculate_archive_directory_size(
        temp.child(L"bundle.zip\\docs"), [] { return true; });
    UF_CHECK(size.canceled);
    UF_CHECK(size.file_count == 0);
}

UF_TEST(archive_path_detection_finds_zip_files_only) {
    TempDirectory temp;
    UF_REQUIRE(temp.write_file(L"bundle.zip", make_zip({ { "a.txt", "alpha" } })));
    UF_REQUIRE(temp.write_file(L"notes.txt", "plain"));

    UF_CHECK(uf::platform::is_zip_archive_path(temp.child(L"bundle.zip")));
    UF_CHECK(uf::platform::is_zip_archive_path(temp.child(L"bundle.zip\\nested.zip")));
    UF_CHECK(!uf::platform::is_zip_archive_path(temp.path()));
    UF_CHECK(!uf::platform::is_zip_archive_path(temp.child(L"notes.txt")));
    UF_CHECK(!uf::platform::is_zip_archive_path(temp.child(L"bundle.zip\\a.txt")));
}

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

UF_TEST(zip_rewrite_removes_entry_from_zip64_archive) {
    TempDirectory temp;
    const std::string original =
        make_zip64({ { "a.txt", "alpha" }, { "keep.txt", "keep" }, { "sub/b.txt", "beta" } },
                   "zip64 comment");
    UF_REQUIRE(temp.write_file(L"archive.zip", original));

    UF_REQUIRE(uf::platform::remove_zip_entries(temp.child(L"archive.zip"), { L"a.txt" }) ==
               S_OK);

    const std::string rewritten = read_archive(temp.child(L"archive.zip"));
    const ParsedZip parsed = parse_zip(rewritten);
    expect_names(parsed, { "keep.txt", "sub/b.txt" });
    UF_REQUIRE(parsed.data.size() == 2);
    UF_CHECK(parsed.data[0] == "keep");
    UF_CHECK(parsed.data[1] == "beta");
    UF_CHECK(rewritten.substr(rewritten.size() - 13) == "zip64 comment");
}

UF_TEST(zip_rewrite_handles_zip64_sizes) {
    TempDirectory temp;
    const std::string original =
        make_zip64({ { "a.txt", "alpha" }, { "keep.txt", "keep" } }, {}, true);
    UF_REQUIRE(temp.write_file(L"archive.zip", original));

    UF_REQUIRE(uf::platform::remove_zip_entries(temp.child(L"archive.zip"), { L"a.txt" }) ==
               S_OK);

    const ParsedZip parsed = parse_zip(read_archive(temp.child(L"archive.zip")));
    expect_names(parsed, { "keep.txt" });
    UF_REQUIRE(parsed.data.size() == 1);
    UF_CHECK(parsed.data[0] == "keep");
}

UF_TEST(zip_rewrite_writes_zip64_for_large_entry_count) {
    TempDirectory temp;
    std::vector<FixtureEntry> entries;
    entries.reserve(65537);
    for (int index = 0; index < 65537; ++index) {
        entries.push_back({ "entry-" + std::to_string(index) + ".txt", {} });
    }
    const std::string original = make_zip64(entries);
    UF_REQUIRE(temp.write_file(L"archive.zip", original));

    UF_REQUIRE(uf::platform::remove_zip_entries(temp.child(L"archive.zip"),
                                                { L"entry-0.txt" }) == S_OK);

    const std::string rewritten = read_archive(temp.child(L"archive.zip"));
    const std::size_t eocd_position = rewritten.size() - 22;
    UF_CHECK(read_u32(rewritten, eocd_position - 20) == 0x07064b50);
    UF_CHECK(read_u16(rewritten, eocd_position + 10) == 0xFFFFU);
    const std::uint64_t zip64_offset = read_u64(rewritten, eocd_position - 12);
    UF_REQUIRE(zip64_offset + 56 <= rewritten.size());
    UF_CHECK(read_u32(rewritten, static_cast<std::size_t>(zip64_offset)) == 0x06064b50);
    UF_CHECK(read_u64(rewritten, static_cast<std::size_t>(zip64_offset) + 32) == 65536);

    const ParsedZip parsed = parse_zip(rewritten);
    UF_REQUIRE(parsed.names.size() == 65536);
    UF_CHECK(parsed.names.front() == "entry-1.txt");
    UF_CHECK(parsed.names.back() == "entry-65536.txt");
}

UF_TEST(zip_rewrite_replaces_entry_contents) {
    TempDirectory temp;
    const std::string original = make_zip({ { "a.txt", "alpha" }, { "b.txt", "beta" } });
    UF_REQUIRE(temp.write_file(L"archive.zip", original));
    UF_REQUIRE(temp.write_file(L"replacement.txt", "replacement contents"));

    UF_REQUIRE(uf::platform::replace_zip_entry(temp.child(L"archive.zip"), L"a.txt",
                                               temp.child(L"replacement.txt")) == S_OK);

    const ParsedZip parsed = parse_zip(read_archive(temp.child(L"archive.zip")));
    expect_names(parsed, { "a.txt", "b.txt" });
    UF_REQUIRE(parsed.data.size() == 2);
    UF_CHECK(parsed.data[0] == "replacement contents");
    UF_CHECK(parsed.data[1] == "beta");
}

UF_TEST(zip_rewrite_replaces_entry_in_zip64_archive) {
    TempDirectory temp;
    const std::string original =
        make_zip64({ { "a.txt", "alpha" }, { "b.txt", "beta" } }, {}, true);
    UF_REQUIRE(temp.write_file(L"archive.zip", original));
    UF_REQUIRE(temp.write_file(L"replacement.txt", "zip64 replacement"));

    UF_REQUIRE(uf::platform::replace_zip_entry(temp.child(L"archive.zip"), L"a.txt",
                                               temp.child(L"replacement.txt")) == S_OK);

    const ParsedZip parsed = parse_zip(read_archive(temp.child(L"archive.zip")));
    expect_names(parsed, { "a.txt", "b.txt" });
    UF_REQUIRE(parsed.data.size() == 2);
    UF_CHECK(parsed.data[0] == "zip64 replacement");
    UF_CHECK(parsed.data[1] == "beta");
}

UF_TEST(zip_rewrite_renames_entry) {
    TempDirectory temp;
    const std::string original = make_zip({ { "a.txt", "alpha" }, { "b.txt", "beta" } });
    UF_REQUIRE(temp.write_file(L"archive.zip", original));

    UF_REQUIRE(uf::platform::rename_zip_entry(temp.child(L"archive.zip"), L"a.txt",
                                              L"renamed.txt") == S_OK);

    const ParsedZip parsed = parse_zip(read_archive(temp.child(L"archive.zip")));
    expect_names(parsed, { "renamed.txt", "b.txt" });
    UF_REQUIRE(parsed.data.size() == 2);
    UF_CHECK(parsed.data[0] == "alpha");
    UF_CHECK(parsed.data[1] == "beta");
}

UF_TEST(zip_rewrite_renames_folder) {
    TempDirectory temp;
    const std::string original = make_zip({ { "keep.txt", "keep" },
                                            { "tree/one.txt", "one" },
                                            { "tree/nested/two.txt", "two" } });
    UF_REQUIRE(temp.write_file(L"archive.zip", original));

    UF_REQUIRE(uf::platform::rename_zip_entry(temp.child(L"archive.zip"), L"tree",
                                              L"renamed") == S_OK);

    const ParsedZip parsed = parse_zip(read_archive(temp.child(L"archive.zip")));
    expect_names(parsed, { "keep.txt", "renamed/one.txt", "renamed/nested/two.txt" });
    UF_REQUIRE(parsed.data.size() == 3);
    UF_CHECK(parsed.data[0] == "keep");
    UF_CHECK(parsed.data[1] == "one");
    UF_CHECK(parsed.data[2] == "two");
}

UF_TEST(zip_rewrite_rename_rejects_existing_entry) {
    TempDirectory temp;
    const std::string original = make_zip({ { "a.txt", "alpha" }, { "b.txt", "beta" } });
    UF_REQUIRE(temp.write_file(L"archive.zip", original));

    UF_CHECK(uf::platform::rename_zip_entry(temp.child(L"archive.zip"), L"a.txt", L"b.txt") ==
             HRESULT_FROM_WIN32(ERROR_FILE_EXISTS));
    UF_CHECK(read_archive(temp.child(L"archive.zip")) == original);
}
