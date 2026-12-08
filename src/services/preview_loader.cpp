#include "services/preview_loader.h"
#include "core/text/localization.h"

#include "platform/windows/archive.h"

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
#include <cwctype>
#include <string>
#include <utility>

namespace uf::services {
namespace {

using Microsoft::WRL::ComPtr;

constexpr std::uint32_t kMaxImageDimension = 1280;
constexpr std::size_t kMaxTextRead = 64 * 1024;
constexpr std::size_t kMaxArchiveImageBytes = 128 * 1024 * 1024;

constexpr std::array<std::wstring_view, 16> kImageExtensions{
    L"png", L"jpg", L"jpeg", L"jpe", L"jfif", L"bmp", L"gif", L"tif",
    L"tiff", L"ico", L"webp", L"heic", L"heif", L"avif", L"dib", L"wdp",
};

constexpr std::array<std::wstring_view, 40> kTextExtensions{
    L"txt",  L"md",   L"markdown", L"log",  L"json", L"jsonc", L"ini",  L"cfg",
    L"conf", L"csv",  L"tsv",      L"xml",  L"yaml", L"yml",   L"toml", L"cpp",
    L"cxx",  L"cc",   L"h",        L"hpp",  L"hxx",  L"c",     L"cs",   L"java",
    L"kt",   L"kts",  L"swift",    L"go",   L"rs",   L"py",    L"rb",   L"php",
    L"js",   L"mjs",  L"ts",       L"tsx",  L"jsx",  L"css",   L"scss", L"html",
};

constexpr std::array<std::wstring_view, 12> kPlainTextNames{
    L"license", L"licence", L"readme", L"changelog", L"makefile", L"dockerfile",
    L"authors", L"notice",  L"copying", L"todo",      L"version",  L"gitignore",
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

bool read_shell_item_stream(const std::wstring& path, std::size_t max_bytes, std::string& bytes,
                            std::wstring& detail, bool& truncated) {
    truncated = false;
    ComPtr<IShellItem> item;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr,
                                           IID_PPV_ARGS(item.GetAddressOf())))) {
        detail = core::tr(L"The file could not be opened.");
        return false;
    }
    ComPtr<IStream> stream;
    if (FAILED(item->BindToHandler(nullptr, BHID_Stream,
                                   IID_PPV_ARGS(stream.GetAddressOf())))) {
        detail = core::tr(L"The file could not be read.");
        return false;
    }
    ULARGE_INTEGER size{};
    STATSTG stat{};
    if (SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME))) {
        size = stat.cbSize;
    }
    if (size.QuadPart == 0) {
        detail = core::tr(L"This file is empty.");
        return false;
    }
    const std::uint64_t available =
        size.QuadPart == 0 ? static_cast<std::uint64_t>(max_bytes) : size.QuadPart;
    const std::size_t read_size =
        static_cast<std::size_t>(std::min<std::uint64_t>(available, max_bytes));
    bytes.resize(read_size);
    std::size_t total = 0;
    while (total < read_size) {
        ULONG chunk = 0;
        const HRESULT hr = stream->Read(bytes.data() + total,
                                        static_cast<ULONG>(read_size - total), &chunk);
        if (FAILED(hr) || chunk == 0) {
            break;
        }
        total += chunk;
    }
    bytes.resize(total);
    truncated = size.QuadPart > max_bytes;
    if (total == 0) {
        detail = core::tr(L"The file could not be read.");
        return false;
    }
    return true;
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

bool load_shell_image(const std::wstring& path, PreviewResult& result) {
    ComPtr<IShellItemImageFactory> factory;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&factory)))) {
        return false;
    }
    HBITMAP bitmap = nullptr;
    const SIZE size{ 512, 512 };
    if (FAILED(factory->GetImage(size, SIIGBF_BIGGERSIZEOK, &bitmap)) || bitmap == nullptr) {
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

PreviewResult build_preview(std::wstring path, bool is_directory, std::uint64_t generation) {
    PreviewResult result;
    result.generation = generation;
    result.path = path;
    result.kind = preview_kind_for(path, is_directory);

    if (is_directory) {
        return result;
    }

    const bool in_archive = platform::locate_archive(path).valid();

    if (result.kind == PreviewKind::Text) {
        std::string bytes;
        std::wstring detail;
        bool truncated = false;
        const bool read =
            in_archive ? read_shell_item_stream(path, kMaxTextRead, bytes, detail, truncated)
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
        if (read_shell_item_stream(path, kMaxArchiveImageBytes, bytes, detail, truncated) &&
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

    if (load_shell_image(path, result)) {
        result.kind = PreviewKind::Thumbnail;
        result.detail.clear();
        return result;
    }
    result.kind = PreviewKind::Unavailable;
    if (result.detail.empty()) {
        result.detail = core::tr(L"No preview available.");
    }
    return result;
}

} // namespace

PreviewKind preview_kind_for(std::wstring_view path, bool is_directory) {
    if (is_directory) {
        return PreviewKind::None;
    }
    const std::wstring extension = extension_of(path);
    if (extension.empty()) {
        return contains(kPlainTextNames, name_of(path)) ? PreviewKind::Text
                                                        : PreviewKind::None;
    }
    if (contains(kImageExtensions, extension)) {
        return PreviewKind::Image;
    }
    if (contains(kTextExtensions, extension) || contains(kPlainTextNames, extension)) {
        return PreviewKind::Text;
    }
    return PreviewKind::None;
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

        PreviewResult result = build_preview(std::move(job.path), job.is_directory,
                                             job.generation);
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
