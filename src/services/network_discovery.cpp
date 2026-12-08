#include "services/network_discovery.h"

#include <utility>

namespace uf::services {

NetworkDiscovery::NetworkDiscovery(HWND notify_window, UINT notify_message)
    : state_(std::make_shared<State>()) {
    worker_ = std::thread(&NetworkDiscovery::Run, state_, notify_window, notify_message);
}

NetworkDiscovery::~NetworkDiscovery() {
    Stop();
}

bool NetworkDiscovery::TryTake(std::vector<platform::NetworkServer>& servers) {
    std::lock_guard lock(state_->mutex);
    if (!state_->finished) {
        return false;
    }
    servers = std::move(state_->servers);
    state_->servers.clear();
    state_->finished = false;
    return true;
}

void NetworkDiscovery::Stop() {
    {
        std::lock_guard lock(state_->mutex);
        state_->stop_requested = true;
    }
    if (worker_.joinable()) {
        worker_.detach();
    }
}

void NetworkDiscovery::Run(std::shared_ptr<State> state, HWND notify_window,
                           UINT notify_message) {
    std::vector<platform::NetworkServer> servers = platform::discover_network_servers();
    bool notify = false;
    {
        std::lock_guard lock(state->mutex);
        if (!state->stop_requested) {
            state->servers = std::move(servers);
            state->finished = true;
            notify = true;
        }
    }
    if (notify && notify_window != nullptr && notify_message != 0) {
        PostMessageW(notify_window, notify_message, 0, 0);
    }
}

} // namespace uf::services
