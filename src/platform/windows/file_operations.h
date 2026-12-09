#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace uf::platform {

/// Posted to the owner window when an asynchronous shell operation finishes.
/// wParam holds the operation id and lParam the final HRESULT.
inline constexpr UINT kFileOperationFinishedMessage = WM_APP + 21;

enum class FileOperationKind { Copy, Move, Delete };

bool copy_items(HWND owner, const std::vector<std::wstring>& paths,
                const std::wstring& destination, UINT_PTR operation_id, std::wstring& error);

bool move_items(HWND owner, const std::vector<std::wstring>& paths,
                const std::wstring& destination, UINT_PTR operation_id, std::wstring& error);

bool delete_items(HWND owner, const std::vector<std::wstring>& paths, bool permanent,
                  UINT_PTR operation_id, std::wstring& error);

/// Extracts the direct children of a ZIP archive into an existing folder through
/// the Windows shell namespace. Runs detached with the native progress UI.
bool extract_archive(HWND owner, const std::wstring& archive, const std::wstring& destination,
                     UINT_PTR operation_id, std::wstring& error);

/// Extracts specific items inside a ZIP archive into an existing real folder.
/// Runs detached with the native progress UI.
bool extract_archive_items(HWND owner, const std::vector<std::wstring>& items,
                           const std::wstring& destination, UINT_PTR operation_id,
                           std::wstring& error);

/// Extracts archive items synchronously into a new temporary folder and returns
/// its path, or an empty string on failure. Used to give OLE drags real files.
/// Blocks while the shell copies and may show the native progress window.
std::wstring extract_archive_items_for_drag(HWND owner,
                                            const std::vector<std::wstring>& items,
                                            std::wstring& error);

/// Copies real filesystem items into a folder inside a ZIP archive. Existing
/// names are rejected. Runs detached and posts kFileOperationFinishedMessage.
bool paste_into_archive(HWND owner, const std::wstring& virtual_folder,
                        const std::vector<std::wstring>& paths, UINT_PTR operation_id,
                        std::wstring& error);

/// Creates a new ZIP archive from real filesystem items. The destination must
/// not exist. Runs detached and posts kFileOperationFinishedMessage.
bool compress_items(HWND owner, const std::vector<std::wstring>& paths,
                    const std::wstring& archive_path, UINT_PTR operation_id,
                    std::wstring& error);

/// Compresses items stored in an archive into a new ZIP added to the same
/// archive folder. `archive_name` must not exist in that folder. Runs detached
/// and posts kFileOperationFinishedMessage.
bool compress_archive_items(HWND owner, const std::wstring& virtual_folder,
                            const std::vector<std::wstring>& items,
                            const std::wstring& archive_name, UINT_PTR operation_id,
                            std::wstring& error);

/// Creates an empty folder or text file inside an archive folder, including
/// nested archives. Runs detached and posts kFileOperationFinishedMessage.
bool create_archive_item(HWND owner, const std::wstring& virtual_folder,
                         const std::wstring& name, bool directory, UINT_PTR operation_id,
                         std::wstring& error);

/// Renames an item inside a ZIP archive, including items and folders stored in
/// nested archives. Runs detached and posts kFileOperationFinishedMessage.
bool rename_archive_entry(HWND owner, const std::wstring& virtual_path,
                          const std::wstring& new_name, UINT_PTR operation_id,
                          std::wstring& error);

/// Posted when the temporary copy of an archived file has been extracted and
/// opened. wParam holds the edit id and lParam the HRESULT.
inline constexpr UINT kArchiveEditOpenedMessage = WM_APP + 22;

/// Posted after an edited temporary copy has been written back into its archive.
/// wParam holds the edit id and lParam the HRESULT.
inline constexpr UINT kArchiveEditSavedMessage = WM_APP + 23;

/// Extracts one archived file to a private temporary folder, opens it with its
/// default application and writes later changes back into the archive, including
/// nested archives. Runs detached and posts kArchiveEditOpenedMessage and then
/// kArchiveEditSavedMessage for every saved edit.
bool open_archive_entry_for_edit(HWND owner, const std::wstring& virtual_path,
                                 UINT_PTR edit_id, std::wstring& error);

/// Renames a single item inside its current folder. This is a metadata-only
/// operation and completes before returning.
bool rename_item(const std::wstring& path, const std::wstring& new_name, std::wstring& error);

/// Deletes edit and drag folders under `<temporary_root>\\Unforgettable` whose
/// owning Unforgettable process is no longer running. Call at startup.
void cleanup_stale_temporary_folders(const std::wstring& temporary_root);

} // namespace uf::platform
