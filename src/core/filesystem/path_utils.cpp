#include "core/filesystem/path_utils.h"

#include <windows.h>
#include <pathcch.h>

#include <algorithm>
#include <cwctype>

namespace uf::core {
namespace {

std::wstring trim_copy(std::wstring_view input) {
    std::size_t begin = 0;
    std::size_t end = input.size();
    while (begin < end && std::iswspace(static_cast<wint_t>(input[begin])) != 0) {
        ++begin;
    }
    while (end > begin && std::iswspace(static_cast<wint_t>(input[end - 1])) != 0) {
        --end;
    }
    return std::wstring(input.substr(begin, end - begin));
}

std::wstring expand_environment(const std::wstring& input) {
    if (input.find(L'%') == std::wstring::npos) {
        return input;
    }
    const DWORD required = ExpandEnvironmentStringsW(input.c_str(), nullptr, 0);
    if (required == 0) {
        return input;
    }
    std::wstring expanded(required, L'\0');
    const DWORD written = ExpandEnvironmentStringsW(input.c_str(), expanded.data(), required);
    if (written == 0 || written > required) {
        return input;
    }
    expanded.resize(written > 0 ? written - 1 : 0);
    return expanded;
}

std::wstring strip_extended_prefix(std::wstring path) {
    if (path.starts_with(L"\\\\?\\UNC\\")) {
        return L"\\\\" + path.substr(8);
    }
    if (path.starts_with(L"\\\\?\\")) {
        return path.substr(4);
    }
    return path;
}

std::size_t root_length(const std::wstring& path) {
    if (path.empty()) {
        return 0;
    }
    PCWSTR root_end = nullptr;
    if (FAILED(PathCchSkipRoot(path.c_str(), &root_end)) || root_end == nullptr) {
        return 0;
    }
    const auto length = static_cast<std::size_t>(root_end - path.c_str());
    return std::min(length, path.size());
}

std::wstring normalized_for_compare(const std::wstring& input) {
    std::wstring value = input;
    while (value.size() > 1 && value.back() == L'\\') {
        value.pop_back();
    }
    return value;
}

} // namespace

std::wstring normalize_path(std::wstring_view input, std::wstring_view base) {
    std::wstring path = trim_copy(input);
    if (path.size() >= 2) {
        const wchar_t first = path.front();
        const wchar_t last = path.back();
        if ((first == L'"' && last == L'"') || (first == L'\'' && last == L'\'')) {
            path = trim_copy(std::wstring_view(path).substr(1, path.size() - 2));
        }
    }
    if (path.empty()) {
        return {};
    }

    path = strip_extended_prefix(std::move(path));
    path = expand_environment(path);
    std::ranges::replace(path, L'/', L'\\');

    if (!base.empty()) {
        std::wstring base_path(base);
        std::ranges::replace(base_path, L'/', L'\\');
        if (root_length(path) == 0) {
            if (!base_path.empty() && base_path.back() != L'\\') {
                base_path.push_back(L'\\');
            }
            path = base_path + path;
        } else if (!path.empty() && path.front() == L'\\' &&
                   (path.size() == 1 || path[1] != L'\\')) {
            // A rooted path keeps the drive or UNC share of the current folder.
            const std::size_t base_root = root_length(base_path);
            if (base_root > 0) {
                path = base_path.substr(0, base_root) + path;
            }
        }
    }

    if (path.size() == 2 && path[1] == L':') {
        path.push_back(L'\\');
    }

    std::wstring resolved;
    DWORD required = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (required > 0) {
        resolved.resize(required);
        const DWORD written = GetFullPathNameW(path.c_str(), required, resolved.data(), nullptr);
        if (written == 0) {
            resolved.clear();
        } else if (written < required) {
            resolved.resize(written);
        } else {
            resolved.resize(required - 1);
        }
    }
    if (resolved.empty()) {
        resolved = path;
    }

    if (resolved.empty()) {
        return resolved;
    }

    const std::size_t root = root_length(resolved);
    while (resolved.size() > 1 && resolved.size() > root && resolved.back() == L'\\') {
        resolved.pop_back();
    }
    return resolved;
}

PathCompletionQuery completion_query(std::wstring_view input, std::wstring_view base) {
    std::wstring raw = trim_copy(input);
    if (raw.size() >= 2) {
        const wchar_t first = raw.front();
        const wchar_t last = raw.back();
        if ((first == L'"' && last == L'"') || (first == L'\'' && last == L'\'')) {
            raw = trim_copy(std::wstring_view(raw).substr(1, raw.size() - 2));
        }
    }
    if (raw.empty()) {
        return {};
    }
    const bool wants_children = raw.back() == L'\\' || raw.back() == L'/';
    const std::wstring normalized = normalize_path(raw, base);
    if (normalized.empty()) {
        return {};
    }
    if (wants_children || is_root_path(normalized)) {
        return { normalized, {} };
    }
    std::wstring directory = parent_path(normalized);
    std::wstring prefix = file_name(normalized);
    if (directory.empty() || prefix.empty()) {
        return {};
    }
    return { std::move(directory), std::move(prefix) };
}

std::wstring to_extended_path(const std::wstring& canonical_path) {
    if (canonical_path.starts_with(L"\\\\?\\")) {
        return canonical_path;
    }
    if (canonical_path.starts_with(L"\\\\")) {
        return L"\\\\?\\UNC\\" + canonical_path.substr(2);
    }
    return L"\\\\?\\" + canonical_path;
}

std::wstring parent_path(const std::wstring& canonical_path) {
    if (canonical_path.empty()) {
        return {};
    }
    std::wstring path = canonical_path;
    const std::size_t root = root_length(path);
    while (path.size() > root && path.back() == L'\\') {
        path.pop_back();
    }
    if (path.size() <= root) {
        return path;
    }

    const std::size_t slash = path.find_last_of(L'\\');
    if (slash == std::wstring::npos || slash < root) {
        std::wstring root_path = path.substr(0, root);
        if (!root_path.empty() && root_path.back() != L'\\') {
            root_path.push_back(L'\\');
        }
        return root_path;
    }
    return path.substr(0, slash);
}

std::wstring join_path(const std::wstring& base, std::wstring_view child) {
    if (base.empty()) {
        return std::wstring(child);
    }
    if (child.empty()) {
        return base;
    }
    std::wstring result = base;
    if (result.back() != L'\\' && child.front() != L'\\') {
        result.push_back(L'\\');
    }
    result.append(child);
    return result;
}

std::wstring quote_path_argument(std::wstring_view path) {
    std::wstring quoted;
    quoted.reserve(path.size() + 4);
    quoted.push_back(L'"');
    quoted.append(path);
    // Windows command-line parsing treats a backslash before the closing quote
    // as escaping it. Drive and share roots end with a separator, so each
    // trailing backslash is doubled to keep the argument intact.
    std::size_t trailing = 0;
    while (trailing < path.size() && path[path.size() - 1 - trailing] == L'\\') {
        ++trailing;
    }
    quoted.append(trailing, L'\\');
    quoted.push_back(L'"');
    return quoted;
}

std::wstring file_name(const std::wstring& path) {
    if (path.empty() || is_root_path(path)) {
        return path;
    }
    std::wstring value = path;
    while (value.size() > 1 && value.back() == L'\\') {
        value.pop_back();
    }
    const std::size_t slash = value.find_last_of(L'\\');
    if (slash == std::wstring::npos) {
        return value;
    }
    return value.substr(slash + 1);
}

bool is_root_path(const std::wstring& path) {
    if (path.empty()) {
        return false;
    }
    std::wstring value = path;
    while (value.size() > 1 && value.back() == L'\\') {
        value.pop_back();
    }
    const std::size_t root = root_length(value);
    return root != 0 && root >= value.size();
}

bool paths_equal(const std::wstring& left, const std::wstring& right) {
    if (left.empty() || right.empty()) {
        return false;
    }
    const std::wstring a = normalized_for_compare(left);
    const std::wstring b = normalized_for_compare(right);
    return CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()), b.c_str(),
                                static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

bool path_is_within(const std::wstring& child, const std::wstring& parent) {
    if (child.size() <= parent.size() || parent.empty()) {
        return false;
    }
    if (CompareStringOrdinal(child.c_str(), static_cast<int>(parent.size()), parent.c_str(),
                             static_cast<int>(parent.size()), TRUE) != CSTR_EQUAL) {
        return false;
    }
    return parent.back() == L'\\' || child[parent.size()] == L'\\';
}

std::wstring remap_path(const std::wstring& path, const std::wstring& old_prefix,
                        const std::wstring& new_prefix) {
    if (path.empty() || old_prefix.empty() || new_prefix.empty()) {
        return path;
    }
    if (paths_equal(path, old_prefix)) {
        return new_prefix;
    }
    if (!path_is_within(path, old_prefix)) {
        return path;
    }

    std::wstring_view tail(path);
    tail.remove_prefix(old_prefix.size());
    while (!tail.empty() && (tail.front() == L'\\' || tail.front() == L'/')) {
        tail.remove_prefix(1);
    }
    if (tail.empty()) {
        return new_prefix;
    }
    return join_path(new_prefix, tail);
}

std::wstring volume_root_for_path(const std::wstring& canonical_path) {
    if (canonical_path.empty()) {
        return {};
    }
    const std::size_t length = root_length(canonical_path);
    if (length == 0) {
        return {};
    }
    std::wstring root = canonical_path.substr(0, length);
    if (!root.empty() && root.back() != L'\\') {
        root.push_back(L'\\');
    }
    return root;
}

std::vector<BreadcrumbSegment> breadcrumb_segments(const std::wstring& canonical_path) {
    std::vector<BreadcrumbSegment> result;
    if (canonical_path.empty()) {
        return result;
    }

    std::wstring path = canonical_path;
    while (path.size() > 1 && path.back() == L'\\' && !is_root_path(path)) {
        path.pop_back();
    }

    const std::size_t root = root_length(path);
    if (root == 0) {
        result.push_back({ path, path });
        return result;
    }

    std::wstring root_text = path.substr(0, root);
    if (root_text.size() > 1 && root_text.back() == L'\\') {
        root_text.pop_back();
    }
    result.push_back({ root_text, path.substr(0, root) });

    std::size_t position = root;
    while (position < path.size()) {
        while (position < path.size() && path[position] == L'\\') {
            ++position;
        }
        if (position >= path.size()) {
            break;
        }
        const std::size_t next = path.find(L'\\', position);
        const std::size_t end = next == std::wstring::npos ? path.size() : next;
        BreadcrumbSegment segment;
        segment.label = path.substr(position, end - position);
        segment.path = path.substr(0, end);
        result.push_back(std::move(segment));
        position = end;
    }
    return result;
}

} // namespace uf::core
