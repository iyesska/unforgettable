#include "services/thumbnail_loader.h"

#include "platform/windows/archive.h"
#include "platform/windows/shell_image.h"

#include <shlwapi.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

namespace uf::services {
namespace {

using Microsoft::WRL::ComPtr;

constexpr std::size_t kMaxArchiveThumbnailBytes = 64 * 1024 * 1024;
constexpr DWORD kShellImageTimeoutMs = 4000;

core::ThumbnailImage decode_archive_image(const std::wstring& path, std::uint32_t size) {
    core::ThumbnailImage image;
    image.path = path;

    std::vector<std::uint8_t> bytes;
    if (!platform::read_archive_bytes(path, kMaxArchiveThumbnailBytes, bytes)) {
        return {};
    }

    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(bytes.data(), static_cast<UINT>(bytes.size())));
    if (stream == nullptr) {
        return {};
    }

    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(factory.GetAddressOf())))) {
        return {};
    }
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr,
                                                WICDecodeMetadataCacheOnLoad,
                                                decoder.GetAddressOf()))) {
        return {};
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) {
        return {};
    }

    UINT source_width = 0;
    UINT source_height = 0;
    if (FAILED(frame->GetSize(&source_width, &source_height)) || source_width == 0 ||
        source_height == 0) {
        return {};
    }
    const float scale =
        std::min(1.0f, static_cast<float>(size) /
                           static_cast<float>(std::max(source_width, source_height)));
    const UINT target_width =
        std::max(1U, static_cast<UINT>(std::lround(source_width * scale)));
    const UINT target_height =
        std::max(1U, static_cast<UINT>(std::lround(source_height * scale)));

    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(frame.Get(), target_width, target_height,
                                  WICBitmapInterpolationModeFant))) {
        return {};
    }
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA,
                                     WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom))) {
        return {};
    }

    image.width = target_width;
    image.height = target_height;
    image.stride = target_width * 4;
    image.has_alpha = true;
    image.pixels.resize(static_cast<std::size_t>(image.stride) * target_height);
    if (FAILED(converter->CopyPixels(nullptr, image.stride,
                                     static_cast<UINT>(image.pixels.size()),
                                     image.pixels.data()))) {
        return {};
    }
    return image;
}

core::ThumbnailImage build_thumbnail(const std::wstring& path, std::uint32_t size) {
    if (platform::locate_archive(path).valid()) {
        return decode_archive_image(path, size);
    }

    core::ThumbnailImage image;
    image.path = path;

    const SIZE requested{ static_cast<LONG>(size), static_cast<LONG>(size) };
    HBITMAP bitmap = platform::get_shell_bitmap(
        path, requested, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK, kShellImageTimeoutMs);
    if (bitmap == nullptr) {
        return {};
    }

    BITMAP description{};
    if (GetObjectW(bitmap, sizeof(description), &description) == 0 || description.bmWidth <= 0 ||
        description.bmHeight <= 0 || description.bmWidth > 1024 || description.bmHeight > 1024) {
        DeleteObject(bitmap);
        return {};
    }

    const std::uint32_t width = static_cast<std::uint32_t>(description.bmWidth);
    const std::uint32_t height = static_cast<std::uint32_t>(description.bmHeight);
    const std::uint32_t stride = width * 4;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(stride) * height);

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = description.bmWidth;
    info.bmiHeader.biHeight = -description.bmHeight;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    HDC device = CreateCompatibleDC(nullptr);
    if (device == nullptr) {
        DeleteObject(bitmap);
        return {};
    }
    const int lines = GetDIBits(device, bitmap, 0, height, pixels.data(), &info, DIB_RGB_COLORS);
    DeleteDC(device);
    DeleteObject(bitmap);
    if (lines != static_cast<int>(height)) {
        return {};
    }

    bool has_alpha = false;
    for (std::size_t index = 3; index < pixels.size(); index += 4) {
        if (pixels[index] != 0) {
            has_alpha = true;
            break;
        }
    }
    if (!has_alpha) {
        for (std::size_t index = 3; index < pixels.size(); index += 4) {
            pixels[index] = 255;
        }
    } else {
        // While a thumbnail is queued, the shell returns a thin white spinner
        // on a transparent background. Files Windows cannot render keep that
        // spinner forever: it is invisible on a light theme and meaningless on
        // a dark one. Reject it so the row draws its real file icon instead.
        const std::size_t pixel_count = pixels.size() / 4;
        std::size_t visible = 0;
        std::size_t near_white = 0;
        for (std::size_t index = 0; index < pixels.size(); index += 4) {
            if (pixels[index + 3] < 16) {
                continue;
            }
            ++visible;
            if (pixels[index] >= 225 && pixels[index + 1] >= 225 && pixels[index + 2] >= 225) {
                ++near_white;
            }
        }
        if (visible * 2 < pixel_count && near_white * 10 >= visible * 9) {
            return {};
        }
    }

    image.width = width;
    image.height = height;
    image.stride = stride;
    image.has_alpha = has_alpha;
    image.pixels = std::move(pixels);
    return image;
}

} // namespace

ThumbnailLoader::ThumbnailLoader(HWND notify_window, UINT notify_message)
    : notify_window_(notify_window), notify_message_(notify_message) {
    worker_ = std::thread(&ThumbnailLoader::Run, this);
}

ThumbnailLoader::~ThumbnailLoader() {
    Stop();
}

void ThumbnailLoader::Request(std::wstring path, std::uint32_t size) {
    if (path.empty() || size == 0) {
        return;
    }
    {
        std::lock_guard lock(request_mutex_);
        if (stop_requested_) {
            return;
        }
        if (!queued_paths_.insert(path).second) {
            return;
        }
        pending_.push_back(Job{ std::move(path), size });
    }
    request_cv_.notify_one();
}

void ThumbnailLoader::CancelPending() {
    std::lock_guard lock(request_mutex_);
    pending_.clear();
    queued_paths_.clear();
}

bool ThumbnailLoader::TryTake(core::ThumbnailImage& image) {
    std::lock_guard lock(result_mutex_);
    if (results_.empty()) {
        return false;
    }
    image = std::move(results_.front());
    results_.erase(results_.begin());
    return true;
}

void ThumbnailLoader::Stop() {
    {
        std::lock_guard lock(request_mutex_);
        stop_requested_ = true;
        pending_.clear();
        queued_paths_.clear();
    }
    request_cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

void ThumbnailLoader::Run() {
    const HRESULT com =
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    for (;;) {
        Job job;
        {
            std::unique_lock lock(request_mutex_);
            request_cv_.wait(lock, [this] { return stop_requested_ || !pending_.empty(); });
            if (stop_requested_) {
                break;
            }
            job = std::move(pending_.front());
            pending_.pop_front();
            queued_paths_.erase(job.path);
        }

        core::ThumbnailImage image = build_thumbnail(job.path, job.size);
        if (image.pixels.empty()) {
            continue;
        }
        {
            std::lock_guard lock(result_mutex_);
            if (results_.size() >= 64) {
                results_.erase(results_.begin());
            }
            results_.push_back(std::move(image));
        }
        if (notify_window_ != nullptr && notify_message_ != 0) {
            PostMessageW(notify_window_, notify_message_, 0, 0);
        }
    }
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
}

} // namespace uf::services
