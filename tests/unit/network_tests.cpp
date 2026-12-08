#include "test_framework.h"

#include "platform/windows/network.h"

using namespace uf::platform;

UF_TEST(network_server_paths) {
    UF_CHECK(is_network_server_path(L"\\\\SERVER"));
    UF_CHECK(is_network_server_path(L"\\\\server"));
    UF_CHECK(!is_network_server_path(L"\\\\SERVER\\Share"));
    UF_CHECK(!is_network_server_path(L"C:\\"));
    UF_CHECK(!is_network_server_path(L"\\\\?\\UNC\\SERVER"));
    UF_CHECK(!is_network_server_path(L"\\\\?\\C:\\"));
    UF_CHECK(!is_network_server_path(L"\\\\"));
}
