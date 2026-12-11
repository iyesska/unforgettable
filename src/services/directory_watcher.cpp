#include "services/directory_watcher.h"

#include <vector>

namespace uf::services {
namespace {

constexpr DWORD kNotifyFilter = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE;

HANDLE open_directory(const std::wstring& path) {
    if (path.empty()) {
        return INVALID_HANDLE_VALUE;
    }
    return CreateFileW(path.c_str(), FILE_LIST_DIRECTORY,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                       OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
}

} // namespace

DirectoryWatcher::DirectoryWatcher(HWND notify_window, UINT notify_message)
    : notify_window_(notify_window), notify_message_(notify_message) {
    wake_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    worker_ = std::thread([this] { Run(); });
}

DirectoryWatcher::~DirectoryWatcher() {
    Stop();
    if (wake_event_ != nullptr) {
        CloseHandle(wake_event_);
        wake_event_ = nullptr;
    }
}

void DirectoryWatcher::Watch(std::wstring path, bool recursive) {
    {
        std::lock_guard lock(mutex_);
        if (path == requested_path_ && recursive == requested_recursive_) {
            return;
        }
        requested_path_ = std::move(path);
        requested_recursive_ = recursive;
    }
    if (wake_event_ != nullptr) {
        SetEvent(wake_event_);
    }
}

void DirectoryWatcher::Stop() {
    {
        std::lock_guard lock(mutex_);
        stop_requested_ = true;
    }
    if (wake_event_ != nullptr) {
        SetEvent(wake_event_);
    }
    if (worker_.joinable()) {
        worker_.join();
    }
}

void DirectoryWatcher::Run() {
    const HANDLE io_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (io_event == nullptr) {
        return;
    }

    std::vector<BYTE> buffer(64 * 1024);
    OVERLAPPED overlapped{};
    overlapped.hEvent = io_event;

    std::wstring current_path;
    bool current_recursive = false;
    HANDLE directory = INVALID_HANDLE_VALUE;
    bool armed = false;

    for (;;) {
        std::wstring requested;
        bool recursive = false;
        bool stop = false;
        {
            std::lock_guard lock(mutex_);
            stop = stop_requested_;
            requested = requested_path_;
            recursive = requested_recursive_;
        }
        if (stop) {
            break;
        }

        if (requested != current_path || recursive != current_recursive ||
            directory == INVALID_HANDLE_VALUE) {
            if (armed) {
                CancelIoEx(directory, &overlapped);
                DWORD ignored = 0;
                GetOverlappedResult(directory, &overlapped, &ignored, TRUE);
                armed = false;
                ResetEvent(io_event);
            }
            if (directory != INVALID_HANDLE_VALUE) {
                CloseHandle(directory);
                directory = INVALID_HANDLE_VALUE;
            }
            current_path = requested;
            current_recursive = recursive;
            if (current_path.empty()) {
                WaitForSingleObject(wake_event_, INFINITE);
                continue;
            }
            directory = open_directory(current_path);
            if (directory != INVALID_HANDLE_VALUE) {
                armed = ReadDirectoryChangesW(directory, buffer.data(),
                                              static_cast<DWORD>(buffer.size()),
                                              current_recursive ? TRUE : FALSE,
                                              kNotifyFilter, nullptr, &overlapped, nullptr) != FALSE;
            }
            if (!armed) {
                if (directory != INVALID_HANDLE_VALUE) {
                    CloseHandle(directory);
                    directory = INVALID_HANDLE_VALUE;
                }
                WaitForSingleObject(wake_event_, 500);
            }
            continue;
        }

        if (!armed) {
            // A transient error (or a failed open) landed us here. Wait for a
            // new path request instead of spinning on the same invalid handle.
            WaitForSingleObject(wake_event_, 500);
            if (directory != INVALID_HANDLE_VALUE) {
                CloseHandle(directory);
                directory = INVALID_HANDLE_VALUE;
            }
            current_path.clear();
            continue;
        }

        HANDLE handles[2] = { wake_event_, io_event };
        const DWORD wait = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        if (wait == WAIT_OBJECT_0) {
            continue;
        }
        if (wait != WAIT_OBJECT_0 + 1) {
            break;
        }

        DWORD bytes = 0;
        const BOOL completed = GetOverlappedResult(directory, &overlapped, &bytes, FALSE);
        armed = false;
        ResetEvent(io_event);
        if (!completed) {
            continue;
        }

        if (notify_window_ != nullptr && IsWindow(notify_window_) != FALSE) {
            PostMessageW(notify_window_, notify_message_, 0, 0);
        }

        armed = ReadDirectoryChangesW(directory, buffer.data(), static_cast<DWORD>(buffer.size()),
                                      current_recursive ? TRUE : FALSE, kNotifyFilter, nullptr,
                                      &overlapped, nullptr) != FALSE;
        if (!armed) {
            // Retry after a pause; the directory may be temporarily locked.
            WaitForSingleObject(wake_event_, 500);
        }
    }

    if (armed && directory != INVALID_HANDLE_VALUE) {
        CancelIoEx(directory, &overlapped);
        DWORD ignored = 0;
        GetOverlappedResult(directory, &overlapped, &ignored, TRUE);
    }
    if (directory != INVALID_HANDLE_VALUE) {
        CloseHandle(directory);
    }
    CloseHandle(io_event);
}

} // namespace uf::services
