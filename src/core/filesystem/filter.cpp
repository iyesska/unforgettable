#include "core/filesystem/filter.h"

#include <windows.h>

#include <cstddef>

namespace uf::core {
namespace {

bool contains_ordinal_ignore_case(std::wstring_view text, std::wstring_view term) {
    if (term.empty()) {
        return true;
    }
    if (term.size() > text.size()) {
        return false;
    }
    const int term_length = static_cast<int>(term.size());
    const std::size_t last = text.size() - term.size();
    for (std::size_t index = 0; index <= last; ++index) {
        const int result = CompareStringOrdinal(text.data() + index, term_length, term.data(),
                                                term_length, TRUE);
        if (result == CSTR_EQUAL) {
            return true;
        }
    }
    return false;
}

bool is_space(wchar_t character) {
    return character == L' ' || character == L'\t' || character == L'\r' || character == L'\n';
}

} // namespace

bool matches_filter(std::wstring_view name, std::wstring_view query) {
    std::size_t position = 0;
    while (position < query.size()) {
        while (position < query.size() && is_space(query[position])) {
            ++position;
        }
        const std::size_t start = position;
        while (position < query.size() && !is_space(query[position])) {
            ++position;
        }
        if (start == position) {
            continue;
        }
        if (!contains_ordinal_ignore_case(name, query.substr(start, position - start))) {
            return false;
        }
    }
    return true;
}

bool matches_prefix(std::wstring_view name, std::wstring_view prefix) {
    if (prefix.empty()) {
        return true;
    }
    if (prefix.size() > name.size()) {
        return false;
    }
    const int length = static_cast<int>(prefix.size());
    return CompareStringOrdinal(name.data(), length, prefix.data(), length, TRUE) == CSTR_EQUAL;
}

} // namespace uf::core
