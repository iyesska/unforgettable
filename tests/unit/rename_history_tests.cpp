#include "core/filesystem/rename_history.h"

#include "test_framework.h"

#include <string>
#include <utility>

namespace {

uf::core::RenameRecord record(std::wstring folder, std::wstring from, std::wstring to) {
    return { std::move(folder), { { std::move(from), std::move(to) } } };
}

} // namespace

UF_TEST(rename_history_undoes_in_reverse_order) {
    uf::core::RenameHistory history;
    history.Push(record(L"C:\\work", L"a.txt", L"b.txt"));
    history.Push(record(L"C:\\work", L"b.txt", L"c.txt"));

    UF_CHECK(history.CanUndo());
    UF_CHECK(!history.CanRedo());
    UF_CHECK(history.UndoRecord() != nullptr);
    UF_CHECK(history.UndoRecord()->items.front().first == L"b.txt");
    UF_CHECK(history.UndoRecord()->items.front().second == L"c.txt");

    history.CommitUndo();
    UF_CHECK(history.UndoRecord()->items.front().first == L"a.txt");
    UF_CHECK(history.RedoRecord()->items.front().second == L"c.txt");
    UF_CHECK(history.CanRedo());

    history.CommitUndo();
    UF_CHECK(!history.CanUndo());
    history.CommitUndo();
    UF_CHECK(history.UndoRecord() == nullptr);
}

UF_TEST(rename_history_redo_restores_the_newest_record) {
    uf::core::RenameHistory history;
    history.Push(record(L"C:\\work", L"a.txt", L"b.txt"));
    history.CommitUndo();

    UF_CHECK(history.RedoRecord() != nullptr);
    UF_CHECK(history.RedoRecord()->items.front().second == L"b.txt");
    history.CommitRedo();

    UF_CHECK(history.CanUndo());
    UF_CHECK(!history.CanRedo());
    UF_CHECK(history.UndoRecord()->items.front().first == L"a.txt");
}

UF_TEST(rename_history_clears_redo_after_a_new_rename) {
    uf::core::RenameHistory history;
    history.Push(record(L"C:\\work", L"a.txt", L"b.txt"));
    history.CommitUndo();
    UF_CHECK(history.CanRedo());

    history.Push(record(L"C:\\work", L"c.txt", L"d.txt"));
    UF_CHECK(!history.CanRedo());
    UF_CHECK(history.UndoRecord()->items.front().first == L"c.txt");
}

UF_TEST(rename_history_ignores_empty_records_and_discards_cleanly) {
    uf::core::RenameHistory history;
    history.Push({ L"C:\\work", {} });
    UF_CHECK(!history.CanUndo());

    history.Push(record(L"C:\\work", L"a.txt", L"b.txt"));
    history.DiscardUndo();
    UF_CHECK(!history.CanUndo());
    UF_CHECK(!history.CanRedo());

    history.Push(record(L"C:\\work", L"a.txt", L"b.txt"));
    history.CommitUndo();
    history.DiscardRedo();
    UF_CHECK(!history.CanRedo());
}

UF_TEST(rename_history_remaps_records_inside_a_renamed_folder) {
    uf::core::RenameHistory history;
    history.Push(record(L"C:\\work\\Old", L"a.txt", L"b.txt"));
    history.Push(record(L"C:\\work\\Other", L"c.txt", L"d.txt"));
    history.CommitUndo();

    UF_CHECK(history.RemapPaths(L"C:\\work\\Old", L"C:\\work\\New"));
    UF_CHECK(history.UndoRecord()->folder == L"C:\\work\\New");
    UF_CHECK(history.RedoRecord()->folder == L"C:\\work\\Other");
    UF_CHECK(!history.RemapPaths(L"C:\\work\\Old", L"C:\\work\\New"));
}
