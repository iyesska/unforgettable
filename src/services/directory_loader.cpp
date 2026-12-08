#include "services/directory_loader.h"
#include "core/filesystem/directory_enumerator.h"
#include "core/filesystem/search.h"
#include "platform/windows/archive.h"
#include "platform/windows/drives.h"

#include <algorithm>
#include <chrono>
#include <objbase.h>
#include <utility>

namespace uf::services {
namespace {

struct ComScope {
    HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    ~ComScope() {
        if (SUCCEEDED(result)) {
            CoUninitialize();
        }
    }
};

std::uint64_t elapsed_microseconds(std::chrono::steady_clock::time_point start) {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start)
            .count());
}

} // namespace

DirectoryLoader::DirectoryLoader(HWND notify_window, UINT notify_message)
    : notify_window_(notify_window), notify_message_(notify_message) {
    worker_ = std::thread([this] { Run(); });
}

DirectoryLoader::~DirectoryLoader() {
    Stop();
    if (worker_.joinable()) {
        worker_.join();
    }
}

std::uint64_t DirectoryLoader::Load(std::wstring path, core::EnumerationOptions options,
                                    core::SortSpec sort) {
    const std::uint64_t token = generation_.fetch_add(1, std::memory_order_relaxed) + 1;
    {
        std::lock_guard lock(task_mutex_);
        Task task;
        task.kind = Task::Kind::Load;
        task.token = token;
        task.path = std::move(path);
        task.options = options;
        task.sort = sort;
        pending_ = std::move(task);
    }
    task_cv_.notify_one();
    return token;
}

std::uint64_t DirectoryLoader::Sort(std::shared_ptr<const core::DirectoryListing> listing,
                                    core::SortSpec sort) {
    const std::uint64_t token = generation_.fetch_add(1, std::memory_order_relaxed) + 1;
    {
        std::lock_guard lock(task_mutex_);
        Task task;
        task.kind = Task::Kind::Sort;
        task.token = token;
        task.listing = std::move(listing);
        task.sort = sort;
        pending_ = std::move(task);
    }
    task_cv_.notify_one();
    return token;
}

std::uint64_t DirectoryLoader::Search(std::wstring root, std::wstring query,
                                      core::EnumerationOptions options, core::SortSpec sort,
                                      bool search_contents) {
    const std::uint64_t token = generation_.fetch_add(1, std::memory_order_relaxed) + 1;
    {
        std::lock_guard lock(task_mutex_);
        Task task;
        task.kind = Task::Kind::Search;
        task.token = token;
        task.path = std::move(root);
        task.query = std::move(query);
        task.options = options;
        task.sort = sort;
        task.search_contents = search_contents;
        pending_ = std::move(task);
    }
    task_cv_.notify_one();
    return token;
}

bool DirectoryLoader::TryTake(Outcome& outcome) {
    std::lock_guard lock(result_mutex_);
    if (!result_ready_ || !result_) {
        return false;
    }
    outcome = std::move(*result_);
    result_.reset();
    result_ready_ = false;
    return true;
}

void DirectoryLoader::Stop() {
    generation_.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard lock(task_mutex_);
        stop_requested_ = true;
        pending_.reset();
    }
    task_cv_.notify_all();
}

void DirectoryLoader::Publish(Outcome outcome) {
    {
        std::lock_guard lock(result_mutex_);
        result_ = std::move(outcome);
        result_ready_ = true;
    }
    if (notify_window_ != nullptr && IsWindow(notify_window_) != FALSE) {
        PostMessageW(notify_window_, notify_message_, 0, 0);
    }
}

void DirectoryLoader::Run() {
    ComScope com;
    for (;;) {
        Task task;
        {
            std::unique_lock lock(task_mutex_);
            task_cv_.wait(lock, [this] { return stop_requested_ || pending_.has_value(); });
            if (stop_requested_) {
                return;
            }
            task = std::move(*pending_);
            pending_.reset();
        }

        const auto start = std::chrono::steady_clock::now();
        Outcome outcome;

        if (task.kind == Task::Kind::Load) {
            const std::uint64_t token = task.token;
            auto is_canceled = [this, token]() {
                return generation_.load(std::memory_order_relaxed) != token;
            };
            const platform::ArchiveLocation archive = platform::locate_archive(task.path);
            core::EnumerationResult enumerated;
            if (archive.valid()) {
                std::wstring error;
                if (!platform::enumerate_archive(task.path, enumerated.entries, error,
                                                 is_canceled)) {
                    enumerated.error_message = std::move(error);
                }
                if (!task.options.include_hidden) {
                    std::erase_if(enumerated.entries,
                                  [](const core::FileEntry& entry) { return entry.is_hidden(); });
                }
                if (!task.options.include_system) {
                    std::erase_if(enumerated.entries,
                                  [](const core::FileEntry& entry) { return entry.is_system(); });
                }
                enumerated.elapsed_microseconds = elapsed_microseconds(start);
            } else {
                enumerated =
                    core::DirectoryEnumerator::Enumerate(task.path, task.options, is_canceled);
            }

            if (generation_.load(std::memory_order_relaxed) != token) {
                continue;
            }

            outcome.kind = Outcome::Kind::Load;
            outcome.token = token;
            outcome.error = enumerated.error_message;
            outcome.elapsed_microseconds = enumerated.elapsed_microseconds;
            outcome.has_free_space =
                !archive.valid() &&
                platform::free_space_for_path(task.path, outcome.free_bytes, outcome.total_bytes);
            outcome.listing = core::make_listing(task.path, std::move(enumerated.entries), task.sort,
                                                enumerated.error_message);
        } else if (task.kind == Task::Kind::Search) {
            const std::uint64_t token = task.token;
            auto is_canceled = [this, token]() {
                return generation_.load(std::memory_order_relaxed) != token;
            };
            core::SearchOptions search_options;
            search_options.include_hidden = task.options.include_hidden;
            search_options.include_system = task.options.include_system;
            search_options.search_contents = task.search_contents;
            core::SearchResult found =
                platform::locate_archive(task.path).valid()
                    ? platform::SearchArchiveTree(task.path, task.query, search_options,
                                                  is_canceled)
                    : core::SearchDirectoryTree(task.path, task.query, search_options,
                                                is_canceled);
            if (generation_.load(std::memory_order_relaxed) != token) {
                continue;
            }
            outcome.kind = Outcome::Kind::Search;
            outcome.token = token;
            outcome.error = found.error_message;
            outcome.truncated = found.truncated;
            outcome.elapsed_microseconds = found.elapsed_microseconds;
            outcome.listing = core::make_listing(task.path, std::move(found.entries), task.sort,
                                                found.error_message);
        } else {
            if (!task.listing) {
                continue;
            }
            if (generation_.load(std::memory_order_relaxed) != task.token) {
                continue;
            }
            auto sorted = core::resort_listing(*task.listing, task.sort);
            if (generation_.load(std::memory_order_relaxed) != task.token) {
                continue;
            }
            outcome.kind = Outcome::Kind::Sort;
            outcome.token = task.token;
            outcome.listing = std::move(sorted);
            outcome.elapsed_microseconds = elapsed_microseconds(start);
        }

        Publish(std::move(outcome));
    }
}

} // namespace uf::services
