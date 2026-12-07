#pragma once

#include <optional>
#include <string>
#include <vector>

namespace uf::core {

class NavigationHistory {
public:
    void Reset(std::wstring path);
    bool Push(std::wstring path);
    std::optional<std::wstring> Back();
    std::optional<std::wstring> Forward();

    [[nodiscard]] bool CanGoBack() const noexcept;
    [[nodiscard]] bool CanGoForward() const noexcept;
    [[nodiscard]] const std::wstring& Current() const noexcept;
    [[nodiscard]] std::size_t EntryCount() const noexcept;

private:
    std::vector<std::wstring> entries_;
    std::size_t index_ = 0;
};

} // namespace uf::core
