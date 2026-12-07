#include "core/filesystem/batch_rename.h"

#include "test_framework.h"

#include <string>
#include <vector>

namespace {

using uf::core::BatchRenamePlan;
using uf::core::BatchRenameTarget;
using uf::core::FileNameError;
using uf::core::plan_batch_rename;

BatchRenamePlan plan(std::vector<BatchRenameTarget> selected,
                     std::vector<std::wstring> folder_names, std::wstring_view base) {
    return plan_batch_rename(selected, folder_names, base);
}

} // namespace

UF_TEST(batch_rename_numbers_items_and_keeps_extensions) {
    const BatchRenamePlan result =
        plan({ { L"alpha.txt", false }, { L"photo.JPG", false } },
             { L"alpha.txt", L"photo.JPG", L"notes.md" }, L"Trip");

    UF_CHECK(result.error == FileNameError::None);
    UF_CHECK(result.items.size() == 2);
    UF_CHECK(result.items[0].old_name == L"alpha.txt");
    UF_CHECK(result.items[0].new_name == L"Trip (1).txt");
    UF_CHECK(result.items[1].old_name == L"photo.JPG");
    UF_CHECK(result.items[1].new_name == L"Trip (2).JPG");
}

UF_TEST(batch_rename_skips_names_already_present) {
    const BatchRenamePlan result =
        plan({ { L"alpha.txt", false }, { L"beta.txt", false } },
             { L"alpha.txt", L"beta.txt", L"Trip (1).txt", L"trip (2).txt" }, L"Trip");

    UF_CHECK(result.error == FileNameError::None);
    UF_CHECK(result.items.size() == 2);
    UF_CHECK(result.items[0].new_name == L"Trip (3).txt");
    UF_CHECK(result.items[1].new_name == L"Trip (4).txt");
}

UF_TEST(batch_rename_keeps_a_name_that_already_matches) {
    const BatchRenamePlan result =
        plan({ { L"Trip (1).txt", false }, { L"beta.txt", false } },
             { L"Trip (1).txt", L"beta.txt" }, L"Trip");

    UF_CHECK(result.error == FileNameError::None);
    UF_CHECK(result.items.size() == 2);
    UF_CHECK(result.items[0].new_name == L"Trip (1).txt");
    UF_CHECK(result.items[1].new_name == L"Trip (2).txt");
}

UF_TEST(batch_rename_leaves_folders_without_extensions) {
    const BatchRenamePlan result =
        plan({ { L"project.v1", true }, { L"archive.tar.gz", false }, { L".gitignore", false } },
             { L"project.v1", L"archive.tar.gz", L".gitignore" }, L"Base");

    UF_CHECK(result.error == FileNameError::None);
    UF_CHECK(result.items.size() == 3);
    UF_CHECK(result.items[0].new_name == L"Base (1)");
    UF_CHECK(result.items[1].new_name == L"Base (2).gz");
    UF_CHECK(result.items[2].new_name == L"Base (3)");
}

UF_TEST(batch_rename_rejects_an_empty_base) {
    UF_CHECK(plan({ { L"alpha.txt", false } }, { L"alpha.txt" }, L"   ").error ==
             FileNameError::Empty);
}

UF_TEST(batch_rename_rejects_invalid_characters) {
    const BatchRenamePlan result =
        plan({ { L"alpha.txt", false } }, { L"alpha.txt" }, L"bad:name");
    UF_CHECK(result.error == FileNameError::InvalidCharacter);
    UF_CHECK(result.items.empty());
}

UF_TEST(batch_rename_rejects_names_that_are_too_long) {
    const std::wstring long_base(260, L'a');
    const BatchRenamePlan result =
        plan({ { L"alpha.txt", false } }, { L"alpha.txt" }, long_base);
    UF_CHECK(result.error == FileNameError::TooLong);
    UF_CHECK(result.items.empty());
}
