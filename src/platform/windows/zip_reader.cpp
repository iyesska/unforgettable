#include "platform/windows/zip_reader.h"

#include "core/compression/inflate.h"
#include "core/filesystem/path_utils.h"
#include "core/text/localization.h"

#include <windows.h>

#include <algorithm>
#include <climits>
#include <cstring>
#include <limits>
#include <mutex>
#include <new>
#include <utility>

namespace uf::platform {
namespace {

constexpr std::uint32_t kLocalHeaderSignature = 0x04034b50;
constexpr std::uint32_t kCentralHeaderSignature = 0x02014b50;
constexpr std::uint32_t kEndOfCentralSignature = 0x06054b50;
constexpr std::uint32_t kZip64EndSignature = 0x06064b50;
constexpr std::uint32_t kZip64LocatorSignature = 0x07064b50;
constexpr std::size_t kCentralFixedSize = 46;
constexpr std::size_t kEndFixedSize = 22;
constexpr std::size_t kZip64EndFixedSize = 56;
constexpr std::size_t kZip64LocatorSize = 20;
constexpr std::uint64_t kCentralDirectoryLimit = 256ULL * 1024ULL * 1024ULL;
constexpr std::size_t kReadChunk = 1024U * 1024U;

std::uint16_t read_u16(const std::uint8_t* bytes) {
    return static_cast<std::uint16_t>(bytes[0] | (bytes[1] << 8));
}

std::uint32_t read_u32(const std::uint8_t* bytes) {
    return static_cast<std::uint32_t>(bytes[0]) |
           (static_cast<std::uint32_t>(bytes[1]) << 8) |
           (static_cast<std::uint32_t>(bytes[2]) << 16) |
           (static_cast<std::uint32_t>(bytes[3]) << 24);
}

std::uint64_t read_u64(const std::uint8_t* bytes) {
    return static_cast<std::uint64_t>(read_u32(bytes)) |
           (static_cast<std::uint64_t>(read_u32(bytes + 4)) << 32);
}

std::wstring normalize_name(std::wstring name) {
    for (wchar_t& character : name) {
        if (character == L'\\') {
            character = L'/';
        }
    }
    while (!name.empty() && name.front() == L'/') {
        name.erase(name.begin());
    }
    while (!name.empty() && name.back() == L'/') {
        name.pop_back();
    }
    return name;
}

std::wstring decode_name(const std::uint8_t* bytes, std::size_t length, std::uint16_t flags) {
    if (length == 0 || length > static_cast<std::size_t>(INT_MAX)) {
        return {};
    }

    const auto decode = [&](UINT code_page, DWORD decode_flags) {
        const int count = MultiByteToWideChar(code_page, decode_flags,
                                              reinterpret_cast<const char*>(bytes),
                                              static_cast<int>(length), nullptr, 0);
        if (count <= 0) {
            return std::wstring{};
        }
        std::wstring name(static_cast<std::size_t>(count), L'\0');
        if (MultiByteToWideChar(code_page, decode_flags,
                                reinterpret_cast<const char*>(bytes), static_cast<int>(length),
                                name.data(), count) != count) {
            return std::wstring{};
        }
        return name;
    };

    std::wstring name;
    if ((flags & 0x0800U) != 0) {
        name = decode(CP_UTF8, MB_ERR_INVALID_CHARS);
    }
    if (name.empty()) {
        name = decode(CP_ACP, 0);
    }
    if (name.empty()) {
        name = decode(CP_OEMCP, 0);
    }
    if (name.empty()) {
        name = decode(437, 0);
    }
    return name;
}

std::uint64_t filetime_ticks(const FILETIME& value) {
    ULARGE_INTEGER ticks{};
    ticks.LowPart = value.dwLowDateTime;
    ticks.HighPart = value.dwHighDateTime;
    return ticks.QuadPart;
}

std::uint64_t dos_time_ticks(std::uint16_t date, std::uint16_t time) {
    FILETIME local{};
    FILETIME utc{};
    if (DosDateTimeToFileTime(date, time, &local) == FALSE ||
        LocalFileTimeToFileTime(&local, &utc) == FALSE) {
        return 0;
    }
    return filetime_ticks(utc);
}

} // namespace

class ZipReader::Source {
public:
    virtual ~Source() = default;
    [[nodiscard]] virtual std::uint64_t size() const = 0;
    virtual bool read(std::uint64_t offset, void* data, std::size_t size) const = 0;
};

namespace {

class FileSource final : public ZipReader::Source {
public:
    FileSource(HANDLE handle, std::uint64_t size, std::wstring delete_path = {})
        : handle_(handle), size_(size), delete_path_(std::move(delete_path)) {}
    ~FileSource() override {
        if (handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
        }
        if (!delete_path_.empty()) {
            DeleteFileW(core::to_extended_path(delete_path_).c_str());
        }
    }
    FileSource(const FileSource&) = delete;
    FileSource& operator=(const FileSource&) = delete;

    [[nodiscard]] std::uint64_t size() const override {
        return size_;
    }

    bool read(std::uint64_t offset, void* data, std::size_t size) const override {
        if (offset + size > size_) {
            return false;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        LARGE_INTEGER position{};
        position.QuadPart = static_cast<LONGLONG>(offset);
        if (SetFilePointerEx(handle_, position, nullptr, FILE_BEGIN) == FALSE) {
            return false;
        }
        auto* bytes = static_cast<std::uint8_t*>(data);
        while (size > 0) {
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(size, kReadChunk));
            DWORD read = 0;
            if (ReadFile(handle_, bytes, chunk, &read, nullptr) == FALSE || read == 0) {
                return false;
            }
            bytes += read;
            size -= read;
        }
        return true;
    }

private:
    HANDLE handle_;
    std::uint64_t size_;
    std::wstring delete_path_;
    mutable std::mutex mutex_;
};

class MemorySource final : public ZipReader::Source {
public:
    explicit MemorySource(std::vector<std::uint8_t> bytes) : bytes_(std::move(bytes)) {}

    [[nodiscard]] std::uint64_t size() const override {
        return bytes_.size();
    }

    bool read(std::uint64_t offset, void* data, std::size_t size) const override {
        if (offset + size > bytes_.size()) {
            return false;
        }
        if (size > 0) {
            std::memcpy(data, bytes_.data() + static_cast<std::size_t>(offset), size);
        }
        return true;
    }

private:
    std::vector<std::uint8_t> bytes_;
};

class SliceSource final : public ZipReader::Source {
public:
    SliceSource(std::shared_ptr<const ZipReader::Source> parent, std::uint64_t offset,
                std::uint64_t size)
        : parent_(std::move(parent)), offset_(offset), size_(size) {}
    SliceSource(const SliceSource&) = delete;
    SliceSource& operator=(const SliceSource&) = delete;

    [[nodiscard]] std::uint64_t size() const override {
        return size_;
    }

    bool read(std::uint64_t offset, void* data, std::size_t size) const override {
        if (offset + size > size_) {
            return false;
        }
        return parent_->read(offset_ + offset, data, size);
    }

private:
    std::shared_ptr<const ZipReader::Source> parent_;
    std::uint64_t offset_ = 0;
    std::uint64_t size_ = 0;
};

struct Zip64Values {
    std::uint64_t uncompressed_size = 0;
    std::uint64_t compressed_size = 0;
    std::uint64_t local_offset = 0;
    std::uint32_t disk_start = 0;
};

bool parse_zip64_extra(const std::uint8_t* record, std::size_t name_size,
                       std::size_t extra_size, Zip64Values& values) {
    const bool need_uncompressed = read_u32(record + 24) == 0xFFFFFFFFU;
    const bool need_compressed = read_u32(record + 20) == 0xFFFFFFFFU;
    const bool need_offset = read_u32(record + 42) == 0xFFFFFFFFU;
    const bool need_disk = read_u16(record + 34) == 0xFFFFU;
    if (!need_uncompressed && !need_compressed && !need_offset && !need_disk) {
        return true;
    }

    std::size_t position = kCentralFixedSize + name_size;
    std::size_t remaining = extra_size;
    while (remaining >= 4) {
        const std::uint16_t identifier = read_u16(record + position);
        const std::uint16_t size = read_u16(record + position + 2);
        if (static_cast<std::size_t>(size) + 4 > remaining) {
            return false;
        }
        if (identifier == 0x0001) {
            std::size_t payload = position + 4;
            const std::size_t end = payload + size;
            if (need_uncompressed) {
                if (payload + 8 > end) {
                    return false;
                }
                values.uncompressed_size = read_u64(record + payload);
                payload += 8;
            }
            if (need_compressed) {
                if (payload + 8 > end) {
                    return false;
                }
                values.compressed_size = read_u64(record + payload);
                payload += 8;
            }
            if (need_offset) {
                if (payload + 8 > end) {
                    return false;
                }
                values.local_offset = read_u64(record + payload);
                payload += 8;
            }
            if (need_disk) {
                if (payload + 4 > end) {
                    return false;
                }
                values.disk_start = read_u32(record + payload);
            }
            return true;
        }
        position += static_cast<std::size_t>(size) + 4;
        remaining -= static_cast<std::size_t>(size) + 4;
    }
    return false;
}

std::shared_ptr<const ZipReader> parse_source(std::shared_ptr<ZipReader::Source> source,
                                              std::wstring& error) {
    const std::uint64_t size = source->size();
    if (size < kEndFixedSize) {
        error = core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP file.");
        return nullptr;
    }

    const std::uint64_t tail_size =
        std::min<std::uint64_t>(size, kEndFixedSize + 0xFFFFULL);
    std::vector<std::uint8_t> tail(static_cast<std::size_t>(tail_size));
    if (!source->read(size - tail_size, tail.data(), tail.size())) {
        error = core::tr(L"The archive couldn't be read completely.");
        return nullptr;
    }

    std::size_t eocd_position = SIZE_MAX;
    for (std::size_t index = tail.size() - kEndFixedSize + 1; index-- > 0;) {
        if (read_u32(tail.data() + index) == kEndOfCentralSignature) {
            eocd_position = index;
            break;
        }
    }
    if (eocd_position == SIZE_MAX || eocd_position + kEndFixedSize > tail.size()) {
        error = core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP file.");
        return nullptr;
    }

    const std::uint16_t disk_number = read_u16(tail.data() + eocd_position + 4);
    const std::uint16_t central_disk = read_u16(tail.data() + eocd_position + 6);
    const std::uint16_t entries_on_disk16 = read_u16(tail.data() + eocd_position + 8);
    const std::uint16_t entries_total16 = read_u16(tail.data() + eocd_position + 10);
    const std::uint32_t cd_size32 = read_u32(tail.data() + eocd_position + 12);
    const std::uint32_t cd_offset32 = read_u32(tail.data() + eocd_position + 16);
    const std::uint16_t comment_size = read_u16(tail.data() + eocd_position + 20);
    const std::uint64_t eocd_offset = size - tail_size + eocd_position;

    if (eocd_position + kEndFixedSize + comment_size > tail.size() || disk_number != 0 ||
        central_disk != 0 || entries_on_disk16 != entries_total16) {
        error = core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP file.");
        return nullptr;
    }

    std::uint64_t entries_total = entries_total16;
    std::uint64_t cd_size = cd_size32;
    std::uint64_t cd_offset = cd_offset32;
    std::uint64_t cd_end = eocd_offset;
    bool zip64 = false;
    if (eocd_offset >= kZip64LocatorSize) {
        std::uint8_t locator[kZip64LocatorSize];
        if (!source->read(eocd_offset - kZip64LocatorSize, locator, sizeof(locator))) {
            error = core::tr(L"The archive couldn't be read completely.");
            return nullptr;
        }
        if (read_u32(locator) == kZip64LocatorSignature) {
            if (read_u32(locator + 4) != 0 || read_u32(locator + 16) != 1) {
                error = core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP "
                                 L"file.");
                return nullptr;
            }
            const std::uint64_t zip64_eocd_offset = read_u64(locator + 8);
            if (zip64_eocd_offset + kZip64EndFixedSize > eocd_offset - kZip64LocatorSize) {
                error = core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP "
                                 L"file.");
                return nullptr;
            }
            std::uint8_t zip64_end[kZip64EndFixedSize];
            if (!source->read(zip64_eocd_offset, zip64_end, sizeof(zip64_end)) ||
                read_u32(zip64_end) != kZip64EndSignature || read_u64(zip64_end + 4) < 44) {
                error = core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP "
                                 L"file.");
                return nullptr;
            }
            if (zip64_eocd_offset + 12 + read_u64(zip64_end + 4) >
                eocd_offset - kZip64LocatorSize) {
                error = core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP "
                                 L"file.");
                return nullptr;
            }
            const std::uint32_t zip64_disk = read_u32(zip64_end + 16);
            const std::uint32_t zip64_central_disk = read_u32(zip64_end + 20);
            const std::uint64_t zip64_entries_on_disk = read_u64(zip64_end + 24);
            entries_total = read_u64(zip64_end + 32);
            cd_size = read_u64(zip64_end + 40);
            cd_offset = read_u64(zip64_end + 48);
            if (zip64_disk != 0 || zip64_central_disk != 0 ||
                zip64_entries_on_disk != entries_total) {
                error = core::tr(L"Multi-disk archives aren't supported.");
                return nullptr;
            }
            cd_end = zip64_eocd_offset;
            zip64 = true;
        }
    }
    if (!zip64 && (entries_total16 == 0xFFFFU || cd_size32 == 0xFFFFFFFFU ||
                   cd_offset32 == 0xFFFFFFFFU)) {
        error = core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP file.");
        return nullptr;
    }
    if (cd_offset + cd_size > cd_end || cd_size > kCentralDirectoryLimit) {
        error = core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP file.");
        return nullptr;
    }

    std::vector<std::uint8_t> central(static_cast<std::size_t>(cd_size));
    if (cd_size > 0 && !source->read(cd_offset, central.data(), central.size())) {
        error = core::tr(L"The archive couldn't be read completely.");
        return nullptr;
    }

    std::vector<ZipReaderEntry> entries;
    entries.reserve(static_cast<std::size_t>(
        std::min<std::uint64_t>(entries_total, kCentralDirectoryLimit / kCentralFixedSize)));
    std::uint64_t parsed_entries = 0;
    std::size_t position = 0;
    while (position + kCentralFixedSize <= central.size()) {
        if (read_u32(central.data() + position) != kCentralHeaderSignature) {
            break;
        }
        const std::uint16_t name_size = read_u16(central.data() + position + 28);
        const std::uint16_t extra_size = read_u16(central.data() + position + 30);
        const std::uint16_t entry_comment_size = read_u16(central.data() + position + 32);
        const std::size_t record_size =
            kCentralFixedSize + name_size + extra_size + entry_comment_size;
        if (position + record_size > central.size() || name_size == 0) {
            error = core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP "
                             L"file.");
            return nullptr;
        }

        const std::uint8_t* record = central.data() + position;
        ++parsed_entries;
        ZipReaderEntry entry;
        entry.flags = read_u16(record + 8);
        entry.method = read_u16(record + 10);
        entry.crc = read_u32(record + 16);
        entry.size = read_u32(record + 24);
        entry.compressed_size = read_u32(record + 20);
        entry.local_offset = read_u32(record + 42);
        const std::uint16_t version_made = read_u16(record + 4);
        const std::uint32_t external_attributes = read_u32(record + 38);
        entry.version_made = version_made;
        entry.external_attributes = external_attributes;
        Zip64Values zip64_values;
        if (!parse_zip64_extra(record, name_size, extra_size, zip64_values)) {
            error = core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP "
                             L"file.");
            return nullptr;
        }
        if (read_u32(record + 24) == 0xFFFFFFFFU) {
            entry.size = zip64_values.uncompressed_size;
        }
        if (read_u32(record + 20) == 0xFFFFFFFFU) {
            entry.compressed_size = zip64_values.compressed_size;
        }
        if (read_u32(record + 42) == 0xFFFFFFFFU) {
            entry.local_offset = zip64_values.local_offset;
        }
        if (read_u16(record + 34) == 0xFFFFU) {
            if (zip64_values.disk_start != 0) {
                error = core::tr(L"Multi-disk archives aren't supported.");
                return nullptr;
            }
        }
        if (entry.local_offset >= cd_offset) {
            error = core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP "
                             L"file.");
            return nullptr;
        }

        const std::uint8_t* raw_name = record + kCentralFixedSize;
        if (raw_name[name_size - 1] == '/' || raw_name[name_size - 1] == '\\') {
            entry.is_directory = true;
        } else if ((version_made & 0xFFU) == 0 && (external_attributes & 0x10U) != 0) {
            entry.is_directory = true;
        }
        entry.name = normalize_name(decode_name(raw_name, name_size, entry.flags));
        if (entry.name.empty()) {
            position += record_size;
            continue;
        }
        const std::uint16_t date = read_u16(record + 14);
        const std::uint16_t time = read_u16(record + 12);
        entry.modified_ticks = dos_time_ticks(date, time);
        entries.push_back(std::move(entry));
        position += record_size;
    }

    if (parsed_entries != entries_total) {
        error = core::tr(L"The archive couldn't be read completely.");
        return nullptr;
    }

    return std::shared_ptr<const ZipReader>(
        new ZipReader(std::move(source), std::move(entries)));
}

} // namespace

ZipReader::ZipReader(std::shared_ptr<Source> source, std::vector<ZipReaderEntry> entries)
    : source_(std::move(source)), entries_(std::move(entries)) {}

std::shared_ptr<const ZipReader> ZipReader::open_file(const std::wstring& path,
                                                      std::wstring& error,
                                                      bool delete_when_closed) {
    error.clear();
    if (path.empty()) {
        error = core::tr(L"The archive path is empty.");
        return nullptr;
    }
    HANDLE handle = CreateFileW(core::to_extended_path(path).c_str(), GENERIC_READ,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        error = core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP file.");
        return nullptr;
    }
    LARGE_INTEGER size{};
    if (GetFileSizeEx(handle, &size) == FALSE || size.QuadPart < 0) {
        CloseHandle(handle);
        error = core::tr(L"The archive couldn't be read completely.");
        return nullptr;
    }

    std::shared_ptr<FileSource> source;
    try {
        source = std::make_shared<FileSource>(
            handle, static_cast<std::uint64_t>(size.QuadPart),
            delete_when_closed ? path : std::wstring());
    } catch (const std::bad_alloc&) {
        CloseHandle(handle);
        error = core::tr(L"There is not enough memory");
        return nullptr;
    }
    try {
        return parse_source(std::move(source), error);
    } catch (const std::bad_alloc&) {
        error = core::tr(L"There is not enough memory");
        return nullptr;
    }
}

std::shared_ptr<const ZipReader> ZipReader::open_memory(std::vector<std::uint8_t> bytes,
                                                        std::wstring& error) {
    error.clear();
    if (bytes.empty()) {
        error = core::tr(L"The archive couldn't be opened. It may be damaged or not a ZIP file.");
        return nullptr;
    }
    try {
        return parse_source(std::make_shared<MemorySource>(std::move(bytes)), error);
    } catch (const std::bad_alloc&) {
        error = core::tr(L"There is not enough memory");
        return nullptr;
    }
}

std::shared_ptr<const ZipReader> ZipReader::open_stored_child(const ZipReaderEntry& entry,
                                                              std::wstring& error) const {
    error.clear();
    if (entry.is_directory || entry.method != 0 || (entry.flags & 0x0001U) != 0) {
        return nullptr;
    }

    std::uint8_t header[30];
    if (!source_->read(entry.local_offset, header, sizeof(header)) ||
        read_u32(header) != kLocalHeaderSignature) {
        error = core::tr(L"The archive couldn't be read completely.");
        return nullptr;
    }
    const std::uint16_t name_size = read_u16(header + 26);
    const std::uint16_t extra_size = read_u16(header + 28);
    const std::uint64_t data_offset =
        entry.local_offset + sizeof(header) + name_size + extra_size;
    if (data_offset + entry.size > source_->size()) {
        error = core::tr(L"The archive couldn't be read completely.");
        return nullptr;
    }

    try {
        return parse_source(std::make_shared<SliceSource>(source_, data_offset, entry.size),
                            error);
    } catch (const std::bad_alloc&) {
        error = core::tr(L"There is not enough memory");
        return nullptr;
    }
}

const ZipReaderEntry* ZipReader::find_entry(std::wstring_view name) const {
    const std::wstring normalized = normalize_name(std::wstring(name));
    if (normalized.empty()) {
        return nullptr;
    }
    for (const ZipReaderEntry& entry : entries_) {
        if (CompareStringOrdinal(entry.name.c_str(), static_cast<int>(entry.name.size()),
                                 normalized.c_str(), static_cast<int>(normalized.size()),
                                 TRUE) == CSTR_EQUAL) {
            return &entry;
        }
    }
    return nullptr;
}

bool ZipReader::read_entry(const ZipReaderEntry& entry, std::vector<std::uint8_t>& bytes,
                           std::size_t max_bytes, std::wstring& error) const {
    bytes.clear();
    error.clear();
    if ((entry.flags & 0x0001U) != 0) {
        error = core::tr(L"Password-protected entries aren't supported.");
        return false;
    }
    if (entry.size > max_bytes || entry.compressed_size > max_bytes) {
        error = core::tr(L"The file is too large to open.");
        return false;
    }
    if (entry.method != 0 && entry.method != 8) {
        error = core::tr(L"This compression method isn't supported.");
        return false;
    }

    std::uint8_t header[30];
    if (!source_->read(entry.local_offset, header, sizeof(header)) ||
        read_u32(header) != kLocalHeaderSignature) {
        error = core::tr(L"The archive couldn't be read completely.");
        return false;
    }
    const std::uint16_t name_size = read_u16(header + 26);
    const std::uint16_t extra_size = read_u16(header + 28);
    const std::uint64_t data_offset =
        entry.local_offset + sizeof(header) + name_size + extra_size;
    if (data_offset + entry.compressed_size > source_->size()) {
        error = core::tr(L"The archive couldn't be read completely.");
        return false;
    }

    std::vector<std::uint8_t> compressed;
    try {
        compressed.resize(static_cast<std::size_t>(entry.compressed_size));
    } catch (const std::bad_alloc&) {
        error = core::tr(L"There is not enough memory");
        return false;
    }
    if (!compressed.empty() &&
        !source_->read(data_offset, compressed.data(), compressed.size())) {
        error = core::tr(L"The archive couldn't be read completely.");
        return false;
    }

    if (entry.method == 0) {
        if (compressed.size() > entry.size) {
            compressed.resize(static_cast<std::size_t>(entry.size));
        }
        bytes = std::move(compressed);
        return true;
    }

    if (entry.size == 0) {
        return true;
    }

    bytes.resize(static_cast<std::size_t>(entry.size));
    if (!core::inflate_raw(compressed.data(), compressed.size(), bytes,
                           static_cast<std::size_t>(entry.size))) {
        bytes.clear();
        error = core::tr(L"The file couldn't be decompressed.");
        return false;
    }
    return true;
}

bool ZipReader::read_path(std::wstring_view name, std::vector<std::uint8_t>& bytes,
                          std::size_t max_bytes, std::wstring& error) const {
    const ZipReaderEntry* entry = find_entry(name);
    if (entry == nullptr || entry->is_directory) {
        bytes.clear();
        error = core::tr(L"This file isn't inside the archive.");
        return false;
    }
    return read_entry(*entry, bytes, max_bytes, error);
}

bool ZipReader::stream_entry(
    const ZipReaderEntry& entry,
    const std::function<bool(const std::uint8_t*, std::size_t)>& sink,
    std::wstring& error) const {
    error.clear();
    if (entry.is_directory) {
        error = core::tr(L"This file isn't inside the archive.");
        return false;
    }
    if ((entry.flags & 0x0001U) != 0) {
        error = core::tr(L"Password-protected entries aren't supported.");
        return false;
    }
    if (entry.method != 0 && entry.method != 8) {
        error = core::tr(L"This compression method isn't supported.");
        return false;
    }
    if (entry.method == 0) {
        return stream_stored_entry(entry, sink, error);
    }
    if (entry.size == 0) {
        return true;
    }
    if (entry.compressed_size > std::numeric_limits<std::size_t>::max()) {
        error = core::tr(L"The archive couldn't be read completely.");
        return false;
    }

    std::uint8_t header[30];
    if (!source_->read(entry.local_offset, header, sizeof(header)) ||
        read_u32(header) != kLocalHeaderSignature) {
        error = core::tr(L"The archive couldn't be read completely.");
        return false;
    }
    const std::uint16_t name_size = read_u16(header + 26);
    const std::uint16_t extra_size = read_u16(header + 28);
    const std::uint64_t data_offset =
        entry.local_offset + sizeof(header) + name_size + extra_size;
    if (data_offset > source_->size() ||
        entry.compressed_size > source_->size() - data_offset) {
        error = core::tr(L"The archive couldn't be read completely.");
        return false;
    }

    std::vector<std::uint8_t> compressed;
    try {
        compressed.resize(static_cast<std::size_t>(entry.compressed_size));
    } catch (const std::bad_alloc&) {
        error = core::tr(L"There is not enough memory");
        return false;
    }
    if (!compressed.empty() &&
        !source_->read(data_offset, compressed.data(), compressed.size())) {
        error = core::tr(L"The archive couldn't be read completely.");
        return false;
    }

    std::uint64_t produced = 0;
    if (!core::inflate_stream(compressed.data(), compressed.size(), entry.size, sink, produced)) {
        error = core::tr(L"The file couldn't be decompressed.");
        return false;
    }
    return true;
}

bool ZipReader::stream_stored_entry(
    const ZipReaderEntry& entry,
    const std::function<bool(const std::uint8_t*, std::size_t)>& sink,
    std::wstring& error) const {
    error.clear();
    if (entry.is_directory) {
        error = core::tr(L"This file isn't inside the archive.");
        return false;
    }
    if ((entry.flags & 0x0001U) != 0) {
        error = core::tr(L"Password-protected entries aren't supported.");
        return false;
    }
    if (entry.method != 0) {
        error = core::tr(L"This compression method isn't supported.");
        return false;
    }

    std::uint8_t header[30];
    if (!source_->read(entry.local_offset, header, sizeof(header)) ||
        read_u32(header) != kLocalHeaderSignature) {
        error = core::tr(L"The archive couldn't be read completely.");
        return false;
    }
    const std::uint16_t name_size = read_u16(header + 26);
    const std::uint16_t extra_size = read_u16(header + 28);
    const std::uint64_t data_offset =
        entry.local_offset + sizeof(header) + name_size + extra_size;
    if (data_offset + entry.size > source_->size()) {
        error = core::tr(L"The archive couldn't be read completely.");
        return false;
    }

    constexpr std::uint64_t kChunk = 1024U * 1024U;
    std::vector<std::uint8_t> buffer(static_cast<std::size_t>(kChunk));
    std::uint64_t copied = 0;
    while (copied < entry.size) {
        const std::size_t chunk =
            static_cast<std::size_t>(std::min<std::uint64_t>(entry.size - copied, kChunk));
        if (!source_->read(data_offset + copied, buffer.data(), chunk) ||
            !sink(buffer.data(), chunk)) {
            error = core::tr(L"The file could not be extracted from the archive.");
            return false;
        }
        copied += chunk;
    }
    return true;
}

} // namespace uf::platform
