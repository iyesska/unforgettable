#include "services/thumbnail_loader.h"

#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstring>
#include <utility>

namespace uf::services {
namespace {

using Microsoft::WRL::ComPtr;

core::ThumbnailImage build_thumbnail(const std::wstring& path, std::uint32_t size) {
    core::ThumbnailImage image;
    image.path = path;

    ComPtr<IShellItemImageFactory> factory;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr,
                                           IID_PPV_ARGS(factory.GetAddressOf())))) {
        return {};
    }

    HBITMAP bitmap = nullptr;
    const SIZE requested{ static_cast<LONG>(size), static_cast<LONG>(size) };
    if (FAILED(factory->GetImage(requested, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK,
                                 &bitmap)) ||
        bitmap == nullptr) {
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
