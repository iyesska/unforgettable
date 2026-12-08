#pragma once

#include "core/filesystem/directory_enumerator.h"
#include "core/filesystem/directory_listing.h"

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace uf::services {

/// Owns the single background worker that enumerates folders and sorts listings.
/// The UI thread never performs filesystem I/O. Results are delivered through a
/// coalescing mailbox and a private window message.
class DirectoryLoader {
public:
    struct Outcome {
        enum class Kind {
            Load,
            Sort,
            Search,
        };

        Kind kind = Kind::Load;
        std::uint64_t token = 0;
        std::shared_ptr<const core::DirectoryListing> listing;
        std::wstring error;
        std::uint64_t elapsed_microseconds = 0;
        std::uint64_t free_bytes = 0;
        std::uint64_t total_bytes = 0;
        bool has_free_space = false;
        bool truncated = false;
    };

    DirectoryLoader(HWND notify_window, UINT notify_message);
    ~DirectoryLoader();

    DirectoryLoader(const DirectoryLoader&) = delete;
    DirectoryLoader& operator=(const DirectoryLoader&) = delete;

    std::uint64_t Load(std::wstring path, core::EnumerationOptions options, core::SortSpec sort);
    std::uint64_t Sort(std::shared_ptr<const core::DirectoryListing> listing, core::SortSpec sort);
    std::uint64_t Search(std::wstring root, std::wstring query, core::EnumerationOptions options,
                         core::SortSpec sort, bool search_contents = false);

    /// Returns and clears the latest result. Only one outcome is retained.
    bool TryTake(Outcome& outcome);

    void Stop();

private:
    struct Task {
        enum class Kind {
            Load,
            Sort,
            Search,
        };
        Kind kind = Kind::Load;
        std::uint64_t token = 0;
        std::wstring path;
        std::wstring query;
        core::EnumerationOptions options;
        core::SortSpec sort;
        bool search_contents = false;
        std::shared_ptr<const core::DirectoryListing> listing;
    };

    void Run();
    void Publish(Outcome outcome);

    HWND notify_window_ = nullptr;
    UINT notify_message_ = 0;
    std::thread worker_;
    std::mutex task_mutex_;
    std::condition_variable task_cv_;
    std::optional<Task> pending_;
    bool stop_requested_ = false;
    std::atomic<std::uint64_t> generation_{ 0 };

    std::mutex result_mutex_;
    std::optional<Outcome> result_;
    bool result_ready_ = false;
};

} // namespace uf::services
