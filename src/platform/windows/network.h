#pragma once

#include <windows.h>

#include <string>
#include <string_view>
#include <vector>

namespace uf::platform {

struct NetworkServer {
    std::wstring remote_name;
    std::wstring display_name;
};

struct NetworkShare {
    std::wstring name;
};

/// True for a UNC server root such as `\\SERVER`, with no share component.
[[nodiscard]] bool is_network_server_path(std::wstring_view path);

/// Enumerates visible network servers through the Windows network providers.
/// Blocks for at most a short budget, so callers should run it off the UI thread.
[[nodiscard]] std::vector<NetworkServer> discover_network_servers();

/// Enumerates disk shares of `\\SERVER`. Returns a Win32 error code; the shares
/// vector may still contain partial results.
DWORD enumerate_network_shares(const std::wstring& server, std::vector<NetworkShare>& shares);

} // namespace uf::platform
