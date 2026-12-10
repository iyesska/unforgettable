#pragma once

#include "core/filesystem/directory_size.h"
#include "core/filesystem/file_entry.h"
#include "core/filesystem/search.h"

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace uf::platform {

/// A path that resolves inside a ZIP archive. The archive is a real file on
/// disk; `internal` is the backslash-separated path kept inside it and is empty
/// at the archive root.
struct ArchiveLocation {
    std::wstring archive;
    std::wstring internal;

    [[nodiscard]] bool valid() const noexcept {
        return !archive.empty();
    }
};

/// Finds the outermost ZIP file that contains `path`. Paths that merely look
/// like archives but point at real directories are treated as normal folders.
ArchiveLocation locate_archive(const std::wstring& path);

/// True when `path` names a ZIP file rather than a folder or an entry inside
/// one. Real archive files and archives stored inside another archive both
/// count; the result does not prove that the archive can be read.
bool is_zip_archive_path(const std::wstring& path);

/// True when `path` points inside an archive that is itself stored in another
/// archive, where the Windows shell namespace can't address entries directly.
bool is_nested_archive_path(const std::wstring& path);

/// Enumerates a folder inside a ZIP archive, including archives nested inside
/// other archives. Blocking; call from a worker thread. Returns false and fills
/// `error` when the archive or the internal folder can't be read.
bool enumerate_archive(const std::wstring& virtual_path, std::vector<core::FileEntry>& entries,
                       std::wstring& error,
                       const std::function<bool()>& is_canceled = {});

/// Recursively totals a folder inside a ZIP archive, including archives nested
/// inside other archives. Blocking; call from a worker thread. Reparse points
/// do not exist inside an archive, so every folder is followed.
[[nodiscard]] core::DirectorySize calculate_archive_directory_size(
    const std::wstring& virtual_root,
    const std::function<bool()>& is_canceled = {});

/// Reads up to `max_bytes` of a file inside a ZIP archive, including nested
/// archives. Blocking; call from a worker thread. Returns false when the entry
/// can't be opened, is empty, or is larger than `max_bytes`.
bool read_archive_bytes(const std::wstring& virtual_path, std::size_t max_bytes,
                        std::vector<std::uint8_t>& bytes);

/// Recursively searches a folder inside a ZIP archive. Matches are returned with
/// their path relative to `virtual_root` in `name`, exactly like the filesystem
/// search, so callers can join them back to the archive root. Blocking; call
/// from a worker thread with COM initialized.
core::SearchResult SearchArchiveTree(const std::wstring& virtual_root, const std::wstring& query,
                                     const core::SearchOptions& options,
                                     const std::function<bool()>& is_canceled = {});

/// Copies real filesystem items into a folder inside a ZIP archive through the
/// shell automation namespace. Existing names are rejected before anything is
/// copied. Blocking; call from a worker thread with COM initialized. Returns
/// S_OK or a failure HRESULT suitable for format_hresult.
HRESULT copy_into_archive(const std::wstring& virtual_folder,
                          const std::vector<std::wstring>& paths);

/// Extracts items stored inside a nested archive to a real folder. Folders are
/// extracted recursively and existing destination items are rejected. Blocking;
/// call from a worker thread.
HRESULT extract_nested_archive_items(const std::vector<std::wstring>& items,
                                     const std::wstring& destination, std::wstring& error);

/// Extracts every entry of an archive that is itself stored inside another
/// archive into a real folder. Blocking; call from a worker thread.
HRESULT extract_nested_archive(const std::wstring& archive, const std::wstring& destination,
                               std::wstring& error);

/// Renames one item, including items and folders stored in nested archives, by
/// rewriting the archive chain. Blocking; call from a worker thread.
HRESULT archive_rename_item(const std::wstring& virtual_path, const std::wstring& new_name,
                            std::wstring& error);

/// Deletes items, including items stored in nested archives, by rewriting the
/// archive chain. Archive deletions are permanent. Blocking; call from a worker
/// thread.
HRESULT archive_delete_items(const std::vector<std::wstring>& paths, std::wstring& error);

/// Copies real filesystem items into an archive folder, including folders stored
/// in nested archives. Blocking; call from a worker thread with COM initialized.
HRESULT archive_paste_items(const std::wstring& virtual_folder,
                            const std::vector<std::wstring>& paths, std::wstring& error);

/// Replaces the contents of one file inside an archive with a real file on disk,
/// including files stored in nested archives. Blocking; call from a worker
/// thread.
HRESULT archive_update_item_content(const std::wstring& virtual_path,
                                    const std::wstring& source_file, std::wstring& error);

/// Creates an empty folder or text file inside an archive folder, including
/// nested archives. Blocking; call from a worker thread with COM initialized.
HRESULT archive_create_item(const std::wstring& virtual_folder, const std::wstring& name,
                            bool directory, std::wstring& error);

/// Creates a new ZIP archive from real filesystem items and copies them into it.
/// The archive must not exist yet. Blocking; call from a worker thread with COM
/// initialized.
HRESULT create_zip_from_items(const std::wstring& archive_path,
                              const std::vector<std::wstring>& paths, std::wstring& error);

/// Compresses items stored in an archive into a new ZIP added to the same
/// archive folder. The name must not exist yet. Blocking; call from a worker
/// thread with COM initialized.
HRESULT archive_compress_items(const std::wstring& virtual_folder,
                               const std::vector<std::wstring>& items,
                               const std::wstring& archive_name, std::wstring& error);

} // namespace uf::platform
