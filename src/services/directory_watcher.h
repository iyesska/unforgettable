#pragma once

#include <windows.h>

#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace uf::services {

/// Watches one directory at a time with ReadDirectoryChangesW and notifies the
/// window when something changes. Path switches cancel the pending overlapped
/// read, so the worker never blocks the UI thread.
class DirectoryWatcher {
public:
    DirectoryWatcher(HWND notify_window, UINT notify_message);
    ~DirectoryWatcher();

    DirectoryWatcher(const DirectoryWatcher&) = delete;
    DirectoryWatcher& operator=(const DirectoryWatcher&) = delete;

    /// Switches the watched directory. Passing the active path and mode again
    /// is a no-op. A recursive watch reports changes anywhere below the folder,
    /// which keeps a recursive search's results current.
    void Watch(std::wstring path, bool recursive = false);
    void Stop();

private:
    void Run();

    HWND notify_window_ = nullptr;
    UINT notify_message_ = 0;
    std::thread worker_;
    std::mutex mutex_;
    std::wstring requested_path_;
    bool requested_recursive_ = false;
    bool stop_requested_ = false;
    HANDLE wake_event_ = nullptr;
};

} // namespace uf::services
