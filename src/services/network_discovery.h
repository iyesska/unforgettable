#pragma once

#include "platform/windows/network.h"

#include <windows.h>

#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace uf::services {

/// Runs one network neighbourhood scan on a background thread so a slow or
/// disconnected provider never delays window startup. Windows network
/// enumeration can block for tens of seconds on a quiet workgroup, so the
/// worker is detached at shutdown instead of being joined; it only touches
/// shared state and a window handle captured by value.
class NetworkDiscovery {
public:
    NetworkDiscovery(HWND notify_window, UINT notify_message);
    ~NetworkDiscovery();

    NetworkDiscovery(const NetworkDiscovery&) = delete;
    NetworkDiscovery& operator=(const NetworkDiscovery&) = delete;

    /// Moves the servers out once the scan has finished.
    bool TryTake(std::vector<platform::NetworkServer>& servers);
    void Stop();

private:
    struct State {
        std::mutex mutex;
        std::vector<platform::NetworkServer> servers;
        bool finished = false;
        bool stop_requested = false;
    };

    static void Run(std::shared_ptr<State> state, HWND notify_window, UINT notify_message);

    std::shared_ptr<State> state_;
    std::thread worker_;
};

} // namespace uf::services
