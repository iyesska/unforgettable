#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace uf::platform {

/// One entry from a ZIP central directory. Names use forward slashes and have
/// no leading or trailing slash.
struct ZipReaderEntry {
    std::wstring name;
    std::uint64_t size = 0;
    std::uint64_t compressed_size = 0;
    std::uint64_t local_offset = 0;
    std::uint64_t modified_ticks = 0;
    std::uint32_t crc = 0;
    std::uint32_t external_attributes = 0;
    std::uint16_t method = 0;
    std::uint16_t flags = 0;
    std::uint16_t version_made = 0;
    bool is_directory = false;
};

/// Read-only ZIP parser used for archives nested inside other archives, where
/// the Windows shell namespace can't address the inner file. It reads the
/// central directory, then decompresses individual entries on demand with the
/// Windows compression API. Supports stored and deflated entries and ZIP64
/// directories; encrypted and multi-disk archives are rejected.
class ZipReader {
public:
    class Source;

    static std::shared_ptr<const ZipReader> open_file(const std::wstring& path,
                                                      std::wstring& error,
                                                      bool delete_when_closed = false);
    static std::shared_ptr<const ZipReader> open_memory(std::vector<std::uint8_t> bytes,
                                                        std::wstring& error);

    /// Opens an entry that is itself an uncompressed ZIP archive by reading the
    /// parent source in place, without copying the archive. Returns nullptr when
    /// the entry is compressed, encrypted or not a readable ZIP.
    std::shared_ptr<const ZipReader> open_stored_child(const ZipReaderEntry& entry,
                                                       std::wstring& error) const;

    [[nodiscard]] const std::vector<ZipReaderEntry>& entries() const noexcept {
        return entries_;
    }

    /// Finds an entry by archive-internal path. Comparison is case-insensitive.
    [[nodiscard]] const ZipReaderEntry* find_entry(std::wstring_view name) const;

    /// Decompresses one entry. Fails when the entry is encrypted, uses an
    /// unsupported method, or is larger than `max_bytes`.
    bool read_entry(const ZipReaderEntry& entry, std::vector<std::uint8_t>& bytes,
                    std::size_t max_bytes, std::wstring& error) const;

    /// Streams one entry to `sink` in bounded chunks without allocating its
    /// full output. Works for stored and deflated entries. Fails when the entry
    /// is encrypted, uses an unsupported method or is damaged; `sink` returns
    /// false to abort.
    bool stream_entry(const ZipReaderEntry& entry,
                      const std::function<bool(const std::uint8_t*, std::size_t)>& sink,
                      std::wstring& error) const;

    bool read_path(std::wstring_view name, std::vector<std::uint8_t>& bytes,
                   std::size_t max_bytes, std::wstring& error) const;

    /// Streams an uncompressed (stored) entry to `sink` in bounded chunks,
    /// without loading the whole entry into memory. Fails when the entry is
    /// compressed, encrypted or damaged. `sink` returns false to abort.
    bool stream_stored_entry(
        const ZipReaderEntry& entry,
        const std::function<bool(const std::uint8_t*, std::size_t)>& sink,
        std::wstring& error) const;

    ZipReader(std::shared_ptr<Source> source, std::vector<ZipReaderEntry> entries);

private:
    std::shared_ptr<Source> source_;
    std::vector<ZipReaderEntry> entries_;
};

} // namespace uf::platform
