#pragma once

#include "core/filesystem/thumbnail.h"

#include <windows.h>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace uf::services {

/// Loads a bounded stream of shell thumbnails on one background STA thread.
/// The UI thread only queues paths and drains ready images.
class ThumbnailLoader {
public:
    ThumbnailLoader(HWND notify_window, UINT notify_message);
    ~ThumbnailLoader();

    ThumbnailLoader(const ThumbnailLoader&) = delete;
    ThumbnailLoader& operator=(const ThumbnailLoader&) = delete;

    /// Queues a thumbnail at `size` pixels. Duplicate pending paths are ignored.
    void Request(std::wstring path, std::uint32_t size = 64);
    /// Drops queued requests. A decode already running still finishes, but no
    /// further old-folder work starts.
    void CancelPending();
    /// Returns and removes one ready image.
    bool TryTake(core::ThumbnailImage& image);

    void Stop();

private:
    struct Job {
        std::wstring path;
        std::uint32_t size = 64;
    };

    void Run();

    HWND notify_window_ = nullptr;
    UINT notify_message_ = 0;
    std::thread worker_;
    std::mutex request_mutex_;
    std::condition_variable request_cv_;
    std::deque<Job> pending_;
    std::unordered_set<std::wstring> queued_paths_;
    bool stop_requested_ = false;

    std::mutex result_mutex_;
    std::vector<core::ThumbnailImage> results_;
};

} // namespace uf::services
