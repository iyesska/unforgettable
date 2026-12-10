#include "core/filesystem/rename_history.h"
#include "core/filesystem/path_utils.h"

#include <utility>

namespace uf::core {

void RenameHistory::Push(RenameRecord record) {
    if (record.items.empty()) {
        return;
    }
    redo_.clear();
    undo_.push_back(std::move(record));
}

void RenameHistory::Clear() {
    undo_.clear();
    redo_.clear();
}

const RenameRecord* RenameHistory::UndoRecord() const noexcept {
    return undo_.empty() ? nullptr : &undo_.back();
}

const RenameRecord* RenameHistory::RedoRecord() const noexcept {
    return redo_.empty() ? nullptr : &redo_.back();
}

void RenameHistory::CommitUndo() {
    if (undo_.empty()) {
        return;
    }
    redo_.push_back(std::move(undo_.back()));
    undo_.pop_back();
}

void RenameHistory::CommitRedo() {
    if (redo_.empty()) {
        return;
    }
    undo_.push_back(std::move(redo_.back()));
    redo_.pop_back();
}

void RenameHistory::DiscardUndo() {
    if (!undo_.empty()) {
        undo_.pop_back();
    }
}

void RenameHistory::DiscardRedo() {
    if (!redo_.empty()) {
        redo_.pop_back();
    }
}

bool RenameHistory::CanUndo() const noexcept {
    return !undo_.empty();
}

bool RenameHistory::CanRedo() const noexcept {
    return !redo_.empty();
}

bool RenameHistory::RemapPaths(const std::wstring& old_prefix,
                               const std::wstring& new_prefix) {
    bool changed = false;
    const auto remap_records = [&](std::vector<RenameRecord>& records) {
        for (RenameRecord& record : records) {
            std::wstring updated = remap_path(record.folder, old_prefix, new_prefix);
            if (updated != record.folder) {
                record.folder = std::move(updated);
                changed = true;
            }
        }
    };
    remap_records(undo_);
    remap_records(redo_);
    return changed;
}

} // namespace uf::core
