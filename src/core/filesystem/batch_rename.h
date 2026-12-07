#pragma once

#include "core/filesystem/file_name.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace uf::core {

/// One item considered by a batch rename. Directories never contribute an
/// extension; files keep the extension of their current name.
struct BatchRenameTarget {
    std::wstring name;
    bool is_directory = false;
};

struct BatchRenameItem {
    std::wstring old_name;
    std::wstring new_name;
};

struct BatchRenamePlan {
    FileNameError error = FileNameError::None;
    std::vector<BatchRenameItem> items;
};

/// Plans an Explorer-style batch rename: every selected item becomes
/// "<base> (<n>)<extension>" with n starting at 1. Numbers already used by any
/// name in the folder are skipped, every generated name is validated, and items
/// whose generated name equals their current one are reported unchanged.
[[nodiscard]] BatchRenamePlan plan_batch_rename(
    std::span<const BatchRenameTarget> selected, std::span<const std::wstring> folder_names,
    std::wstring_view base);

} // namespace uf::core
