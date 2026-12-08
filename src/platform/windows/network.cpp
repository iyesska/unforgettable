#include "platform/windows/network.h"

#include <lm.h>
#include <lmapibuf.h>
#include <lmshare.h>
#include <winnetwk.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <unordered_set>

namespace uf::platform {
namespace {

constexpr DWORD kEnumBufferBytes = 16 * 1024;
constexpr std::size_t kMaxServers = 64;
constexpr auto kDiscoveryBudget = std::chrono::milliseconds(1500);

struct EnumHandle {
    HANDLE value = nullptr;
    ~EnumHandle() {
        if (value != nullptr) {
            WNetCloseEnum(value);
        }
    }
    EnumHandle(const EnumHandle&) = delete;
    EnumHandle& operator=(const EnumHandle&) = delete;
    EnumHandle() = default;
};

std::wstring lower_ascii(std::wstring text) {
    std::transform(text.begin(), text.end(), text.begin(), [](wchar_t character) {
        return character >= L'A' && character <= L'Z' ? static_cast<wchar_t>(character - L'A' + L'a')
                                                      : character;
    });
    return text;
}

bool is_server_root(const std::wstring& remote) {
    if (remote.size() <= 2 || !remote.starts_with(L"\\\\")) {
        return false;
    }
    return remote.find(L'\\', 2) == std::wstring::npos;
}

void collect_servers(const NETRESOURCEW* parent, int depth,
                     std::chrono::steady_clock::time_point deadline,
                     std::unordered_set<std::wstring>& seen,
                     std::vector<NetworkServer>& servers) {
    if (depth > 3 || std::chrono::steady_clock::now() >= deadline ||
        servers.size() >= kMaxServers) {
        return;
    }

    EnumHandle handle;
    const DWORD opened = WNetOpenEnumW(RESOURCE_GLOBALNET, RESOURCETYPE_ANY, 0,
                                       const_cast<NETRESOURCEW*>(parent), &handle.value);
    if (opened != NO_ERROR) {
        return;
    }

    std::unique_ptr<unsigned char[]> buffer(new unsigned char[kEnumBufferBytes]);
    for (;;) {
        if (std::chrono::steady_clock::now() >= deadline || servers.size() >= kMaxServers) {
            break;
        }
        DWORD count = static_cast<DWORD>(-1);
        DWORD size = kEnumBufferBytes;
        const DWORD result =
            WNetEnumResourceW(handle.value, &count, buffer.get(), &size);
        if (result != NO_ERROR && result != ERROR_MORE_DATA) {
            break;
        }
        const auto* resources = reinterpret_cast<const NETRESOURCEW*>(buffer.get());
        for (DWORD index = 0; index < count; ++index) {
            const NETRESOURCEW& resource = resources[index];
            const std::wstring remote = resource.lpRemoteName != nullptr ? resource.lpRemoteName : L"";
            if (remote.empty()) {
                continue;
            }
            if (resource.dwDisplayType == RESOURCEDISPLAYTYPE_SERVER ||
                (is_server_root(remote) &&
                 (resource.dwUsage & RESOURCEUSAGE_CONTAINER) != 0)) {
                const std::wstring key = lower_ascii(remote);
                if (seen.insert(key).second) {
                    servers.push_back({ remote, remote.substr(2) });
                }
                continue;
            }
            if ((resource.dwUsage & RESOURCEUSAGE_CONTAINER) != 0) {
                NETRESOURCEW copy = resource;
                collect_servers(&copy, depth + 1, deadline, seen, servers);
            }
        }
        if (result == NO_ERROR) {
            break;
        }
    }
}

} // namespace

bool is_network_server_path(std::wstring_view path) {
    if (path.size() <= 2 || !path.starts_with(L"\\\\")) {
        return false;
    }
    if (path.starts_with(L"\\\\?\\") || path.starts_with(L"\\\\.\\")) {
        return false;
    }
    return path.find(L'\\', 2) == std::wstring_view::npos;
}

std::vector<NetworkServer> discover_network_servers() {
    std::vector<NetworkServer> servers;
    std::unordered_set<std::wstring> seen;
    collect_servers(nullptr, 0, std::chrono::steady_clock::now() + kDiscoveryBudget, seen,
                    servers);
    std::sort(servers.begin(), servers.end(),
              [](const NetworkServer& left, const NetworkServer& right) {
                  return left.display_name < right.display_name;
              });
    return servers;
}

DWORD enumerate_network_shares(const std::wstring& server, std::vector<NetworkShare>& shares) {
    shares.clear();
    if (!is_network_server_path(server)) {
        return ERROR_INVALID_PARAMETER;
    }
    std::wstring host = server.substr(2);

    BYTE* buffer = nullptr;
    DWORD read = 0;
    DWORD total = 0;
    DWORD resume = 0;
    const DWORD result = NetShareEnum(host.data(), 1, &buffer, MAX_PREFERRED_LENGTH, &read,
                                      &total, &resume);
    if (result != NERR_Success && result != ERROR_MORE_DATA) {
        return result;
    }

    const auto* entries = reinterpret_cast<const SHARE_INFO_1*>(buffer);
    for (DWORD index = 0; index < read; ++index) {
        const SHARE_INFO_1& entry = entries[index];
        const DWORD base_type = entry.shi1_type & 0x0000FFFF;
        if (base_type != STYPE_DISKTREE) {
            continue;
        }
        NetworkShare share;
        if (entry.shi1_netname != nullptr) {
            share.name = entry.shi1_netname;
        }
        if (share.name.empty()) {
            continue;
        }
        shares.push_back(std::move(share));
    }
    if (buffer != nullptr) {
        NetApiBufferFree(buffer);
    }
    return NO_ERROR;
}

} // namespace uf::platform
