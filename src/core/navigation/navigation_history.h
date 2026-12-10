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
    /// Entries in visit order and the index of the current one, for history
    /// menus.
    [[nodiscard]] const std::vector<std::wstring>& Entries() const noexcept;
    [[nodiscard]] std::size_t Index() const noexcept;
    /// Jumps to an already visited entry without adding a new one.
    bool JumpTo(std::size_t index);
    /// Rewrites every entry after a folder rename. Returns true when at least
    /// one entry changed.
    bool RemapPaths(const std::wstring& old_prefix, const std::wstring& new_prefix);

private:
    std::vector<std::wstring> entries_;
    std::size_t index_ = 0;
};

} // namespace uf::core
