#pragma once

#include <string>
#include <utility>
#include <vector>

namespace uf::core {

/// A completed rename inside one folder, stored as old name -> new name.
struct RenameRecord {
    std::wstring folder;
    std::vector<std::pair<std::wstring, std::wstring>> items;
};

/// Undo and redo stacks for renames. The history only stores intent; callers
/// apply the filesystem work and commit the transition once it succeeds.
class RenameHistory {
public:
    void Push(RenameRecord record);
    void Clear();

    [[nodiscard]] const RenameRecord* UndoRecord() const noexcept;
    [[nodiscard]] const RenameRecord* RedoRecord() const noexcept;

    /// Moves the newest undo record onto the redo stack after a successful undo.
    void CommitUndo();
    /// Moves the newest redo record back onto the undo stack after a redo.
    void CommitRedo();
    /// Drops the newest undo record without making it available for redo.
    void DiscardUndo();
    /// Drops the newest redo record.
    void DiscardRedo();

    /// Rewrites the folder of every stored record after a rename, so undoing
    /// an older rename still finds its files. Returns true on any change.
    bool RemapPaths(const std::wstring& old_prefix, const std::wstring& new_prefix);

    [[nodiscard]] bool CanUndo() const noexcept;
    [[nodiscard]] bool CanRedo() const noexcept;

private:
    std::vector<RenameRecord> undo_;
    std::vector<RenameRecord> redo_;
};

} // namespace uf::core
