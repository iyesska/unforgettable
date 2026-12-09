#include "platform/windows/zip_archive.h"

#include "core/filesystem/path_utils.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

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
constexpr std::size_t kCopyChunk = 1024 * 1024;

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

void write_u16(std::uint8_t* bytes, std::uint16_t value) {
    bytes[0] = static_cast<std::uint8_t>(value & 0xFF);
    bytes[1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
}

void write_u32(std::uint8_t* bytes, std::uint32_t value) {
    bytes[0] = static_cast<std::uint8_t>(value & 0xFF);
    bytes[1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
    bytes[2] = static_cast<std::uint8_t>((value >> 16) & 0xFF);
    bytes[3] = static_cast<std::uint8_t>((value >> 24) & 0xFF);
}

void write_u64(std::uint8_t* bytes, std::uint64_t value) {
    write_u32(bytes, static_cast<std::uint32_t>(value & 0xFFFFFFFFULL));
    write_u32(bytes + 4, static_cast<std::uint32_t>(value >> 32));
}

class ScopedHandle {
public:
    explicit ScopedHandle(HANDLE handle = INVALID_HANDLE_VALUE) : handle_(handle) {}
    ~ScopedHandle() {
        reset();
    }
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
    ScopedHandle(ScopedHandle&& other) noexcept : handle_(other.handle_) {
        other.handle_ = INVALID_HANDLE_VALUE;
    }
    ScopedHandle& operator=(ScopedHandle&& other) noexcept {
        if (this != &other) {
            reset();
            handle_ = other.handle_;
            other.handle_ = INVALID_HANDLE_VALUE;
        }
        return *this;
    }

    [[nodiscard]] HANDLE get() const {
        return handle_;
    }
    [[nodiscard]] bool valid() const {
        return handle_ != INVALID_HANDLE_VALUE;
    }
    void reset(HANDLE handle = INVALID_HANDLE_VALUE) {
        if (handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
        }
        handle_ = handle;
    }

private:
    HANDLE handle_;
};

bool read_exact(HANDLE file, std::uint64_t offset, void* data, std::size_t size) {
    LARGE_INTEGER position{};
    position.QuadPart = static_cast<LONGLONG>(offset);
    if (SetFilePointerEx(file, position, nullptr, FILE_BEGIN) == FALSE) {
        return false;
    }
    auto* bytes = static_cast<std::uint8_t*>(data);
    while (size > 0) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(size, kCopyChunk));
        DWORD read = 0;
        if (ReadFile(file, bytes, chunk, &read, nullptr) == FALSE || read == 0) {
            return false;
        }
        bytes += read;
        size -= read;
    }
    return true;
}

bool write_exact(HANDLE file, const void* data, std::size_t size) {
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    while (size > 0) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(size, kCopyChunk));
        DWORD written = 0;
        if (WriteFile(file, bytes, chunk, &written, nullptr) == FALSE || written == 0) {
            return false;
        }
        bytes += written;
        size -= written;
    }
    return true;
}

std::uint64_t file_size(HANDLE file) {
    LARGE_INTEGER size{};
    if (GetFileSizeEx(file, &size) == FALSE || size.QuadPart < 0) {
        return 0;
    }
    return static_cast<std::uint64_t>(size.QuadPart);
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

bool same_name(std::wstring_view left, std::wstring_view right) {
    if (left.size() != right.size() || left.size() > INT_MAX) {
        return false;
    }
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()), right.data(),
                                static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

bool entry_matches(std::wstring_view entry, std::wstring_view target) {
    if (target.empty()) {
        return false;
    }
    if (same_name(entry, target)) {
        return true;
    }
    return entry.size() > target.size() && entry[target.size()] == L'/' &&
           same_name(entry.substr(0, target.size()), target);
}

std::vector<std::wstring> decode_zip_names(const std::uint8_t* bytes, std::size_t length,
                                           std::uint16_t flags) {
    std::vector<std::wstring> names;
    if (length == 0 || length > static_cast<std::size_t>(INT_MAX)) {
        return names;
    }
    const auto add = [&](UINT code_page, DWORD decode_flags) {
        int count = MultiByteToWideChar(code_page, decode_flags,
                                       reinterpret_cast<const char*>(bytes),
                                       static_cast<int>(length), nullptr, 0);
        if (count <= 0) {
            return;
        }
        std::wstring name(static_cast<std::size_t>(count), L'\0');
        if (MultiByteToWideChar(code_page, decode_flags,
                                reinterpret_cast<const char*>(bytes), static_cast<int>(length),
                                name.data(), count) != count ||
            name.empty()) {
            return;
        }
        if (std::find(names.begin(), names.end(), name) == names.end()) {
            names.push_back(std::move(name));
        }
    };

    if ((flags & 0x0800) != 0) {
        add(CP_UTF8, MB_ERR_INVALID_CHARS);
    }
    add(CP_ACP, 0);
    add(CP_OEMCP, 0);
    add(437, 0);
    return names;
}

struct Zip64Positions {
    /// Offsets inside the central record of the 64-bit replacement values.
    std::size_t uncompressed = SIZE_MAX;
    std::size_t compressed = SIZE_MAX;
    std::size_t offset = SIZE_MAX;
};

struct ZipEntry {
    std::vector<std::uint8_t> record;
    std::uint64_t local_offset = 0;
    Zip64Positions zip64;
    std::vector<std::wstring> names;
    /// When set, the entry data is replaced by this file and stored uncompressed.
    std::wstring replacement_path;
    std::uint64_t replacement_size = 0;
    std::uint32_t replacement_crc = 0;
    /// When set, the local and central names are replaced by these UTF-8 bytes.
    std::vector<std::uint8_t> renamed_name;
    bool keep = true;
};

bool find_zip64_positions(const std::uint8_t* record, std::size_t extra_offset,
                          std::size_t extra_size, Zip64Positions& positions) {
    const bool need_uncompressed = read_u32(record + 24) == 0xFFFFFFFFU;
    const bool need_compressed = read_u32(record + 20) == 0xFFFFFFFFU;
    const bool need_offset = read_u32(record + 42) == 0xFFFFFFFFU;
    if (!need_uncompressed && !need_compressed && !need_offset) {
        return true;
    }

    std::size_t position = extra_offset;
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
                positions.uncompressed = payload;
                payload += 8;
            }
            if (need_compressed) {
                if (payload + 8 > end) {
                    return false;
                }
                positions.compressed = payload;
                payload += 8;
            }
            if (need_offset) {
                if (payload + 8 > end) {
                    return false;
                }
                positions.offset = payload;
            }
            return true;
        }
        position += static_cast<std::size_t>(size) + 4;
        remaining -= static_cast<std::size_t>(size) + 4;
    }
    return false;
}

std::uint16_t current_dos_date() {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    const int year = now.wYear < 1980 ? 1980 : now.wYear;
    return static_cast<std::uint16_t>(((year - 1980) << 9) | (now.wMonth << 5) | now.wDay);
}

std::uint16_t current_dos_time() {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    return static_cast<std::uint16_t>((now.wHour << 11) | (now.wMinute << 5) |
                                      (now.wSecond / 2));
}

std::wstring make_temp_path(const std::wstring& directory) {    static std::atomic<unsigned long> counter{ 0 };
    for (int attempt = 0; attempt < 32; ++attempt) {
        const std::wstring name =
            L"unforgettable-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(counter.fetch_add(1)) +
            L".zip.tmp";
        std::wstring path = core::join_path(directory, name);
        ScopedHandle file(CreateFileW(core::to_extended_path(path).c_str(),
                                     GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                     FILE_ATTRIBUTE_NORMAL, nullptr));
        if (file.valid()) {
            return path;
        }
        if (GetLastError() != ERROR_FILE_EXISTS) {
            return {};
        }
    }
    return {};
}

HRESULT copy_range(HANDLE source, HANDLE destination, std::uint64_t offset, std::uint64_t length,
                   std::vector<std::uint8_t>& buffer) {
    if (buffer.empty()) {
        buffer.resize(kCopyChunk);
    }
    while (length > 0) {
        const std::size_t chunk =
            static_cast<std::size_t>(std::min<std::uint64_t>(length, buffer.size()));
        if (!read_exact(source, offset, buffer.data(), chunk)) {
            const DWORD error = GetLastError();
            return HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_READ_FAULT : error);
        }
        if (!write_exact(destination, buffer.data(), chunk)) {
            const DWORD error = GetLastError();
            return HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_WRITE_FAULT : error);
        }
        offset += chunk;
        length -= chunk;
    }
    return S_OK;
}

std::uint32_t crc32_bytes(const std::uint8_t* data, std::size_t size, std::uint32_t seed) {
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> values{};
        for (std::uint32_t index = 0; index < 256; ++index) {
            std::uint32_t value = index;
            for (int bit = 0; bit < 8; ++bit) {
                value = (value >> 1) ^ (0xEDB88320U & (0U - (value & 1U)));
            }
            values[index] = value;
        }
        return values;
    }();

    std::uint32_t crc = seed;
    for (std::size_t index = 0; index < size; ++index) {
        crc = (crc >> 8) ^ table[(crc ^ data[index]) & 0xFFU];
    }
    return crc;
}

bool crc32_file(const std::wstring& path, std::uint64_t& size, std::uint32_t& crc) {
    ScopedHandle file(CreateFileW(core::to_extended_path(path).c_str(), GENERIC_READ,
                                  FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file.valid()) {
        return false;
    }
    LARGE_INTEGER length{};
    if (GetFileSizeEx(file.get(), &length) == FALSE || length.QuadPart < 0) {
        return false;
    }
    size = static_cast<std::uint64_t>(length.QuadPart);
    std::vector<std::uint8_t> buffer(kCopyChunk);
    std::uint32_t value = 0xFFFFFFFFU;
    std::uint64_t offset = 0;
    while (offset < size) {
        const std::size_t chunk = static_cast<std::size_t>(
            std::min<std::uint64_t>(size - offset, buffer.size()));
        if (!read_exact(file.get(), offset, buffer.data(), chunk)) {
            return false;
        }
        value = crc32_bytes(buffer.data(), chunk, value);
        offset += chunk;
    }
    crc = value ^ 0xFFFFFFFFU;
    return true;
}

std::vector<std::uint8_t> utf8_bytes(const std::wstring& text) {
    if (text.empty() || text.size() > static_cast<std::size_t>(INT_MAX)) {
        return {};
    }
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(),
                                           static_cast<int>(text.size()), nullptr, 0,
                                           nullptr, nullptr);
    if (length <= 0) {
        return {};
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length));
    if (WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                            reinterpret_cast<char*>(bytes.data()), length, nullptr,
                            nullptr) != length) {
        return {};
    }
    return bytes;
}

HRESULT write_replacement_entry(HANDLE source, HANDLE destination, const ZipEntry& entry,
                                std::uint64_t end, std::uint64_t& written) {
    if (entry.replacement_size > 0xFFFFFFFFULL ||
        entry.replacement_path.empty()) {
        return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    }
    std::uint8_t local[30];
    if (!read_exact(source, entry.local_offset, local, sizeof(local)) ||
        read_u32(local) != kLocalHeaderSignature) {
        return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }
    const std::uint16_t name_size = read_u16(local + 26);
    const std::uint16_t extra_size = read_u16(local + 28);
    const std::uint64_t data_start = entry.local_offset + 30 + name_size + extra_size;
    if (data_start > end) {
        return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }
    std::vector<std::uint8_t> name(name_size);
    if (name_size > 0 &&
        !read_exact(source, entry.local_offset + 30, name.data(), name.size())) {
        return HRESULT_FROM_WIN32(ERROR_READ_FAULT);
    }

    write_u16(local + 6, static_cast<std::uint16_t>(read_u16(local + 6) & ~0x0008U));
    write_u16(local + 8, 0);
    write_u32(local + 14, entry.replacement_crc);
    write_u32(local + 18, static_cast<std::uint32_t>(entry.replacement_size));
    write_u32(local + 22, static_cast<std::uint32_t>(entry.replacement_size));
    write_u16(local + 28, 0);
    if (!write_exact(destination, local, sizeof(local)) ||
        (!name.empty() && !write_exact(destination, name.data(), name.size()))) {
        const DWORD error = GetLastError();
        return HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_WRITE_FAULT : error);
    }

    ScopedHandle replacement(CreateFileW(core::to_extended_path(entry.replacement_path).c_str(),
                                         GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                         FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!replacement.valid()) {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    std::vector<std::uint8_t> buffer(kCopyChunk);
    std::uint64_t offset = 0;
    while (offset < entry.replacement_size) {
        const std::size_t chunk = static_cast<std::size_t>(
            std::min<std::uint64_t>(entry.replacement_size - offset, buffer.size()));
        if (!read_exact(replacement.get(), offset, buffer.data(), chunk)) {
            return HRESULT_FROM_WIN32(ERROR_READ_FAULT);
        }
        if (!write_exact(destination, buffer.data(), chunk)) {
            const DWORD error = GetLastError();
            return HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_WRITE_FAULT : error);
        }
        offset += chunk;
    }
    written = 30U + name_size + entry.replacement_size;
    return S_OK;
}

HRESULT write_renamed_entry(HANDLE source, HANDLE destination, const ZipEntry& entry,
                            std::uint64_t end, std::vector<std::uint8_t>& buffer,
                            std::uint64_t& written) {
    if (entry.renamed_name.empty() || entry.renamed_name.size() > 0xFFFFU) {
        return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    }
    std::uint8_t local[30];
    if (!read_exact(source, entry.local_offset, local, sizeof(local)) ||
        read_u32(local) != kLocalHeaderSignature) {
        return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }
    const std::uint16_t name_size = read_u16(local + 26);
    const std::uint16_t extra_size = read_u16(local + 28);
    const std::uint64_t data_start = entry.local_offset + 30 + name_size + extra_size;
    if (data_start > end) {
        return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }
    std::vector<std::uint8_t> extra(extra_size);
    if (extra_size > 0 &&
        !read_exact(source, entry.local_offset + 30 + name_size, extra.data(),
                    extra.size())) {
        return HRESULT_FROM_WIN32(ERROR_READ_FAULT);
    }

    write_u16(local + 6, static_cast<std::uint16_t>(read_u16(local + 6) | 0x0800U));
    write_u16(local + 26, static_cast<std::uint16_t>(entry.renamed_name.size()));
    if (!write_exact(destination, local, sizeof(local)) ||
        !write_exact(destination, entry.renamed_name.data(), entry.renamed_name.size()) ||
        (!extra.empty() && !write_exact(destination, extra.data(), extra.size()))) {
        const DWORD error = GetLastError();
        return HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_WRITE_FAULT : error);
    }
    const HRESULT result =
        copy_range(source, destination, data_start, end - data_start, buffer);
    if (FAILED(result)) {
        return result;
    }
    written = 30U + entry.renamed_name.size() + extra_size + (end - data_start);
    return S_OK;
}

bool verify_rewritten_archive(HANDLE file, std::uint64_t expected_entries,
                              std::uint64_t expected_cd_size,
                              std::uint64_t expected_cd_offset,
                              std::uint64_t expected_file_size, std::size_t comment_size,
                              bool zip64) {
    if (file_size(file) != expected_file_size ||
        expected_file_size < kEndFixedSize + comment_size) {
        return false;
    }
    std::uint8_t eocd[kEndFixedSize];
    if (!read_exact(file, expected_file_size - comment_size - kEndFixedSize, eocd,
                    sizeof(eocd))) {
        return false;
    }
    if (read_u32(eocd) != kEndOfCentralSignature || read_u16(eocd + 4) != 0 ||
        read_u16(eocd + 6) != 0 || read_u16(eocd + 20) != comment_size) {
        return false;
    }
    if (zip64) {
        if (read_u16(eocd + 8) != 0xFFFFU || read_u16(eocd + 10) != 0xFFFFU ||
            read_u32(eocd + 12) != 0xFFFFFFFFU || read_u32(eocd + 16) != 0xFFFFFFFFU) {
            return false;
        }
        const std::uint64_t eocd_offset = expected_file_size - comment_size - kEndFixedSize;
        if (eocd_offset < kZip64LocatorSize + kZip64EndFixedSize) {
            return false;
        }
        std::uint8_t locator[kZip64LocatorSize];
        if (!read_exact(file, eocd_offset - kZip64LocatorSize, locator, sizeof(locator)) ||
            read_u32(locator) != kZip64LocatorSignature || read_u32(locator + 4) != 0 ||
            read_u32(locator + 16) != 1) {
            return false;
        }
        const std::uint64_t zip64_offset = read_u64(locator + 8);
        if (zip64_offset != eocd_offset - kZip64LocatorSize - kZip64EndFixedSize) {
            return false;
        }
        std::uint8_t zip64_end[kZip64EndFixedSize];
        if (!read_exact(file, zip64_offset, zip64_end, sizeof(zip64_end)) ||
            read_u32(zip64_end) != kZip64EndSignature ||
            read_u64(zip64_end + 4) < 44 ||
            read_u32(zip64_end + 16) != 0 || read_u32(zip64_end + 20) != 0 ||
            read_u64(zip64_end + 24) != expected_entries ||
            read_u64(zip64_end + 32) != expected_entries ||
            read_u64(zip64_end + 40) != expected_cd_size ||
            read_u64(zip64_end + 48) != expected_cd_offset) {
            return false;
        }
    } else if (read_u16(eocd + 8) != expected_entries ||
               read_u16(eocd + 10) != expected_entries ||
               read_u32(eocd + 12) != expected_cd_size ||
               read_u32(eocd + 16) != expected_cd_offset) {
        return false;
    }
    std::uint8_t signature[4];
    if (expected_entries > 0) {
        if (!read_exact(file, expected_cd_offset, signature, sizeof(signature)) ||
            read_u32(signature) != kCentralHeaderSignature) {
            return false;
        }
    }
    return true;
}

HRESULT rewrite_archive(const std::wstring& archive_path, HANDLE source,
                        const std::vector<ZipEntry>& entries, std::uint64_t cd_offset,
                        const std::vector<std::uint8_t>& comment) {
    std::vector<std::uint64_t> all_offsets;
    all_offsets.reserve(entries.size());
    for (const ZipEntry& entry : entries) {
        all_offsets.push_back(entry.local_offset);
    }
    std::sort(all_offsets.begin(), all_offsets.end());
    if (std::adjacent_find(all_offsets.begin(), all_offsets.end()) != all_offsets.end()) {
        return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }

    std::vector<const ZipEntry*> kept;
    kept.reserve(entries.size());
    for (const ZipEntry& entry : entries) {
        if (entry.keep) {
            kept.push_back(&entry);
        }
    }
    std::sort(kept.begin(), kept.end(),
              [](const ZipEntry* left, const ZipEntry* right) {
                  return left->local_offset < right->local_offset;
              });

    const std::uint64_t prefix_end = all_offsets.empty() ? cd_offset : all_offsets.front();
    if (prefix_end > cd_offset) {
        return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }
    for (const ZipEntry* entry : kept) {
        const auto next = std::upper_bound(all_offsets.begin(), all_offsets.end(),
                                           entry->local_offset);
        const std::uint64_t end =
            next == all_offsets.end() ? cd_offset : *next;
        if (end <= entry->local_offset || end > cd_offset) {
            return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
        }
    }

    const std::wstring directory = core::parent_path(archive_path);
    const std::wstring temp_path = make_temp_path(directory.empty() ? L"." : directory);
    if (temp_path.empty()) {
        const DWORD error = GetLastError();
        return HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_CANNOT_MAKE : error);
    }
    ScopedHandle temp(CreateFileW(core::to_extended_path(temp_path).c_str(),
                                  GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!temp.valid()) {
        const DWORD error = GetLastError();
        DeleteFileW(core::to_extended_path(temp_path).c_str());
        return HRESULT_FROM_WIN32(error);
    }

    std::vector<std::uint8_t> copy_buffer(kCopyChunk);
    HRESULT result = copy_range(source, temp.get(), 0, prefix_end, copy_buffer);
    std::uint64_t position = prefix_end;
    std::unordered_map<std::uint64_t, std::uint64_t> new_offsets;
    new_offsets.reserve(kept.size());

    for (std::size_t index = 0; SUCCEEDED(result) && index < kept.size(); ++index) {
        const ZipEntry& entry = *kept[index];
        const auto next = std::upper_bound(all_offsets.begin(), all_offsets.end(),
                                           entry.local_offset);
        const std::uint64_t end = next == all_offsets.end() ? cd_offset : *next;
        new_offsets.emplace(entry.local_offset, position);
        std::uint64_t written = 0;
        if (!entry.replacement_path.empty()) {
            result = write_replacement_entry(source, temp.get(), entry, end, written);
        } else if (!entry.renamed_name.empty()) {
            result = write_renamed_entry(source, temp.get(), entry, end, copy_buffer, written);
        } else {
            written = end - entry.local_offset;
            result = copy_range(source, temp.get(), entry.local_offset, written, copy_buffer);
        }
        position += written;
    }

    const std::uint64_t new_cd_offset = position;
    const std::uint64_t cd_start = position;
    for (const ZipEntry& entry : entries) {
        if (SUCCEEDED(result) && entry.keep) {
            const auto found = new_offsets.find(entry.local_offset);
            if (found == new_offsets.end()) {
                result = HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
                break;
            }
            std::vector<std::uint8_t> record = entry.record;
            Zip64Positions zip64 = entry.zip64;
            if (!entry.renamed_name.empty()) {
                const std::size_t old_name_size = read_u16(record.data() + 28);
                const std::size_t extra_size = read_u16(record.data() + 30);
                const std::size_t entry_comment_size = read_u16(record.data() + 32);
                if (kCentralFixedSize + old_name_size + extra_size + entry_comment_size >
                    record.size()) {
                    result = HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
                    break;
                }
                std::vector<std::uint8_t> rebuilt(record.begin(),
                                                  record.begin() + kCentralFixedSize);
                rebuilt.insert(rebuilt.end(), entry.renamed_name.begin(),
                               entry.renamed_name.end());
                rebuilt.insert(
                    rebuilt.end(),
                    record.begin() + static_cast<std::ptrdiff_t>(
                                        kCentralFixedSize + old_name_size),
                    record.begin() + static_cast<std::ptrdiff_t>(
                                        kCentralFixedSize + old_name_size + extra_size +
                                        entry_comment_size));
                write_u16(rebuilt.data() + 8,
                          static_cast<std::uint16_t>(read_u16(rebuilt.data() + 8) | 0x0800U));
                write_u16(rebuilt.data() + 28,
                          static_cast<std::uint16_t>(entry.renamed_name.size()));
                record = std::move(rebuilt);
                zip64 = {};
                if (!find_zip64_positions(
                        record.data(),
                        kCentralFixedSize + entry.renamed_name.size(),
                        read_u16(record.data() + 30), zip64)) {
                    result = HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
                    break;
                }
            }
            if (!entry.replacement_path.empty()) {
                write_u16(record.data() + 8,
                          static_cast<std::uint16_t>(read_u16(record.data() + 8) & ~0x0008U));
                write_u16(record.data() + 10, 0);
                write_u32(record.data() + 16, entry.replacement_crc);
                if (zip64.uncompressed != SIZE_MAX) {
                    write_u64(record.data() + zip64.uncompressed, entry.replacement_size);
                } else {
                    write_u32(record.data() + 24,
                              static_cast<std::uint32_t>(entry.replacement_size));
                }
                if (zip64.compressed != SIZE_MAX) {
                    write_u64(record.data() + zip64.compressed, entry.replacement_size);
                } else {
                    write_u32(record.data() + 20,
                              static_cast<std::uint32_t>(entry.replacement_size));
                }
            }
            if (zip64.offset != SIZE_MAX) {
                write_u64(record.data() + zip64.offset, found->second);
            } else if (found->second <= 0xFFFFFFFFULL) {
                write_u32(record.data() + 42, static_cast<std::uint32_t>(found->second));
            } else {
                result = HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
                break;
            }
            if (!write_exact(temp.get(), record.data(), record.size())) {
                const DWORD error = GetLastError();
                result = HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_WRITE_FAULT : error);
                break;
            }
            position += record.size();
        }
    }

    const std::uint64_t cd_size = position - cd_start;
    const bool zip64 = kept.size() > 0xFFFFU || new_cd_offset > 0xFFFFFFFFULL ||
                       cd_size > 0xFFFFFFFFULL;
    if (SUCCEEDED(result) && comment.size() > 0xFFFFU) {
        result = HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    }

    std::vector<std::uint8_t> eocd(kEndFixedSize);
    if (SUCCEEDED(result)) {
        if (zip64) {
            std::uint8_t zip64_end[kZip64EndFixedSize]{};
            write_u32(zip64_end, kZip64EndSignature);
            write_u64(zip64_end + 4, 44);
            write_u16(zip64_end + 12, 45);
            write_u16(zip64_end + 14, 45);
            write_u32(zip64_end + 16, 0);
            write_u32(zip64_end + 20, 0);
            write_u64(zip64_end + 24, kept.size());
            write_u64(zip64_end + 32, kept.size());
            write_u64(zip64_end + 40, cd_size);
            write_u64(zip64_end + 48, new_cd_offset);
            if (!write_exact(temp.get(), zip64_end, sizeof(zip64_end))) {
                const DWORD error = GetLastError();
                result = HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_WRITE_FAULT : error);
            }
            std::uint8_t locator[kZip64LocatorSize]{};
            if (SUCCEEDED(result)) {
                write_u32(locator, kZip64LocatorSignature);
                write_u32(locator + 4, 0);
                write_u64(locator + 8, position);
                write_u32(locator + 16, 1);
                if (!write_exact(temp.get(), locator, sizeof(locator))) {
                    const DWORD error = GetLastError();
                    result =
                        HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_WRITE_FAULT : error);
                }
            }
            position += sizeof(zip64_end) + sizeof(locator);
        }
        write_u32(eocd.data(), kEndOfCentralSignature);
        write_u16(eocd.data() + 4, 0);
        write_u16(eocd.data() + 6, 0);
        write_u16(eocd.data() + 8,
                  zip64 ? 0xFFFFU : static_cast<std::uint16_t>(kept.size()));
        write_u16(eocd.data() + 10,
                  zip64 ? 0xFFFFU : static_cast<std::uint16_t>(kept.size()));
        write_u32(eocd.data() + 12,
                  zip64 ? 0xFFFFFFFFU : static_cast<std::uint32_t>(cd_size));
        write_u32(eocd.data() + 16,
                  zip64 ? 0xFFFFFFFFU : static_cast<std::uint32_t>(new_cd_offset));
        write_u16(eocd.data() + 20, static_cast<std::uint16_t>(comment.size()));
        if (SUCCEEDED(result) &&
            (!write_exact(temp.get(), eocd.data(), eocd.size()) ||
             (!comment.empty() && !write_exact(temp.get(), comment.data(), comment.size())))) {
            const DWORD error = GetLastError();
            result = HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_WRITE_FAULT : error);
        }
    }

    if (SUCCEEDED(result) &&
        !verify_rewritten_archive(temp.get(), kept.size(), cd_size, new_cd_offset,
                                  position + eocd.size() + comment.size(), comment.size(),
                                  zip64)) {
        result = HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
    }
    if (SUCCEEDED(result) && FlushFileBuffers(temp.get()) == FALSE) {
        const DWORD error = GetLastError();
        result = HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_WRITE_FAULT : error);
    }

    BY_HANDLE_FILE_INFORMATION information{};
    const bool have_information = GetFileInformationByHandle(source, &information) != FALSE;
    temp.reset();
    if (SUCCEEDED(result) && have_information) {
        ScopedHandle metadata(CreateFileW(core::to_extended_path(temp_path).c_str(),
                                          FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr,
                                          OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (metadata.valid()) {
            SetFileTime(metadata.get(), &information.ftCreationTime,
                        &information.ftLastAccessTime, &information.ftLastWriteTime);
        }
        SetFileAttributesW(core::to_extended_path(temp_path).c_str(),
                           information.dwFileAttributes & ~FILE_ATTRIBUTE_READONLY);
    }

    if (SUCCEEDED(result)) {
        const std::wstring extended_archive = core::to_extended_path(archive_path);
        const std::wstring extended_temp = core::to_extended_path(temp_path);
        bool replaced = false;
        for (int attempt = 0; attempt < 20 && !replaced; ++attempt) {
            replaced =
                ReplaceFileW(extended_archive.c_str(), extended_temp.c_str(), nullptr,
                             REPLACEFILE_WRITE_THROUGH, nullptr, nullptr) != FALSE;
            if (!replaced && (GetLastError() == ERROR_SHARING_VIOLATION ||
                              GetLastError() == ERROR_ACCESS_DENIED || attempt < 5)) {
                Sleep(100);
            } else {
                break;
            }
        }
        if (!replaced) {
            replaced = MoveFileExW(extended_temp.c_str(), extended_archive.c_str(),
                                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
        }
        if (!replaced) {
            result = HRESULT_FROM_WIN32(GetLastError());
        }
    }

    if (FAILED(result)) {
        DeleteFileW(core::to_extended_path(temp_path).c_str());
    }
    return result;
}

struct RewriteSource {
    ScopedHandle file;
    std::uint64_t cd_offset = 0;
    std::vector<ZipEntry> entries;
    std::vector<std::uint8_t> comment;
};

HRESULT open_rewrite_source(const std::wstring& archive_path, RewriteSource& result) {
    const std::wstring extended_archive = core::to_extended_path(archive_path);
    const DWORD attributes = GetFileAttributesW(extended_archive.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    if (attributes & FILE_ATTRIBUTE_READONLY) {
        return HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);
    }

    ScopedHandle source(CreateFileW(extended_archive.c_str(), GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!source.valid()) {
        return HRESULT_FROM_WIN32(GetLastError());
    }

    const std::uint64_t size = file_size(source.get());
    if (size < kEndFixedSize) {
        return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }

    const std::uint64_t tail_size =
        std::min<std::uint64_t>(size, static_cast<std::uint64_t>(kEndFixedSize) + 0xFFFFULL);
    std::vector<std::uint8_t> tail(static_cast<std::size_t>(tail_size));
    if (!read_exact(source.get(), size - tail_size, tail.data(), tail.size())) {
        return HRESULT_FROM_WIN32(ERROR_READ_FAULT);
    }

    std::size_t eocd_position = SIZE_MAX;
    const std::size_t earliest_eocd =
        tail.size() >= kEndFixedSize ? tail.size() - kEndFixedSize : 0;
    for (std::size_t index = earliest_eocd + 1; index-- > 0;) {
        if (index + kEndFixedSize <= tail.size() &&
            read_u32(tail.data() + index) == kEndOfCentralSignature) {
            eocd_position = index;
            break;
        }
    }
    if (eocd_position == SIZE_MAX || eocd_position + kEndFixedSize > tail.size()) {
        return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }

    const std::uint16_t disk_number = read_u16(tail.data() + eocd_position + 4);
    const std::uint16_t central_disk = read_u16(tail.data() + eocd_position + 6);
    const std::uint16_t entries_on_disk = read_u16(tail.data() + eocd_position + 8);
    const std::uint16_t entries_total16 = read_u16(tail.data() + eocd_position + 10);
    const std::uint32_t cd_size32 = read_u32(tail.data() + eocd_position + 12);
    const std::uint32_t cd_offset32 = read_u32(tail.data() + eocd_position + 16);
    const std::uint16_t comment_size = read_u16(tail.data() + eocd_position + 20);
    const std::uint64_t eocd_offset = size - tail_size + eocd_position;

    if (eocd_position + kEndFixedSize + comment_size > tail.size() || disk_number != 0 ||
        central_disk != 0 || entries_on_disk != entries_total16) {
        return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }

    std::uint64_t entries_total = entries_total16;
    std::uint64_t cd_size = cd_size32;
    std::uint64_t cd_offset = cd_offset32;
    bool zip64 = false;
    std::uint64_t cd_end = eocd_offset;
    if (eocd_offset >= kZip64LocatorSize) {
        std::uint8_t locator[kZip64LocatorSize];
        if (!read_exact(source.get(), eocd_offset - kZip64LocatorSize, locator,
                        sizeof(locator))) {
            return HRESULT_FROM_WIN32(ERROR_READ_FAULT);
        }
        if (read_u32(locator) == kZip64LocatorSignature) {
            if (read_u32(locator + 4) != 0 || read_u32(locator + 16) != 1) {
                return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
            }
            const std::uint64_t zip64_eocd_offset = read_u64(locator + 8);
            if (zip64_eocd_offset + kZip64EndFixedSize > eocd_offset - kZip64LocatorSize) {
                return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
            }
            std::uint8_t zip64_end[kZip64EndFixedSize];
            if (!read_exact(source.get(), zip64_eocd_offset, zip64_end, sizeof(zip64_end)) ||
                read_u32(zip64_end) != kZip64EndSignature ||
                read_u64(zip64_end + 4) < 44) {
                return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
            }
            if (zip64_eocd_offset + 12 + read_u64(zip64_end + 4) >
                eocd_offset - kZip64LocatorSize) {
                return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
            }
            const std::uint32_t zip64_disk = read_u32(zip64_end + 16);
            const std::uint32_t zip64_central_disk = read_u32(zip64_end + 20);
            const std::uint64_t zip64_entries_on_disk = read_u64(zip64_end + 24);
            entries_total = read_u64(zip64_end + 32);
            cd_size = read_u64(zip64_end + 40);
            cd_offset = read_u64(zip64_end + 48);
            if (zip64_disk != 0 || zip64_central_disk != 0 ||
                zip64_entries_on_disk != entries_total) {
                return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
            }
            cd_end = zip64_eocd_offset;
            zip64 = true;
        }
    }
    if (!zip64 && (entries_total16 == 0xFFFFU || cd_size32 == 0xFFFFFFFFU ||
                   cd_offset32 == 0xFFFFFFFFU)) {
        return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }
    if (cd_offset + cd_size > cd_end || cd_size > kCentralDirectoryLimit) {
        return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }

    std::vector<std::uint8_t> central(static_cast<std::size_t>(cd_size));
    if (cd_size > 0 &&
        !read_exact(source.get(), cd_offset, central.data(), central.size())) {
        return HRESULT_FROM_WIN32(ERROR_READ_FAULT);
    }

    std::vector<ZipEntry> entries;
    entries.reserve(static_cast<std::size_t>(
        std::min<std::uint64_t>(entries_total, kCentralDirectoryLimit / kCentralFixedSize)));
    std::vector<std::uint8_t> signature_window;
    std::uint64_t signature_window_offset = 0;
    constexpr std::size_t kSignatureWindowSize = 256U * 1024U;
    const auto has_local_signature = [&](std::uint64_t offset) {
        if (offset + 4 > cd_offset) {
            return false;
        }
        if (offset < signature_window_offset ||
            offset + 4 > signature_window_offset + signature_window.size()) {
            signature_window_offset = offset;
            const std::uint64_t available =
                std::min<std::uint64_t>(kSignatureWindowSize, cd_offset - offset);
            signature_window.resize(static_cast<std::size_t>(available));
            if (!read_exact(source.get(), offset, signature_window.data(),
                            signature_window.size())) {
                return false;
            }
        }
        const std::size_t local = static_cast<std::size_t>(offset - signature_window_offset);
        return read_u32(signature_window.data() + local) == kLocalHeaderSignature;
    };
    std::size_t position = 0;
    while (position + kCentralFixedSize <= central.size()) {
        if (read_u32(central.data() + position) != kCentralHeaderSignature) {
            break;
        }
        const std::uint16_t name_size = read_u16(central.data() + position + 28);
        const std::uint16_t extra_size = read_u16(central.data() + position + 30);
        const std::uint16_t entry_comment_size = read_u16(central.data() + position + 32);
        const std::size_t record_size = kCentralFixedSize + name_size + extra_size +
                                        entry_comment_size;
        if (position + record_size > central.size() || name_size == 0) {
            return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
        }

        ZipEntry entry;
        entry.record.assign(central.begin() + static_cast<std::ptrdiff_t>(position),
                            central.begin() + static_cast<std::ptrdiff_t>(position + record_size));
        if (!find_zip64_positions(central.data() + position,
                                  kCentralFixedSize + name_size, extra_size, entry.zip64)) {
            return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
        }
        if (entry.zip64.offset != SIZE_MAX) {
            entry.local_offset =
                read_u64(central.data() + position + entry.zip64.offset);
        } else if (read_u32(central.data() + position + 42) != 0xFFFFFFFFU) {
            entry.local_offset = read_u32(central.data() + position + 42);
        } else {
            return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
        }
        entry.names = decode_zip_names(central.data() + position + kCentralFixedSize, name_size,
                                       read_u16(central.data() + position + 8));
        if (entry.names.empty() || entry.local_offset >= cd_offset ||
            !has_local_signature(entry.local_offset)) {
            return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
        }
        entries.push_back(std::move(entry));
        position += record_size;
    }

    if (static_cast<std::uint64_t>(entries.size()) != entries_total ||
        (position < central.size() &&
         (position + 4 > central.size() ||
          read_u32(central.data() + position) != 0x05054b50))) {
        return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
    }

    result.file = std::move(source);
    result.cd_offset = cd_offset;
    result.entries = std::move(entries);
    result.comment.assign(
        tail.begin() + static_cast<std::ptrdiff_t>(eocd_position + kEndFixedSize),
        tail.begin() + static_cast<std::ptrdiff_t>(eocd_position + kEndFixedSize + comment_size));
    return S_OK;
}

} // namespace

HRESULT remove_zip_entries(const std::wstring& archive_path,
                           const std::vector<std::wstring>& names) {
    std::vector<std::wstring> targets;
    targets.reserve(names.size());
    for (const std::wstring& name : names) {
        std::wstring normalized = normalize_name(name);
        if (!normalized.empty()) {
            targets.push_back(std::move(normalized));
        }
    }
    if (archive_path.empty() || targets.empty()) {
        return E_INVALIDARG;
    }

    RewriteSource source;
    const HRESULT opened = open_rewrite_source(archive_path, source);
    if (FAILED(opened)) {
        return opened;
    }

    bool removed_any = false;
    for (ZipEntry& entry : source.entries) {
        bool matches = false;
        for (const std::wstring& name : entry.names) {
            const std::wstring normalized = normalize_name(name);
            for (const std::wstring& target : targets) {
                if (entry_matches(normalized, target)) {
                    matches = true;
                    break;
                }
            }
            if (matches) {
                break;
            }
        }
        if (matches) {
            entry.keep = false;
            removed_any = true;
        }
    }
    if (!removed_any) {
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }

    return rewrite_archive(archive_path, source.file.get(), source.entries, source.cd_offset,
                           source.comment);
}

HRESULT replace_zip_entry(const std::wstring& archive_path, const std::wstring& name,
                          const std::wstring& source_file) {
    const std::wstring target = normalize_name(name);
    if (archive_path.empty() || target.empty() || source_file.empty()) {
        return E_INVALIDARG;
    }

    RewriteSource source;
    const HRESULT opened = open_rewrite_source(archive_path, source);
    if (FAILED(opened)) {
        return opened;
    }

    std::uint64_t replacement_size = 0;
    std::uint32_t replacement_crc = 0;
    if (!crc32_file(source_file, replacement_size, replacement_crc)) {
        const DWORD error = GetLastError();
        return HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_READ_FAULT : error);
    }
    if (replacement_size > 0xFFFFFFFFULL) {
        return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    }

    bool matched = false;
    for (ZipEntry& entry : source.entries) {
        for (const std::wstring& entry_name : entry.names) {
            if (same_name(normalize_name(entry_name), target)) {
                entry.replacement_path = source_file;
                entry.replacement_size = replacement_size;
                entry.replacement_crc = replacement_crc;
                matched = true;
                break;
            }
        }
        if (matched) {
            break;
        }
    }
    if (!matched) {
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }

    return rewrite_archive(archive_path, source.file.get(), source.entries, source.cd_offset,
                           source.comment);
}

HRESULT rename_zip_entry(const std::wstring& archive_path, const std::wstring& old_name,
                         const std::wstring& new_name) {
    const std::wstring target = normalize_name(old_name);
    const std::wstring replacement = normalize_name(new_name);
    if (archive_path.empty() || target.empty() || replacement.empty()) {
        return E_INVALIDARG;
    }

    RewriteSource source;
    const HRESULT opened = open_rewrite_source(archive_path, source);
    if (FAILED(opened)) {
        return opened;
    }

    bool matched = false;
    for (const ZipEntry& entry : source.entries) {
        bool entry_matched = false;
        for (const std::wstring& name : entry.names) {
            const std::wstring normalized = normalize_name(name);
            if (entry_matches(normalized, target)) {
                entry_matched = true;
                break;
            }
            if (entry_matches(normalized, replacement)) {
                return HRESULT_FROM_WIN32(ERROR_FILE_EXISTS);
            }
        }
        if (entry_matched) {
            matched = true;
        }
    }
    if (!matched) {
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }

    for (ZipEntry& entry : source.entries) {
        std::wstring actual;
        std::wstring normalized;
        for (const std::wstring& name : entry.names) {
            const std::wstring candidate = normalize_name(name);
            if (entry_matches(candidate, target)) {
                actual = name;
                normalized = candidate;
                break;
            }
        }
        if (actual.empty()) {
            continue;
        }

        std::wstring renamed = replacement;
        if (normalized.size() > target.size()) {
            renamed += normalized.substr(target.size());
        } else if (actual.back() == L'/') {
            renamed.push_back(L'/');
        }
        entry.renamed_name = utf8_bytes(renamed);
        if (entry.renamed_name.empty()) {
            return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
        }
    }

    return rewrite_archive(archive_path, source.file.get(), source.entries, source.cd_offset,
                           source.comment);
}

HRESULT create_empty_zip(const std::wstring& archive_path) {
    if (archive_path.empty()) {
        return E_INVALIDARG;
    }

    ScopedHandle file(CreateFileW(core::to_extended_path(archive_path).c_str(), GENERIC_WRITE, 0,
                                  nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file.valid()) {
        return HRESULT_FROM_WIN32(GetLastError());
    }

    std::uint8_t eocd[kEndFixedSize]{};
    write_u32(eocd, kEndOfCentralSignature);
    HRESULT result = S_OK;
    if (!write_exact(file.get(), eocd, sizeof(eocd))) {
        const DWORD error = GetLastError();
        result = HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_WRITE_FAULT : error);
    }
    if (SUCCEEDED(result) && FlushFileBuffers(file.get()) == FALSE) {
        const DWORD error = GetLastError();
        result = HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_WRITE_FAULT : error);
    }
    file.reset();
    if (FAILED(result)) {
        DeleteFileW(core::to_extended_path(archive_path).c_str());
    }
    return result;
}

HRESULT add_zip_entry(const std::wstring& archive_path, const std::wstring& name,
                      const std::wstring& source_file, bool directory) {
    std::wstring target = normalize_name(name);
    if (archive_path.empty() || target.empty()) {
        return E_INVALIDARG;
    }
    std::wstring entry_path = target;
    if (directory) {
        entry_path.push_back(L'/');
    }
    const std::vector<std::uint8_t> entry_name = utf8_bytes(entry_path);
    if (entry_name.empty() || entry_name.size() > 0xFFFFU) {
        return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    }

    RewriteSource source;
    HRESULT result = open_rewrite_source(archive_path, source);
    if (FAILED(result)) {
        return result;
    }
    for (const ZipEntry& entry : source.entries) {
        for (const std::wstring& existing : entry.names) {
            if (same_name(normalize_name(existing), target)) {
                return HRESULT_FROM_WIN32(ERROR_FILE_EXISTS);
            }
        }
    }

    std::uint64_t data_size = 0;
    std::uint32_t data_crc = 0;
    if (!directory && !source_file.empty()) {
        if (!crc32_file(source_file, data_size, data_crc)) {
            const DWORD error = GetLastError();
            return HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_READ_FAULT : error);
        }
        if (data_size > 0xFFFFFFFFULL) {
            return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        }
    }

    const std::wstring directory_path = core::parent_path(archive_path);
    const std::wstring temp_path =
        make_temp_path(directory_path.empty() ? L"." : directory_path);
    if (temp_path.empty()) {
        const DWORD error = GetLastError();
        return HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_CANNOT_MAKE : error);
    }
    ScopedHandle temp(CreateFileW(core::to_extended_path(temp_path).c_str(),
                                  GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!temp.valid()) {
        const DWORD error = GetLastError();
        DeleteFileW(core::to_extended_path(temp_path).c_str());
        return HRESULT_FROM_WIN32(error);
    }

    std::vector<std::uint8_t> copy_buffer(kCopyChunk);
    result = copy_range(source.file.get(), temp.get(), 0, source.cd_offset, copy_buffer);
    std::uint64_t position = source.cd_offset;
    const std::uint64_t local_offset = position;

    const std::uint16_t dos_date = current_dos_date();
    const std::uint16_t dos_time = current_dos_time();
    std::vector<std::uint8_t> local(30, 0);
    write_u32(local.data(), kLocalHeaderSignature);
    write_u16(local.data() + 4, 20);
    write_u16(local.data() + 6, 0x0800U);
    write_u16(local.data() + 8, 0);
    write_u16(local.data() + 10, dos_time);
    write_u16(local.data() + 12, dos_date);
    write_u32(local.data() + 14, data_crc);
    write_u32(local.data() + 18, static_cast<std::uint32_t>(data_size));
    write_u32(local.data() + 22, static_cast<std::uint32_t>(data_size));
    write_u16(local.data() + 26, static_cast<std::uint16_t>(entry_name.size()));
    write_u16(local.data() + 28, 0);
    if (SUCCEEDED(result) &&
        (!write_exact(temp.get(), local.data(), local.size()) ||
         !write_exact(temp.get(), entry_name.data(), entry_name.size()))) {
        const DWORD error = GetLastError();
        result = HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_WRITE_FAULT : error);
    }
    position += local.size() + entry_name.size();

    if (SUCCEEDED(result) && data_size > 0) {
        ScopedHandle input(CreateFileW(core::to_extended_path(source_file).c_str(), GENERIC_READ,
                                       FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                       FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
        if (!input.valid()) {
            result = HRESULT_FROM_WIN32(GetLastError());
        }
        std::uint64_t remaining = data_size;
        while (SUCCEEDED(result) && remaining > 0) {
            const DWORD request =
                static_cast<DWORD>(std::min<std::uint64_t>(remaining, copy_buffer.size()));
            DWORD read = 0;
            if (ReadFile(input.get(), copy_buffer.data(), request, &read, nullptr) == FALSE ||
                read == 0) {
                result = HRESULT_FROM_WIN32(ERROR_READ_FAULT);
                break;
            }
            if (!write_exact(temp.get(), copy_buffer.data(), read)) {
                const DWORD error = GetLastError();
                result = HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_WRITE_FAULT : error);
                break;
            }
            remaining -= read;
        }
    }
    position += data_size;

    const std::uint64_t cd_start = position;
    for (std::size_t index = 0; SUCCEEDED(result) && index < source.entries.size(); ++index) {
        const std::vector<std::uint8_t>& record = source.entries[index].record;
        if (!write_exact(temp.get(), record.data(), record.size())) {
            const DWORD error = GetLastError();
            result = HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_WRITE_FAULT : error);
            break;
        }
        position += record.size();
    }

    std::vector<std::uint8_t> zip64_extra;
    std::uint32_t central_offset = static_cast<std::uint32_t>(local_offset);
    if (local_offset > 0xFFFFFFFFULL) {
        central_offset = 0xFFFFFFFFU;
        zip64_extra.resize(12, 0);
        write_u16(zip64_extra.data(), 0x0001U);
        write_u16(zip64_extra.data() + 2, 8);
        write_u64(zip64_extra.data() + 4, local_offset);
    }
    std::vector<std::uint8_t> central(46, 0);
    write_u32(central.data(), kCentralHeaderSignature);
    write_u16(central.data() + 4, 20);
    write_u16(central.data() + 6, zip64_extra.empty() ? 20 : 45);
    write_u16(central.data() + 8, 0x0800U);
    write_u16(central.data() + 10, 0);
    write_u16(central.data() + 12, dos_time);
    write_u16(central.data() + 14, dos_date);
    write_u32(central.data() + 16, data_crc);
    write_u32(central.data() + 20, static_cast<std::uint32_t>(data_size));
    write_u32(central.data() + 24, static_cast<std::uint32_t>(data_size));
    write_u16(central.data() + 28, static_cast<std::uint16_t>(entry_name.size()));
    write_u16(central.data() + 30, static_cast<std::uint16_t>(zip64_extra.size()));
    write_u16(central.data() + 32, 0);
    write_u16(central.data() + 34, 0);
    write_u16(central.data() + 36, 0);
    write_u32(central.data() + 38, directory ? 0x10U : 0U);
    write_u32(central.data() + 42, central_offset);
    if (SUCCEEDED(result) &&
        (!write_exact(temp.get(), central.data(), central.size()) ||
         !write_exact(temp.get(), entry_name.data(), entry_name.size()) ||
         (!zip64_extra.empty() &&
          !write_exact(temp.get(), zip64_extra.data(), zip64_extra.size())))) {
        const DWORD error = GetLastError();
        result = HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_WRITE_FAULT : error);
    }
    position += central.size() + entry_name.size() + zip64_extra.size();

    const std::uint64_t cd_size = position - cd_start;
    const std::uint64_t total_entries = source.entries.size() + 1;
    const bool zip64 = total_entries > 0xFFFFU || cd_start > 0xFFFFFFFFULL ||
                       cd_size > 0xFFFFFFFFULL;
    if (SUCCEEDED(result) && source.comment.size() > 0xFFFFU) {
        result = HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    }

    std::vector<std::uint8_t> eocd(kEndFixedSize, 0);
    if (SUCCEEDED(result)) {
        if (zip64) {
            std::uint8_t zip64_end[kZip64EndFixedSize]{};
            write_u32(zip64_end, kZip64EndSignature);
            write_u64(zip64_end + 4, 44);
            write_u16(zip64_end + 12, 45);
            write_u16(zip64_end + 14, 45);
            write_u32(zip64_end + 16, 0);
            write_u32(zip64_end + 20, 0);
            write_u64(zip64_end + 24, total_entries);
            write_u64(zip64_end + 32, total_entries);
            write_u64(zip64_end + 40, cd_size);
            write_u64(zip64_end + 48, cd_start);
            if (!write_exact(temp.get(), zip64_end, sizeof(zip64_end))) {
                const DWORD error = GetLastError();
                result = HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_WRITE_FAULT : error);
            }
            std::uint8_t locator[kZip64LocatorSize]{};
            if (SUCCEEDED(result)) {
                write_u32(locator, kZip64LocatorSignature);
                write_u32(locator + 4, 0);
                write_u64(locator + 8, position);
                write_u32(locator + 16, 1);
                if (!write_exact(temp.get(), locator, sizeof(locator))) {
                    const DWORD error = GetLastError();
                    result =
                        HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_WRITE_FAULT : error);
                }
            }
            position += sizeof(zip64_end) + sizeof(locator);
        }
        write_u32(eocd.data(), kEndOfCentralSignature);
        write_u16(eocd.data() + 4, 0);
        write_u16(eocd.data() + 6, 0);
        write_u16(eocd.data() + 8,
                  zip64 ? 0xFFFFU : static_cast<std::uint16_t>(total_entries));
        write_u16(eocd.data() + 10,
                  zip64 ? 0xFFFFU : static_cast<std::uint16_t>(total_entries));
        write_u32(eocd.data() + 12,
                  zip64 ? 0xFFFFFFFFU : static_cast<std::uint32_t>(cd_size));
        write_u32(eocd.data() + 16,
                  zip64 ? 0xFFFFFFFFU : static_cast<std::uint32_t>(cd_start));
        write_u16(eocd.data() + 20, static_cast<std::uint16_t>(source.comment.size()));
        if (SUCCEEDED(result) &&
            (!write_exact(temp.get(), eocd.data(), eocd.size()) ||
             (!source.comment.empty() &&
              !write_exact(temp.get(), source.comment.data(), source.comment.size())))) {
            const DWORD error = GetLastError();
            result = HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_WRITE_FAULT : error);
        }
    }

    if (SUCCEEDED(result) &&
        !verify_rewritten_archive(temp.get(), total_entries, cd_size, cd_start,
                                  position + eocd.size() + source.comment.size(),
                                  source.comment.size(), zip64)) {
        result = HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
    }
    if (SUCCEEDED(result) && FlushFileBuffers(temp.get()) == FALSE) {
        const DWORD error = GetLastError();
        result = HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_WRITE_FAULT : error);
    }

    BY_HANDLE_FILE_INFORMATION information{};
    const bool have_information = GetFileInformationByHandle(source.file.get(), &information) != FALSE;
    temp.reset();
    if (SUCCEEDED(result) && have_information) {
        ScopedHandle metadata(CreateFileW(core::to_extended_path(temp_path).c_str(),
                                          FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr,
                                          OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (metadata.valid()) {
            SetFileTime(metadata.get(), &information.ftCreationTime,
                        &information.ftLastAccessTime, &information.ftLastWriteTime);
        }
        SetFileAttributesW(core::to_extended_path(temp_path).c_str(),
                           information.dwFileAttributes & ~FILE_ATTRIBUTE_READONLY);
    }

    if (SUCCEEDED(result)) {
        const std::wstring extended_archive = core::to_extended_path(archive_path);
        const std::wstring extended_temp = core::to_extended_path(temp_path);
        bool replaced = false;
        for (int attempt = 0; attempt < 20 && !replaced; ++attempt) {
            replaced =
                ReplaceFileW(extended_archive.c_str(), extended_temp.c_str(), nullptr,
                             REPLACEFILE_WRITE_THROUGH, nullptr, nullptr) != FALSE;
            if (!replaced && (GetLastError() == ERROR_SHARING_VIOLATION ||
                              GetLastError() == ERROR_ACCESS_DENIED || attempt < 5)) {
                Sleep(100);
            } else {
                break;
            }
        }
        if (!replaced) {
            replaced = MoveFileExW(extended_temp.c_str(), extended_archive.c_str(),
                                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
        }
        if (!replaced) {
            result = HRESULT_FROM_WIN32(GetLastError());
        }
    }

    if (FAILED(result)) {
        DeleteFileW(core::to_extended_path(temp_path).c_str());
    }
    return result;
}

} // namespace uf::platform
