#include "test_framework.h"

#include "core/filesystem/drop_rules.h"

using namespace uf::core;

UF_TEST(drop_skips_items_already_in_destination) {
    const auto accepted =
        filter_drop_sources({ L"C:\\Users\\iyesska\\note.txt" }, L"C:\\Users\\iyesska");
    UF_CHECK(accepted.empty());
}

UF_TEST(drop_keeps_items_from_other_folders) {
    const auto accepted = filter_drop_sources({ L"C:\\Temp\\note.txt" }, L"C:\\Users\\iyesska");
    UF_REQUIRE(accepted.size() == 1);
    UF_CHECK(accepted[0] == L"C:\\Temp\\note.txt");
}

UF_TEST(drop_keeps_same_folder_items_when_the_drop_copies) {
    const auto accepted =
        filter_drop_sources({ L"C:\\Users\\iyesska\\note.txt" }, L"C:\\Users\\iyesska", true);
    UF_REQUIRE(accepted.size() == 1);
    UF_CHECK(accepted[0] == L"C:\\Users\\iyesska\\note.txt");
}

UF_TEST(drop_rejects_a_folder_into_itself_even_when_the_drop_copies) {
    UF_CHECK(filter_drop_sources({ L"C:\\Temp\\Folder" }, L"C:\\Temp\\Folder", true).empty());
    UF_CHECK(
        filter_drop_sources({ L"C:\\Temp\\Folder" }, L"C:\\Temp\\Folder\\Nested", true).empty());
}

UF_TEST(drop_rejects_folder_into_itself) {
    UF_CHECK(
        filter_drop_sources({ L"C:\\Temp\\Folder" }, L"C:\\Temp\\Folder\\Nested").empty());
    UF_CHECK(filter_drop_sources({ L"C:\\Temp\\Folder" }, L"C:\\Temp\\Folder").empty());
}

UF_TEST(drop_removes_duplicate_sources) {
    const auto accepted = filter_drop_sources(
        { L"C:\\Temp\\note.txt", L"c:\\temp\\NOTE.TXT" }, L"C:\\Users\\iyesska");
    UF_CHECK(accepted.size() == 1);
}

UF_TEST(drop_defaults_to_move_only_inside_one_volume) {
    UF_CHECK(drop_defaults_to_move({ L"C:\\Temp\\note.txt" }, L"C:\\Users\\iyesska"));
    UF_CHECK(!drop_defaults_to_move({ L"C:\\Temp\\note.txt" }, L"D:\\Archive"));
    UF_CHECK(!drop_defaults_to_move({}, L"C:\\Users\\iyesska"));
}
