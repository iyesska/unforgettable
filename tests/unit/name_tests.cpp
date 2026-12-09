#include "core/filesystem/file_name.h"

#include "test_framework.h"

#include <string>

UF_TEST(file_names_accept_ordinary_names) {
    UF_CHECK(uf::core::validate_file_name(L"Report.txt") == uf::core::FileNameError::None);
    UF_CHECK(uf::core::validate_file_name(L"New folder") == uf::core::FileNameError::None);
    UF_CHECK(uf::core::validate_file_name(L"archive.tar.gz") == uf::core::FileNameError::None);
    UF_CHECK(uf::core::validate_file_name(L"invoice (draft).pdf") ==
             uf::core::FileNameError::None);
    UF_CHECK(uf::core::validate_file_name(L".gitignore") == uf::core::FileNameError::None);
}

UF_TEST(file_names_reject_empty_and_dot_entries) {
    UF_CHECK(uf::core::validate_file_name(L"") == uf::core::FileNameError::Empty);
    UF_CHECK(uf::core::validate_file_name(L".") == uf::core::FileNameError::DotEntry);
    UF_CHECK(uf::core::validate_file_name(L"..") == uf::core::FileNameError::DotEntry);
}

UF_TEST(file_names_reject_invalid_characters) {
    for (const wchar_t* name : { L"a/b", L"a\\b", L"a:b", L"a*b", L"a?b", L"a\"b", L"a<b",
                                 L"a>b", L"a|b" }) {
        UF_CHECK(uf::core::validate_file_name(name) ==
                 uf::core::FileNameError::InvalidCharacter);
    }
    UF_CHECK(uf::core::validate_file_name(std::wstring(L"a") + wchar_t(7) + L"b") ==
             uf::core::FileNameError::InvalidCharacter);
}

UF_TEST(file_names_reject_reserved_device_names) {
    for (const wchar_t* name : { L"CON", L"con", L"Prn.txt", L"AUX", L"NUL.log", L"COM1",
                                 L"lpt9.txt" }) {
        UF_CHECK(uf::core::validate_file_name(name) == uf::core::FileNameError::ReservedName);
    }
    UF_CHECK(uf::core::validate_file_name(L"COM10") == uf::core::FileNameError::None);
    UF_CHECK(uf::core::validate_file_name(L"CONSOLE") == uf::core::FileNameError::None);
    UF_CHECK(uf::core::validate_file_name(L"communications") == uf::core::FileNameError::None);
}

UF_TEST(file_names_reject_trailing_dots_and_spaces) {
    UF_CHECK(uf::core::validate_file_name(L"name.") ==
             uf::core::FileNameError::TrailingDotOrSpace);
    UF_CHECK(uf::core::validate_file_name(L"name ") ==
             uf::core::FileNameError::TrailingDotOrSpace);
}

UF_TEST(file_names_reject_oversized_components) {
    const std::wstring too_long(256, L'a');
    UF_CHECK(uf::core::validate_file_name(too_long) == uf::core::FileNameError::TooLong);
    const std::wstring maximum(255, L'a');
    UF_CHECK(uf::core::validate_file_name(maximum) == uf::core::FileNameError::None);
}

UF_TEST(file_name_errors_have_messages) {
    for (uf::core::FileNameError error :
         { uf::core::FileNameError::Empty, uf::core::FileNameError::DotEntry,
           uf::core::FileNameError::InvalidCharacter, uf::core::FileNameError::ReservedName,
           uf::core::FileNameError::TrailingDotOrSpace, uf::core::FileNameError::TooLong }) {
        UF_CHECK(!uf::core::file_name_error_message(error).empty());
    }
}

UF_TEST(pasted_file_name_text_drops_control_characters) {
    UF_CHECK(uf::core::sanitize_file_name_input(L"Report 2026.txt") == L"Report 2026.txt");
    UF_CHECK(uf::core::sanitize_file_name_input(L"first\r\nsecond\tthird") == L"firstsecondthird");
    UF_CHECK(uf::core::sanitize_file_name_input(std::wstring(L"a") + wchar_t(127) + L"b") ==
             L"ab");
}
