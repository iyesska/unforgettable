#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace uf::platform {

/// Removes entries from a ZIP archive by rewriting it. Names are archive-internal
/// paths with either separator; removing a folder also removes everything below
/// it. The rewrite goes to a temporary file in the same folder and replaces the
/// original only after the new archive has been written. ZIP64 archives are
/// supported, but multi-disk archives are rejected because their offsets can't
/// be rebuilt safely here.
HRESULT remove_zip_entries(const std::wstring& archive_path,
                           const std::vector<std::wstring>& names);

/// Replaces the contents of one entry with a real file, storing it uncompressed.
/// The replacement must be smaller than 4 GB. Same rewrite guarantees as
/// remove_zip_entries.
HRESULT replace_zip_entry(const std::wstring& archive_path, const std::wstring& name,
                          const std::wstring& source_file);

/// Renames one entry, or a folder and everything below it, by rewriting the
/// archive headers without recompressing data. Same rewrite guarantees as
/// remove_zip_entries.
HRESULT rename_zip_entry(const std::wstring& archive_path, const std::wstring& old_name,
                         const std::wstring& new_name);

/// Creates an empty, valid ZIP archive. Fails if the file already exists.
HRESULT create_empty_zip(const std::wstring& archive_path);

/// Adds one file or empty folder to an existing archive, preserving every other
/// entry. `source_file` may be empty for an empty file. The name is stored
/// UTF-8 and folders get a trailing slash.
HRESULT add_zip_entry(const std::wstring& archive_path, const std::wstring& name,
                      const std::wstring& source_file, bool directory);

} // namespace uf::platform
