#include "core/navigation/navigation_history.h"
#include "core/filesystem/path_utils.h"

#include <utility>

namespace uf::core {
namespace {
constexpr std::size_t kMaximumEntries = 256;
}

void NavigationHistory::Reset(std::wstring path) {
    entries_.clear();
    if (!path.empty()) {
        entries_.push_back(std::move(path));
    }
    index_ = 0;
}

bool NavigationHistory::Push(std::wstring path) {
    if (path.empty()) {
        return false;
    }
    if (entries_.empty()) {
        entries_.push_back(std::move(path));
        index_ = 0;
        return true;
    }
    if (paths_equal(entries_[index_], path)) {
        return false;
    }

    entries_.resize(index_ + 1);
    entries_.push_back(std::move(path));
    index_ = entries_.size() - 1;

    if (entries_.size() > kMaximumEntries) {
        const std::size_t excess = entries_.size() - kMaximumEntries;
        entries_.erase(entries_.begin(), entries_.begin() + static_cast<std::ptrdiff_t>(excess));
        index_ -= excess;
    }
    return true;
}

std::optional<std::wstring> NavigationHistory::Back() {
    if (!CanGoBack()) {
        return std::nullopt;
    }
    --index_;
    return entries_[index_];
}

std::optional<std::wstring> NavigationHistory::Forward() {
    if (!CanGoForward()) {
        return std::nullopt;
    }
    ++index_;
    return entries_[index_];
}

bool NavigationHistory::CanGoBack() const noexcept {
    return !entries_.empty() && index_ > 0;
}

bool NavigationHistory::CanGoForward() const noexcept {
    return !entries_.empty() && index_ + 1 < entries_.size();
}

const std::wstring& NavigationHistory::Current() const noexcept {
    static const std::wstring empty;
    return entries_.empty() ? empty : entries_[index_];
}

std::size_t NavigationHistory::EntryCount() const noexcept {
    return entries_.size();
}

const std::vector<std::wstring>& NavigationHistory::Entries() const noexcept {
    return entries_;
}

std::size_t NavigationHistory::Index() const noexcept {
    return index_;
}

bool NavigationHistory::JumpTo(std::size_t index) {
    if (index >= entries_.size() || index == index_) {
        return false;
    }
    index_ = index;
    return true;
}

bool NavigationHistory::RemapPaths(const std::wstring& old_prefix,
                                   const std::wstring& new_prefix) {
    bool changed = false;
    for (std::wstring& entry : entries_) {
        std::wstring updated = remap_path(entry, old_prefix, new_prefix);
        if (updated != entry) {
            entry = std::move(updated);
            changed = true;
        }
    }
    return changed;
}

} // namespace uf::core
