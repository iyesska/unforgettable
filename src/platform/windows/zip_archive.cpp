#include "platform/windows/zip_archive.h"

#include "core/filesystem/path_utils.h"

#include <algorithm>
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

struct ZipEntry {
    std::vector<std::uint8_t> record;
    std::uint64_t local_offset = 0;
    /// Offset inside `record` of the 64-bit local offset when the central
    /// directory stores it in a ZIP64 extra field; SIZE_MAX otherwise.
    std::size_t zip64_local_offset_position = SIZE_MAX;
    std::vector<std::wstring> names;
    bool keep = true;
};

bool read_zip64_local_offset(const std::uint8_t* record, std::size_t extra_offset,
                             std::size_t extra_size, std::uint64_t& offset,
                             std::size_t& offset_position) {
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
            if (read_u32(record + 24) == 0xFFFFFFFFU) {
                if (payload + 8 > end) {
                    return false;
                }
                payload += 8;
            }
            if (read_u32(record + 20) == 0xFFFFFFFFU) {
                if (payload + 8 > end) {
                    return false;
                }
                payload += 8;
            }
            if (read_u32(record + 42) != 0xFFFFFFFFU) {
                return false;
            }
            if (payload + 8 > end) {
                return false;
            }
            offset = read_u64(record + payload);
            offset_position = payload;
            return true;
        }
        position += static_cast<std::size_t>(size) + 4;
        remaining -= static_cast<std::size_t>(size) + 4;
    }
    return false;
}

std::wstring make_temp_path(const std::wstring& directory) {
    static std::atomic<unsigned long> counter{ 0 };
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
        result = copy_range(source, temp.get(), entry.local_offset, end - entry.local_offset,
                            copy_buffer);
        position += end - entry.local_offset;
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
            if (entry.zip64_local_offset_position != SIZE_MAX) {
                write_u64(record.data() + entry.zip64_local_offset_position, found->second);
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
        if (read_u32(central.data() + position + 42) == 0xFFFFFFFFU) {
            if (!read_zip64_local_offset(central.data() + position,
                                         kCentralFixedSize + name_size, extra_size,
                                         entry.local_offset,
                                         entry.zip64_local_offset_position)) {
                return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
            }
        } else {
            entry.local_offset = read_u32(central.data() + position + 42);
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

    bool removed_any = false;
    for (ZipEntry& entry : entries) {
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

    const std::vector<std::uint8_t> comment(
        tail.begin() + static_cast<std::ptrdiff_t>(eocd_position + kEndFixedSize),
        tail.begin() + static_cast<std::ptrdiff_t>(eocd_position + kEndFixedSize + comment_size));
    return rewrite_archive(archive_path, source.get(), entries, cd_offset, comment);
}

} // namespace uf::platform
