#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace uf::core {

struct BreadcrumbSegment {
    std::wstring label;
    std::wstring path;
};

/// Trim whitespace and a matching pair of surrounding quotes, expand environment
/// variables, normalize separators and resolve the path to an absolute path.
/// A relative input is resolved against `base` when it is provided, otherwise
/// against the process working directory. The result never keeps a trailing
/// separator except at a filesystem root.
std::wstring normalize_path(std::wstring_view input, std::wstring_view base = {});

/// The folder and leaf prefix an address-bar completion request applies to.
/// `directory` is canonical; `prefix` is empty when the typed path ends with a
/// separator and the caller should offer the folder's children.
struct PathCompletionQuery {
    std::wstring directory;
    std::wstring prefix;
};

/// Splits a partially typed path into the folder to enumerate and the leaf
/// prefix to match. Quotes, environment variables, forward slashes and relative
/// input are resolved against `base` exactly like normalize_path.
[[nodiscard]] PathCompletionQuery completion_query(std::wstring_view input,
                                                   std::wstring_view base = {});

/// Convert a canonical path to the extended-length form used for filesystem APIs.
std::wstring to_extended_path(const std::wstring& canonical_path);

/// Parent of a canonical path. Returns the path itself for a filesystem root.
std::wstring parent_path(const std::wstring& canonical_path);

std::wstring join_path(const std::wstring& base, std::wstring_view child);

/// Quote a path as a single Windows command-line argument. Trailing
/// separators are doubled so a drive or share root cannot escape the quote.
std::wstring quote_path_argument(std::wstring_view path);

std::wstring file_name(const std::wstring& path);

bool is_root_path(const std::wstring& path);

/// Case-insensitive comparison after trimming a trailing separator.
bool paths_equal(const std::wstring& left, const std::wstring& right);

/// Whether `child` is strictly inside `parent`. Both paths are expected to be
/// canonical, as returned by normalize_path.
bool path_is_within(const std::wstring& child, const std::wstring& parent);

/// Rewrites a canonical path after `old_prefix` was renamed to `new_prefix`.
/// The path is returned unchanged unless it is `old_prefix` itself or a
/// descendant of it, so unrelated paths keep their exact spelling.
std::wstring remap_path(const std::wstring& path, const std::wstring& old_prefix,
                        const std::wstring& new_prefix);

/// Root of the volume containing the path, with a trailing separator.
std::wstring volume_root_for_path(const std::wstring& canonical_path);

/// Clickable breadcrumb pieces; the first piece is the volume root.
std::vector<BreadcrumbSegment> breadcrumb_segments(const std::wstring& canonical_path);

} // namespace uf::core
