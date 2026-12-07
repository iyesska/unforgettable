#pragma once

#include <string>
#include <vector>

namespace uf::platform {

struct UserPlace {
    std::wstring id;
    std::wstring label;
    std::wstring path;
};

/// The standard user folders that exist on this machine, in sidebar order.
std::vector<UserPlace> load_user_places();

} // namespace uf::platform
