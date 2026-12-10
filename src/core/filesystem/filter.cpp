#include "core/filesystem/filter.h"

#include <windows.h>

#include <cstddef>

namespace uf::core {
namespace {

bool is_space(wchar_t character) {
    return character == L' ' || character == L'\t' || character == L'\r' || character == L'\n';
}

bool equal_character(wchar_t left, wchar_t right) {
    return CompareStringOrdinal(&left, 1, &right, 1, TRUE) == CSTR_EQUAL;
}

/// Matches a whole name against `*` and `?` wildcards, without recursion and
/// with the same ordinal case-insensitive comparison as plain filter terms.
bool matches_wildcard(std::wstring_view text, std::wstring_view pattern) {
    std::size_t text_at = 0;
    std::size_t pattern_at = 0;
    std::size_t star = std::wstring_view::npos;
    std::size_t star_text = 0;
    while (text_at < text.size()) {
        if (pattern_at < pattern.size() && pattern[pattern_at] == L'?') {
            ++text_at;
            ++pattern_at;
        } else if (pattern_at < pattern.size() &&
                   equal_character(pattern[pattern_at], text[text_at])) {
            ++text_at;
            ++pattern_at;
        } else if (pattern_at < pattern.size() && pattern[pattern_at] == L'*') {
            star = pattern_at++;
            star_text = text_at;
        } else if (star != std::wstring_view::npos) {
            pattern_at = star + 1;
            text_at = ++star_text;
        } else {
            return false;
        }
    }
    while (pattern_at < pattern.size() && pattern[pattern_at] == L'*') {
        ++pattern_at;
    }
    return pattern_at == pattern.size();
}

bool has_wildcard(std::wstring_view term) {
    return term.find_first_of(L"*?") != std::wstring_view::npos;
}

} // namespace

bool contains_filter_term(std::wstring_view text, std::wstring_view term) {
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
        if (has_wildcard(query.substr(start, position - start))) {
            if (!matches_wildcard(name, query.substr(start, position - start))) {
                return false;
            }
        } else if (!contains_filter_term(name, query.substr(start, position - start))) {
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
