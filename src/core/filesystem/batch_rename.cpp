#include "core/filesystem/batch_rename.h"

#include <algorithm>
#include <cwctype>
#include <unordered_set>

namespace uf::core {
namespace {

std::wstring extension_of(const BatchRenameTarget& target) {
    if (target.is_directory) {
        return {};
    }
    const std::size_t dot = target.name.rfind(L'.');
    if (dot == std::wstring::npos || dot == 0) {
        return {};
    }
    return target.name.substr(dot);
}

std::wstring trimmed(std::wstring_view text) {
    const std::size_t first = text.find_first_not_of(L" \t\r\n");
    if (first == std::wstring_view::npos) {
        return {};
    }
    const std::size_t last = text.find_last_not_of(L" \t\r\n");
    return std::wstring(text.substr(first, last - first + 1));
}

std::wstring folded(std::wstring_view text) {
    std::wstring result(text);
    std::transform(result.begin(), result.end(), result.begin(),
                   [](wchar_t character) { return static_cast<wchar_t>(std::towlower(character)); });
    return result;
}

} // namespace

BatchRenamePlan plan_batch_rename(std::span<const BatchRenameTarget> selected,
                                  std::span<const std::wstring> folder_names,
                                  std::wstring_view base) {
    BatchRenamePlan plan;
    const std::wstring prefix = trimmed(base);
    if (prefix.empty()) {
        plan.error = FileNameError::Empty;
        return plan;
    }

    std::unordered_set<std::wstring> taken;
    taken.reserve(folder_names.size() + selected.size() * 2);
    for (const std::wstring& name : folder_names) {
        taken.insert(folded(name));
    }

    std::size_t number = 1;
    plan.items.reserve(selected.size());
    for (const BatchRenameTarget& target : selected) {
        const std::wstring extension = extension_of(target);
        std::wstring candidate;
        do {
            candidate = prefix + L" (" + std::to_wstring(number) + L")" + extension;
            ++number;
        } while (candidate != target.name && taken.contains(folded(candidate)));

        const FileNameError error = validate_file_name(candidate);
        if (error != FileNameError::None) {
            plan.error = error;
            plan.items.clear();
            return plan;
        }
        taken.insert(folded(candidate));
        plan.items.push_back({ target.name, std::move(candidate) });
    }
    return plan;
}

} // namespace uf::core
