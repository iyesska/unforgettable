#include "services/preview_loader.h"
#include "core/filesystem/directory_size.h"
#include "core/filesystem/format_utils.h"
#include "core/filesystem/search.h"
#include "core/text/localization.h"

#include "platform/windows/archive.h"
#include "platform/windows/shell_image.h"

#include <windows.h>

#include <shlwapi.h>
#include <shobjidl.h>
#include <shlguid.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace uf::services {
namespace {

using Microsoft::WRL::ComPtr;

constexpr std::uint32_t kMaxImageDimension = 1280;
constexpr std::size_t kMaxTextRead = 64 * 1024;
constexpr std::size_t kMaxArchiveTextRead = 1024 * 1024;
constexpr std::size_t kMaxArchiveImageBytes = 128 * 1024 * 1024;
constexpr DWORD kShellImageTimeoutMs = 4000;

constexpr std::array<std::wstring_view, 16> kImageExtensions{
    L"png", L"jpg", L"jpeg", L"jpe", L"jfif", L"bmp", L"gif", L"tif",
    L"tiff", L"ico", L"webp", L"heic", L"heif", L"avif", L"dib", L"wdp",
};

std::wstring extension_of(std::wstring_view path) {
    const std::size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring_view::npos) {
        return {};
    }
    const std::size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring_view::npos && dot < slash) {
        return {};
    }
    std::wstring extension(path.substr(dot + 1));
    for (wchar_t& character : extension) {
        character = static_cast<wchar_t>(std::towlower(character));
    }
    return extension;
}

std::wstring name_of(std::wstring_view path) {
    const std::size_t slash = path.find_last_of(L"\\/");
    const std::wstring_view name =
        slash == std::wstring_view::npos ? path : path.substr(slash + 1);
    std::wstring lower(name);
    for (wchar_t& character : lower) {
        character = static_cast<wchar_t>(std::towlower(character));
    }
    return lower;
}

template <std::size_t Size>
bool contains(const std::array<std::wstring_view, Size>& values, std::wstring_view value) {
    return std::find(values.begin(), values.end(), value) != values.end();
}

std::wstring utf16_from_bytes(std::string_view bytes, bool big_endian) {
    std::wstring text;
    text.reserve(bytes.size() / 2);
    for (std::size_t index = 0; index + 1 < bytes.size(); index += 2) {
        const auto low = static_cast<unsigned char>(bytes[index]);
        const auto high = static_cast<unsigned char>(bytes[index + 1]);
        const unsigned int value = big_endian ? (low << 8U) | high : low | (high << 8U);
        text.push_back(static_cast<wchar_t>(value));
    }
    return text;
}

std::wstring utf8_from_bytes(std::string_view bytes) {
    if (bytes.empty()) {
        return {};
    }
    const int length = static_cast<int>(std::min<std::size_t>(bytes.size(), 0x7FFFFFFFU));
    int characters = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), length,
                                         nullptr, 0);
    UINT code_page = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    if (characters <= 0) {
        code_page = CP_ACP;
        flags = 0;
        characters = MultiByteToWideChar(code_page, flags, bytes.data(), length, nullptr, 0);
    }
    if (characters <= 0) {
        return {};
    }
    std::wstring text(static_cast<std::size_t>(characters), L'\0');
    if (MultiByteToWideChar(code_page, flags, bytes.data(), length, text.data(), characters) <= 0) {
        return {};
    }
    return text;
}

bool looks_binary(std::string_view bytes) {
    const std::size_t limit = std::min<std::size_t>(bytes.size(), 4096);
    return bytes.substr(0, limit).find('\0') != std::string_view::npos;
}

std::wstring sanitize_text(std::wstring_view text, std::size_t max_chars) {
    std::wstring clean;
    clean.reserve(std::min(text.size(), max_chars));
    for (std::size_t index = 0; index < text.size() && clean.size() < max_chars; ++index) {
        const wchar_t character = text[index];
        if (character == L'\r') {
            if (index + 1 < text.size() && text[index + 1] == L'\n') {
                continue;
            }
            clean.push_back(L'\n');
            continue;
        }
        if (character == L'\t') {
            for (int space = 0; space < 4 && clean.size() < max_chars; ++space) {
                clean.push_back(L' ');
            }
            continue;
        }
        if (character == L'\n') {
            clean.push_back(L'\n');
            continue;
        }
        if (character < 0x20 || character == 0x7F) {
            continue;
        }
        clean.push_back(character);
    }
    while (!clean.empty() && (clean.back() == L'\n' || clean.back() == L' ')) {
        clean.pop_back();
    }
    return clean;
}

bool read_file_head(const std::wstring& path, std::string& bytes, std::wstring& detail) {
    const HANDLE file =
        CreateFileW(path.c_str(), GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        detail = core::tr(L"The file could not be opened.");
        return false;
    }
    LARGE_INTEGER size{};
    if (GetFileSizeEx(file, &size) == FALSE) {
        CloseHandle(file);
        detail = core::tr(L"The file size could not be read.");
        return false;
    }
    if (size.QuadPart == 0) {
        CloseHandle(file);
        detail = core::tr(L"This file is empty.");
        return false;
    }
    const std::size_t read_size = static_cast<std::size_t>(
        std::min<std::uint64_t>(static_cast<std::uint64_t>(size.QuadPart), kMaxTextRead));
    bytes.resize(read_size);
    DWORD read = 0;
    const BOOL ok = ReadFile(file, bytes.data(), static_cast<DWORD>(read_size), &read, nullptr);
    CloseHandle(file);
    if (ok == FALSE) {
        detail = core::tr(L"The file could not be read.");
        return false;
    }
    bytes.resize(read);
    return true;
}

bool read_archive_stream(const std::wstring& path, std::size_t max_bytes, std::string& bytes,
                         std::wstring& detail, bool& truncated) {
    truncated = false;
    std::vector<std::uint8_t> data;
    if (!platform::read_archive_bytes(path, max_bytes, data) || data.empty()) {
        detail = core::tr(L"The file could not be read.");
        return false;
    }
    bytes.assign(data.begin(), data.end());
    return true;
}

std::uint16_t read_exif_orientation(IWICBitmapFrameDecode* frame) {
    if (frame == nullptr) {
        return 1;
    }
    ComPtr<IWICMetadataQueryReader> reader;
    if (FAILED(frame->GetMetadataQueryReader(&reader)) || reader == nullptr) {
        return 1;
    }
    constexpr std::array<const wchar_t*, 2> kQueries{
        L"/app1/ifd/{ushort=274}",
        L"/ifd/{ushort=274}",
    };
    for (const wchar_t* query : kQueries) {
        PROPVARIANT value;
        PropVariantInit(&value);
        const HRESULT result = reader->GetMetadataByName(query, &value);
        std::uint16_t orientation = 0;
        if (SUCCEEDED(result)) {
            if (value.vt == VT_UI2) {
                orientation = value.uiVal;
            } else if (value.vt == VT_UI4) {
                orientation = static_cast<std::uint16_t>(
                    std::min<ULONG>(value.ulVal, 0xFFFF));
            } else if (value.vt == VT_I2) {
                orientation = static_cast<std::uint16_t>(
                    std::max<int>(value.iVal, 0));
            }
        }
        PropVariantClear(&value);
        if (SUCCEEDED(result)) {
            return orientation >= 1 && orientation <= 8 ? orientation : 1;
        }
    }
    return 1;
}

bool decode_frame(IWICImagingFactory* factory, IWICBitmapDecoder* decoder,
                  PreviewResult& result) {
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) {
        return false;
    }
    UINT width = 0;
    UINT height = 0;
    if (FAILED(frame->GetSize(&width, &height)) || width == 0 || height == 0) {
        return false;
    }
    // Phones store a landscape sensor image plus an orientation tag. Rotating
    // the decoded pixels keeps Quick Look, its size caption and the display
    // consistent with what other viewers show.
    const std::uint16_t orientation = read_exif_orientation(frame.Get());
    result.image_width = width;
    result.image_height = height;
    const float scale = std::min(
        1.0f, static_cast<float>(kMaxImageDimension) /
                  static_cast<float>(std::max(width, height)));
    const UINT target_width = std::max(1U, static_cast<UINT>(std::lround(width * scale)));
    const UINT target_height = std::max(1U, static_cast<UINT>(std::lround(height * scale)));

    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(frame.Get(), target_width, target_height,
                                  WICBitmapInterpolationModeFant))) {
        return false;
    }
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA,
                                     WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom))) {
        return false;
    }
    result.width = target_width;
    result.height = target_height;
    result.stride = target_width * 4;
    result.pixels.resize(static_cast<std::size_t>(result.stride) * target_height);
    if (FAILED(converter->CopyPixels(nullptr, result.stride,
                                     static_cast<UINT>(result.pixels.size()),
                                     result.pixels.data()))) {
        result.pixels.clear();
        return false;
    }
    apply_exif_orientation(result, orientation);
    return true;
}

bool decode_image(const std::wstring& path, PreviewResult& result) {
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(factory.GetAddressOf())))) {
        return false;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnLoad,
                                                  decoder.GetAddressOf()))) {
        return false;
    }
    return decode_frame(factory.Get(), decoder.Get(), result);
}

bool decode_image_stream(IStream* stream, PreviewResult& result) {
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(factory.GetAddressOf())))) {
        return false;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnLoad,
                                                decoder.GetAddressOf()))) {
        return false;
    }
    return decode_frame(factory.Get(), decoder.Get(), result);
}

bool load_shell_image(const std::wstring& path, PreviewResult& result, bool& timed_out) {
    const SIZE size{ 512, 512 };
    HBITMAP bitmap = platform::get_shell_bitmap(path, size, SIIGBF_BIGGERSIZEOK,
                                                kShellImageTimeoutMs, &timed_out);
    if (bitmap == nullptr) {
        return false;
    }

    BITMAP info{};
    if (GetObjectW(bitmap, sizeof(info), &info) == 0 || info.bmWidth <= 0 ||
        info.bmHeight == 0) {
        DeleteObject(bitmap);
        return false;
    }
    const int width = info.bmWidth;
    const int height = std::abs(info.bmHeight);
    BITMAPINFO dib{};
    dib.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    dib.bmiHeader.biWidth = width;
    dib.bmiHeader.biHeight = -height;
    dib.bmiHeader.biPlanes = 1;
    dib.bmiHeader.biBitCount = 32;
    dib.bmiHeader.biCompression = BI_RGB;

    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * height * 4);
    const HDC dc = GetDC(nullptr);
    const int lines = GetDIBits(dc, bitmap, 0, static_cast<UINT>(height), pixels.data(), &dib,
                                DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    DeleteObject(bitmap);
    if (lines == 0) {
        return false;
    }

    bool transparent = false;
    for (std::size_t index = 3; index < pixels.size(); index += 4) {
        if (pixels[index] != 0) {
            transparent = true;
            break;
        }
    }
    if (!transparent) {
        for (std::size_t index = 3; index < pixels.size(); index += 4) {
            pixels[index] = 0xFF;
        }
    }

    result.image_width = static_cast<std::uint32_t>(width);
    result.image_height = static_cast<std::uint32_t>(height);
    result.width = static_cast<std::uint32_t>(width);
    result.height = static_cast<std::uint32_t>(height);
    result.stride = static_cast<std::uint32_t>(width) * 4;
    result.pixels = std::move(pixels);
    return true;
}

std::wstring describe_directory_size(const core::DirectorySize& size) {
    return core::count_message(static_cast<std::size_t>(size.file_count), L"1 file",
                               L"{} files") +
           L"  \u00B7  " +
           core::count_message(static_cast<std::size_t>(size.directory_count),
                               L"1 folder", L"{} folders") +
           L"  \u00B7  " + core::format_file_size(size.bytes);
}

std::wstring describe_archive_size(const core::DirectorySize& size) {
    return core::count_message(static_cast<std::size_t>(size.file_count), L"1 file",
                               L"{} files") +
           L"  \u00B7  " +
           core::count_message(static_cast<std::size_t>(size.directory_count),
                               L"1 folder", L"{} folders") +
           L"  \u00B7  " +
           core::tr(L"{} uncompressed", { core::format_file_size(size.bytes) });
}

PreviewResult build_preview(std::wstring path, bool is_directory, std::uint64_t generation,
                            const std::function<bool()>& is_canceled) {
    PreviewResult result;
    result.generation = generation;
    result.path = path;
    result.kind = preview_kind_for(path, is_directory);

    if (is_directory) {
        // A folder preview summarizes its recursive contents, whether it is a
        // real filesystem folder or a folder inside a ZIP archive.
        const bool in_archive = platform::locate_archive(path).valid();
        const core::DirectorySize size =
            in_archive ? platform::calculate_archive_directory_size(path, is_canceled)
                       : core::calculate_directory_size(path, is_canceled);
        if (size.error_code != ERROR_SUCCESS) {
            result.detail = core::tr(L"This folder could not be read.");
        } else if (!size.canceled) {
            result.detail = describe_directory_size(size);
        }
        return result;
    }

    if (platform::is_zip_archive_path(path)) {
        // Peeking inside an archive costs a real recursive walk, so it runs on
        // the preview worker and obeys the same cancellation as folders.
        result.kind = PreviewKind::Archive;
        const core::DirectorySize size =
            platform::calculate_archive_directory_size(path, is_canceled);
        if (size.error_code != ERROR_SUCCESS) {
            result.detail = core::tr(L"This archive could not be read.");
        } else if (!size.canceled) {
            result.detail = describe_archive_size(size);
        }
        return result;
    }

    const bool in_archive = platform::locate_archive(path).valid();

    if (result.kind == PreviewKind::Text) {
        std::string bytes;
        std::wstring detail;
        bool truncated = false;
        const bool read =
            in_archive ? read_archive_stream(path, kMaxArchiveTextRead, bytes, detail, truncated)
                       : read_file_head(path, bytes, detail);
        if (read && !looks_binary(bytes)) {
            result.text = make_text_snippet(bytes);
        }
        if (!result.text.empty()) {
            result.kind = PreviewKind::Text;
            return result;
        }
        result.detail = std::move(detail);
    }

    if (result.kind == PreviewKind::Image && in_archive) {
        std::string bytes;
        std::wstring detail;
        bool truncated = false;
        if (read_archive_stream(path, kMaxArchiveImageBytes, bytes, detail, truncated) &&
            !truncated) {
            ComPtr<IStream> stream;
            stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(bytes.data()),
                                            static_cast<UINT>(bytes.size())));
            if (stream != nullptr && decode_image_stream(stream.Get(), result)) {
                result.kind = PreviewKind::Image;
                return result;
            }
        }
        result.detail = core::tr(L"This image could not be decoded.");
    } else if (result.kind == PreviewKind::Image) {
        if (decode_image(path, result)) {
            result.kind = PreviewKind::Image;
            return result;
        }
        result.detail = core::tr(L"This image could not be decoded.");
    }

    bool shell_timed_out = false;
    if (load_shell_image(path, result, shell_timed_out)) {
        result.kind = PreviewKind::Thumbnail;
        result.detail.clear();
        return result;
    }
    result.kind = PreviewKind::Unavailable;
    if (shell_timed_out) {
        result.detail = core::tr(L"This preview took too long to load.");
    } else if (result.detail.empty()) {
        result.detail = core::tr(L"No preview available.");
    }
    return result;
}

} // namespace

void apply_exif_orientation(PreviewResult& result, std::uint16_t orientation) {
    if (orientation < 2 || orientation > 8 || result.pixels.empty()) {
        return;
    }
    const UINT width = result.width;
    const UINT height = result.height;
    const bool swaps_axes = orientation >= 5;
    const UINT out_width = swaps_axes ? height : width;
    const UINT out_height = swaps_axes ? width : height;
    const std::size_t out_stride = static_cast<std::size_t>(out_width) * 4;
    std::vector<std::uint8_t> rotated(out_stride * out_height);
    for (UINT y = 0; y < out_height; ++y) {
        for (UINT x = 0; x < out_width; ++x) {
            UINT source_x = 0;
            UINT source_y = 0;
            switch (orientation) {
            case 2:
                source_x = width - 1 - x;
                source_y = y;
                break;
            case 3:
                source_x = width - 1 - x;
                source_y = height - 1 - y;
                break;
            case 4:
                source_x = x;
                source_y = height - 1 - y;
                break;
            case 5:
                source_x = y;
                source_y = x;
                break;
            case 6:
                source_x = y;
                source_y = height - 1 - x;
                break;
            case 7:
                source_x = width - 1 - y;
                source_y = height - 1 - x;
                break;
            case 8:
                source_x = width - 1 - y;
                source_y = x;
                break;
            default:
                source_x = x;
                source_y = y;
                break;
            }
            std::memcpy(rotated.data() + static_cast<std::size_t>(y) * out_stride +
                            static_cast<std::size_t>(x) * 4,
                        result.pixels.data() +
                            static_cast<std::size_t>(source_y) * result.stride +
                            static_cast<std::size_t>(source_x) * 4,
                        4);
        }
    }
    if (swaps_axes) {
        std::swap(result.image_width, result.image_height);
    }
    result.pixels = std::move(rotated);
    result.width = out_width;
    result.height = out_height;
    result.stride = out_width * 4;
}

PreviewKind preview_kind_for(std::wstring_view path, bool is_directory) {
    if (is_directory) {
        return PreviewKind::None;
    }
    if (contains(kImageExtensions, extension_of(path))) {
        return PreviewKind::Image;
    }
    return core::LooksLikeTextFileName(name_of(path)) ? PreviewKind::Text
                                                      : PreviewKind::None;
}

std::wstring make_text_snippet(std::string_view bytes, std::size_t max_chars) {
    if (bytes.empty()) {
        return {};
    }
    std::wstring decoded;
    bool utf16 = false;
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB &&
        static_cast<unsigned char>(bytes[2]) == 0xBF) {
        decoded = utf8_from_bytes(bytes.substr(3));
    } else if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF &&
               static_cast<unsigned char>(bytes[1]) == 0xFE) {
        decoded = utf16_from_bytes(bytes.substr(2), false);
        utf16 = true;
    } else if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFE &&
               static_cast<unsigned char>(bytes[1]) == 0xFF) {
        decoded = utf16_from_bytes(bytes.substr(2), true);
        utf16 = true;
    } else if (looks_binary(bytes)) {
        return {};
    } else {
        decoded = utf8_from_bytes(bytes);
    }
    if (decoded.empty()) {
        return {};
    }
    if (!utf16 && decoded.size() > max_chars * 4) {
        decoded.resize(max_chars * 4);
    }
    return sanitize_text(decoded, max_chars);
}

PreviewLoader::PreviewLoader(HWND notify_window, UINT notify_message)
    : notify_window_(notify_window), notify_message_(notify_message) {
    worker_ = std::thread(&PreviewLoader::Run, this);
}

PreviewLoader::~PreviewLoader() {
    Stop();
}

void PreviewLoader::Request(std::wstring path, bool is_directory, std::uint64_t generation) {
    latest_generation_.store(generation, std::memory_order_relaxed);
    {
        std::lock_guard lock(request_mutex_);
        pending_ = Job{ std::move(path), is_directory, generation };
    }
    {
        std::lock_guard lock(result_mutex_);
        if (result_ && result_->generation != generation) {
            result_.reset();
        }
    }
    request_cv_.notify_one();
}

void PreviewLoader::Cancel() {
    latest_generation_.store(0, std::memory_order_relaxed);
    {
        std::lock_guard lock(request_mutex_);
        pending_.reset();
    }
    std::lock_guard lock(result_mutex_);
    result_.reset();
}

bool PreviewLoader::TryTake(std::uint64_t generation, PreviewResult& result) {
    std::lock_guard lock(result_mutex_);
    if (!result_ || result_->generation != generation) {
        if (result_ && result_->generation < generation) {
            result_.reset();
        }
        return false;
    }
    result = std::move(*result_);
    result_.reset();
    return true;
}

void PreviewLoader::Stop() {
    latest_generation_.store(0, std::memory_order_relaxed);
    {
        std::lock_guard lock(request_mutex_);
        stop_requested_ = true;
        pending_.reset();
    }
    request_cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

void PreviewLoader::Run() {
    const HRESULT com =
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    for (;;) {
        Job job;
        {
            std::unique_lock lock(request_mutex_);
            request_cv_.wait(lock, [this] { return stop_requested_ || pending_.has_value(); });
            if (stop_requested_) {
                break;
            }
            job = std::move(*pending_);
            pending_.reset();
        }

        PreviewResult result = build_preview(
            std::move(job.path), job.is_directory, job.generation,
            [this, generation = job.generation] {
                return latest_generation_.load(std::memory_order_relaxed) != generation;
            });
        const std::uint64_t generation = result.generation;
        {
            std::lock_guard lock(result_mutex_);
            result_ = std::move(result);
        }
        if (notify_window_ != nullptr && notify_message_ != 0) {
            PostMessageW(notify_window_, notify_message_, static_cast<WPARAM>(generation), 0);
        }
    }
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
}

} // namespace uf::services
