#include "core/filesystem/rename_history.h"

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

} // namespace uf::core
