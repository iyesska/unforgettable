#include "core/filesystem/file_name.h"
#include "core/text/localization.h"

#include <algorithm>
#include <array>
#include <cwctype>

namespace uf::core {
namespace {

constexpr std::size_t kMaxComponentLength = 255;

bool is_reserved_name(std::wstring_view name) {
    const std::size_t dot = name.find(L'.');
    std::wstring_view base = dot == std::wstring_view::npos ? name : name.substr(0, dot);
    while (!base.empty() && base.back() == L' ') {
        base.remove_suffix(1);
    }

    std::wstring upper(base);
    std::transform(upper.begin(), upper.end(), upper.begin(),
                   [](wchar_t character) { return static_cast<wchar_t>(std::towupper(character)); });

    constexpr std::array<std::wstring_view, 4> reserved{
        L"CON", L"PRN", L"AUX", L"NUL",
    };
    if (std::ranges::find(reserved, upper) != reserved.end()) {
        return true;
    }

    constexpr std::array<std::wstring_view, 2> prefixes{ L"COM", L"LPT" };
    for (std::wstring_view prefix : prefixes) {
        if (upper.size() == 4 && upper.starts_with(prefix) && upper[3] >= L'1' &&
            upper[3] <= L'9') {
            return true;
        }
    }
    return false;
}

bool is_invalid_character(wchar_t character) {
    if (character < 32) {
        return true;
    }
    switch (character) {
    case L'<':
    case L'>':
    case L':':
    case L'"':
    case L'/':
    case L'\\':
    case L'|':
    case L'?':
    case L'*':
        return true;
    default:
        return false;
    }
}

} // namespace

FileNameError validate_file_name(std::wstring_view name) {
    if (name.empty()) {
        return FileNameError::Empty;
    }
    if (name == L"." || name == L"..") {
        return FileNameError::DotEntry;
    }
    if (name.size() > kMaxComponentLength) {
        return FileNameError::TooLong;
    }

    const wchar_t last = name.back();
    if (last == L'.' || last == L' ') {
        return FileNameError::TrailingDotOrSpace;
    }

    for (wchar_t character : name) {
        if (is_invalid_character(character)) {
            return FileNameError::InvalidCharacter;
        }
    }

    if (is_reserved_name(name)) {
        return FileNameError::ReservedName;
    }

    return FileNameError::None;
}

std::wstring file_name_error_message(FileNameError error) {
    switch (error) {
    case FileNameError::None:
        return {};
    case FileNameError::Empty:
        return core::tr(L"A name is required.");
    case FileNameError::DotEntry:
        return core::tr(L"\".\" and \"..\" cannot be used as names.");
    case FileNameError::InvalidCharacter:
        return core::tr(L"The name contains characters that aren't allowed.");
    case FileNameError::ReservedName:
        return core::tr(L"That name is reserved by Windows.");
    case FileNameError::TrailingDotOrSpace:
        return core::tr(L"A name can't end with a dot or a space.");
    case FileNameError::TooLong:
        return core::tr(L"The name is too long.");
    }
    return {};
}

std::wstring sanitize_file_name_input(std::wstring_view text) {
    std::wstring result;
    result.reserve(text.size());
    for (const wchar_t character : text) {
        if (character >= 32 && character != 127) {
            result.push_back(character);
        }
    }
    return result;
}

} // namespace uf::core
