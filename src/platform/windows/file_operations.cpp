#include "platform/windows/file_operations.h"

#include "core/filesystem/file_name.h"
#include "core/filesystem/path_utils.h"
#include "core/text/localization.h"
#include "platform/windows/archive.h"
#include "platform/windows/shell_actions.h"
#include "platform/windows/win32_error.h"
#include "platform/windows/zip_archive.h"

#include <shobjidl.h>
#include <shlguid.h>
#include <shellapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <new>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace uf::platform {
namespace {

using Microsoft::WRL::ComPtr;

struct OperationState {
    HRESULT result = S_OK;
};

class OperationSink final : public IFileOperationProgressSink {
public:
    explicit OperationSink(std::shared_ptr<OperationState> state) : state_(std::move(state)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
        if (object == nullptr) {
            return E_POINTER;
        }
        if (riid == IID_IUnknown || riid == IID_IFileOperationProgressSink) {
            *object = static_cast<IFileOperationProgressSink*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return ++references_;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = --references_;
        if (remaining == 0) {
            delete this;
        }
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE StartOperations() override {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE FinishOperations(HRESULT result) override {
        state_->result = FAILED(result) ? result : first_error_;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE PreRenameItem(DWORD, IShellItem*, LPCWSTR) override {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE PostRenameItem(DWORD, IShellItem*, LPCWSTR, HRESULT result,
                                             IShellItem*) override {
        return Track(result);
    }
    HRESULT STDMETHODCALLTYPE PreMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE PostMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR,
                                           HRESULT result, IShellItem*) override {
        return Track(result);
    }
    HRESULT STDMETHODCALLTYPE PreCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE PostCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR,
                                           HRESULT result, IShellItem*) override {
        return Track(result);
    }
    HRESULT STDMETHODCALLTYPE PreDeleteItem(DWORD, IShellItem*) override {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE PostDeleteItem(DWORD, IShellItem*, HRESULT result,
                                             IShellItem*) override {
        return Track(result);
    }
    HRESULT STDMETHODCALLTYPE PreNewItem(DWORD, IShellItem*, LPCWSTR) override {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE PostNewItem(DWORD, IShellItem*, LPCWSTR, LPCWSTR, DWORD,
                                          HRESULT result, IShellItem*) override {
        return Track(result);
    }
    HRESULT STDMETHODCALLTYPE UpdateProgress(UINT, UINT) override {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ResetTimer() override {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE PauseTimer() override {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ResumeTimer() override {
        return S_OK;
    }

private:
    ~OperationSink() = default;

    HRESULT Track(HRESULT result) {
        if (FAILED(result) && first_error_ == S_OK) {
            first_error_ = result;
        }
        return S_OK;
    }

    std::atomic<ULONG> references_{ 1 };
    std::shared_ptr<OperationState> state_;
    HRESULT first_error_ = S_OK;
};

HRESULT create_operation(HWND owner, DWORD flags, const std::shared_ptr<OperationState>& state,
                         ComPtr<IFileOperation>& operation) {
    HRESULT result =
        CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL,
                         IID_PPV_ARGS(operation.GetAddressOf()));
    if (SUCCEEDED(result)) {
        result = operation->SetOwnerWindow(owner);
    }
    if (SUCCEEDED(result)) {
        result = operation->SetOperationFlags(flags);
    }
    if (SUCCEEDED(result)) {
        auto* sink = new (std::nothrow) OperationSink(state);
        if (sink == nullptr) {
            return E_OUTOFMEMORY;
        }
        DWORD cookie = 0;
        result = operation->Advise(sink, &cookie);
        sink->Release(); // the operation holds its own reference
    }
    return result;
}

HRESULT add_items(IFileOperation* operation, const std::vector<std::wstring>& paths,
                  const std::wstring* destination, FileOperationKind kind) {
    ComPtr<IShellItem> destination_item;
    if (destination != nullptr) {
        const HRESULT created = SHCreateItemFromParsingName(
            destination->c_str(), nullptr, IID_PPV_ARGS(destination_item.GetAddressOf()));
        if (FAILED(created)) {
            return created;
        }
    }

    std::vector<std::wstring> planned_names;
    const auto same_name = [](const std::wstring& left, const std::wstring& right) {
        return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL;
    };
    const auto unique_copy_name = [&](const std::wstring& directory, const std::wstring& name,
                                      bool is_directory) -> std::wstring {
        std::wstring stem = name;
        std::wstring extension;
        const std::size_t dot = name.rfind(L'.');
        if (!is_directory && dot != std::wstring::npos && dot > 0) {
            stem = name.substr(0, dot);
            extension = name.substr(dot);
        }

        const auto exists = [&](const std::wstring& candidate) {
            for (const std::wstring& planned : planned_names) {
                if (same_name(planned, candidate)) {
                    return true;
                }
            }
            return GetFileAttributesW(
                       core::to_extended_path(core::join_path(directory, candidate)).c_str()) !=
                   INVALID_FILE_ATTRIBUTES;
        };

        std::wstring candidate = core::tr(L"{} - Copy", { stem }) + extension;
        int suffix = 2;
        while (exists(candidate)) {
            candidate = core::tr(L"{} - Copy ({})", { stem, std::to_wstring(suffix) }) + extension;
            ++suffix;
        }
        planned_names.push_back(candidate);
        return candidate;
    };

    for (const std::wstring& path : paths) {
        ComPtr<IShellItem> item;
        const HRESULT created =
            SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(item.GetAddressOf()));
        if (FAILED(created)) {
            return created;
        }

        LPCWSTR new_name = nullptr;
        std::wstring generated_name;
        HRESULT queued = E_FAIL;
        switch (kind) {
        case FileOperationKind::Copy:
            if (destination != nullptr &&
                core::paths_equal(core::parent_path(path), *destination)) {
                const DWORD attributes =
                    GetFileAttributesW(core::to_extended_path(path).c_str());
                const bool is_directory =
                    attributes != INVALID_FILE_ATTRIBUTES &&
                    (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                generated_name =
                    unique_copy_name(*destination, core::file_name(path), is_directory);
                new_name = generated_name.c_str();
            }
            queued = operation->CopyItem(item.Get(), destination_item.Get(), new_name, nullptr);
            break;
        case FileOperationKind::Move:
            queued = operation->MoveItem(item.Get(), destination_item.Get(), nullptr, nullptr);
            break;
        case FileOperationKind::Delete:
            queued = operation->DeleteItem(item.Get(), nullptr);
            break;
        }
        if (FAILED(queued)) {
            return queued;
        }
    }
    return S_OK;
}

struct OperationRequest {
    HWND owner = nullptr;
    std::vector<std::wstring> paths;
    std::wstring destination;
    FileOperationKind kind = FileOperationKind::Copy;
    DWORD flags = 0;
    UINT_PTR operation_id = 0;
};

HRESULT run_operation(OperationRequest request) {
    const HRESULT initialized =
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(initialized)) {
        return initialized;
    }

    auto state = std::make_shared<OperationState>();
    ComPtr<IFileOperation> operation;
    HRESULT result = create_operation(request.owner, request.flags, state, operation);
    if (SUCCEEDED(result)) {
        const std::wstring* destination =
            request.kind == FileOperationKind::Delete ? nullptr : &request.destination;
        result = add_items(operation.Get(), request.paths, destination, request.kind);
    }
    if (SUCCEEDED(result)) {
        result = operation->PerformOperations();
    }
    if (SUCCEEDED(result) && FAILED(state->result)) {
        result = state->result;
    }

    PostMessageW(request.owner, kFileOperationFinishedMessage,
                 static_cast<WPARAM>(request.operation_id), static_cast<LPARAM>(result));
    CoUninitialize();
    return result;
}

bool start_operation(HWND owner, const std::vector<std::wstring>& paths,
                     const std::wstring& destination, FileOperationKind kind, DWORD flags,
                     UINT_PTR operation_id, std::wstring& error) {    if (paths.empty()) {
        error = core::tr(L"There are no items to process.");
        return false;
    }

    OperationRequest request;
    request.owner = owner;
    request.paths = paths;
    request.destination = destination;
    request.kind = kind;
    request.flags = flags;
    request.operation_id = operation_id;
    try {
        std::thread([request = std::move(request)]() mutable {
            run_operation(std::move(request));
        }).detach();
    } catch (const std::system_error&) {
        error = core::tr(L"The background operation could not be started.");
        return false;
    }
    return true;
}

struct ExtractRequest {
    HWND owner = nullptr;
    std::wstring archive;
    std::vector<std::wstring> items;
    std::wstring destination;
    UINT_PTR operation_id = 0;
};

HRESULT copy_shell_items(HWND owner, const std::vector<ComPtr<IShellItem>>& items,
                         const std::wstring& destination) {
    if (items.empty()) {
        return S_FALSE;
    }

    ComPtr<IShellItem> destination_item;
    HRESULT result = SHCreateItemFromParsingName(destination.c_str(), nullptr,
                                                 IID_PPV_ARGS(destination_item.GetAddressOf()));
    if (FAILED(result)) {
        return result;
    }

    auto state = std::make_shared<OperationState>();
    ComPtr<IFileOperation> operation;
    result = create_operation(owner, FOF_NOCONFIRMMKDIR, state, operation);
    for (std::size_t index = 0; SUCCEEDED(result) && index < items.size(); ++index) {
        result = operation->CopyItem(items[index].Get(), destination_item.Get(), nullptr, nullptr);
    }
    if (SUCCEEDED(result)) {
        result = operation->PerformOperations();
    }
    if (SUCCEEDED(result) && FAILED(state->result)) {
        result = state->result;
    }
    return result;
}

HRESULT run_extract(ExtractRequest request) {
    if (!request.archive.empty()) {
        const ArchiveLocation location = locate_archive(request.archive);
        if (location.valid() && !location.internal.empty()) {
            std::wstring error;
            const HRESULT result =
                extract_nested_archive(request.archive, request.destination, error);
            PostMessageW(request.owner, kFileOperationFinishedMessage,
                         static_cast<WPARAM>(request.operation_id),
                         static_cast<LPARAM>(result));
            return result;
        }
    } else if (std::any_of(request.items.begin(), request.items.end(),
                           [](const std::wstring& path) {
                               return is_nested_archive_path(path);
                           })) {
        std::wstring error;
        const HRESULT result =
            extract_nested_archive_items(request.items, request.destination, error);
        PostMessageW(request.owner, kFileOperationFinishedMessage,
                     static_cast<WPARAM>(request.operation_id),
                     static_cast<LPARAM>(result));
        return result;
    }

    HRESULT result =
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (SUCCEEDED(result)) {
        std::vector<ComPtr<IShellItem>> items;

        if (!request.archive.empty()) {
            ComPtr<IShellItem> archive;
            result = SHCreateItemFromParsingName(request.archive.c_str(), nullptr,
                                                 IID_PPV_ARGS(archive.GetAddressOf()));
            ComPtr<IEnumShellItems> children;
            if (SUCCEEDED(result)) {
                result = archive->BindToHandler(nullptr, BHID_EnumItems,
                                                IID_PPV_ARGS(children.GetAddressOf()));
            }
            while (SUCCEEDED(result)) {
                ComPtr<IShellItem> child;
                const HRESULT next = children->Next(1, child.GetAddressOf(), nullptr);
                if (next == S_FALSE) {
                    break;
                }
                if (FAILED(next)) {
                    result = next;
                    break;
                }
                if (child == nullptr) {
                    break;
                }
                items.push_back(std::move(child));
            }
        } else {
            items.reserve(request.items.size());
            for (const std::wstring& path : request.items) {
                ComPtr<IShellItem> item;
                result = SHCreateItemFromParsingName(path.c_str(), nullptr,
                                                     IID_PPV_ARGS(item.GetAddressOf()));
                if (FAILED(result)) {
                    break;
                }
                items.push_back(std::move(item));
            }
        }

        if (SUCCEEDED(result)) {
            result = copy_shell_items(request.owner, items, request.destination);
        }
        CoUninitialize();
    }

    PostMessageW(request.owner, kFileOperationFinishedMessage,
                 static_cast<WPARAM>(request.operation_id), static_cast<LPARAM>(result));
    return result;
}

bool start_extract(ExtractRequest request, std::wstring& error) {
    try {
        std::thread([request = std::move(request)]() mutable {
            run_extract(std::move(request));
        }).detach();
    } catch (const std::system_error&) {
        error = core::tr(L"The background operation could not be started.");
        return false;
    }
    return true;
}

struct ArchiveCopyRequest {
    HWND owner = nullptr;
    std::wstring folder;
    std::vector<std::wstring> paths;
    UINT_PTR operation_id = 0;
};

HRESULT run_archive_copy(ArchiveCopyRequest request) {
    HRESULT result =
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (SUCCEEDED(result)) {
        std::wstring error;
        result = archive_paste_items(request.folder, request.paths, error);
        CoUninitialize();
    }

    PostMessageW(request.owner, kFileOperationFinishedMessage,
                 static_cast<WPARAM>(request.operation_id), static_cast<LPARAM>(result));
    return result;
}

struct CompressRequest {
    HWND owner = nullptr;
    std::wstring archive;
    std::vector<std::wstring> paths;
    UINT_PTR operation_id = 0;
};

HRESULT run_compress(CompressRequest request) {
    HRESULT result =
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (SUCCEEDED(result)) {
        std::wstring error;
        result = create_zip_from_items(request.archive, request.paths, error);
        CoUninitialize();
    }

    PostMessageW(request.owner, kFileOperationFinishedMessage,
                 static_cast<WPARAM>(request.operation_id), static_cast<LPARAM>(result));
    return result;
}

struct CompressArchiveRequest {
    HWND owner = nullptr;
    std::wstring folder;
    std::vector<std::wstring> items;
    std::wstring name;
    UINT_PTR operation_id = 0;
};

HRESULT run_compress_archive_items(CompressArchiveRequest request) {
    HRESULT result =
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (SUCCEEDED(result)) {
        std::wstring error;
        result = archive_compress_items(request.folder, request.items, request.name, error);
        CoUninitialize();
    }

    PostMessageW(request.owner, kFileOperationFinishedMessage,
                 static_cast<WPARAM>(request.operation_id), static_cast<LPARAM>(result));
    return result;
}

struct CreateArchiveItemRequest {
    HWND owner = nullptr;
    std::wstring folder;
    std::wstring name;
    bool directory = false;
    UINT_PTR operation_id = 0;
};

HRESULT run_create_archive_item(CreateArchiveItemRequest request) {
    HRESULT result =
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (SUCCEEDED(result)) {
        std::wstring error;
        result = archive_create_item(request.folder, request.name, request.directory, error);
        CoUninitialize();
    }
    PostMessageW(request.owner, kFileOperationFinishedMessage,
                 static_cast<WPARAM>(request.operation_id), static_cast<LPARAM>(result));
    return result;
}

struct ArchiveEditRequest {
    HWND owner = nullptr;
    std::wstring virtual_path;
    UINT_PTR edit_id = 0;
};

struct FileStamp {
    std::uint64_t size = 0;
    std::uint64_t write_ticks = 0;
    bool valid = false;
};

std::atomic<std::uint64_t> g_edit_counter{0};

std::wstring make_edit_directory() {
    std::error_code code;
    std::filesystem::path directory = std::filesystem::temp_directory_path(code);
    if (code) {
        return {};
    }
    directory /= L"Unforgettable";
    directory /= L"edit-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                 std::to_wstring(GetTickCount64()) + L"-" +
                 std::to_wstring(g_edit_counter.fetch_add(1));
    std::filesystem::create_directories(directory, code);
    if (code) {
        return {};
    }
    return directory.wstring();
}

FileStamp file_stamp(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (GetFileAttributesExW(core::to_extended_path(path).c_str(), GetFileExInfoStandard,
                             &data) == FALSE) {
        return {};
    }
    ULARGE_INTEGER size{};
    size.LowPart = data.nFileSizeLow;
    size.HighPart = data.nFileSizeHigh;
    ULARGE_INTEGER write{};
    write.LowPart = data.ftLastWriteTime.dwLowDateTime;
    write.HighPart = data.ftLastWriteTime.dwHighDateTime;
    return { size.QuadPart, write.QuadPart, true };
}

/// Watches the temporary copy while the user edits it and writes each stable
/// change back into the archive. The loop ends when the temporary file stays
/// removed; the process itself owns the thread. Editors that save by replacing
/// the file are tolerated, and transient write failures are retried.
void watch_archive_edit(const ArchiveEditRequest& request, const std::wstring& file,
                        const std::wstring& directory, FileStamp baseline) {
    int missing_polls = 0;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        const FileStamp current = file_stamp(file);
        if (!current.valid) {
            // An atomic save can briefly remove the file; only stop once it has
            // been gone long enough that the user must have deleted it.
            if (++missing_polls >= 50) {
                break;
            }
            continue;
        }
        missing_polls = 0;
        if (current.size == baseline.size && current.write_ticks == baseline.write_ticks) {
            continue;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        const FileStamp stable = file_stamp(file);
        if (!stable.valid || stable.size != current.size ||
            stable.write_ticks != current.write_ticks) {
            continue;
        }

        HRESULT saved = E_FAIL;
        std::wstring save_error;
        for (int attempt = 0; attempt < 3; ++attempt) {
            if (attempt > 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(400));
            }
            saved = archive_update_item_content(request.virtual_path, file, save_error);
            if (SUCCEEDED(saved)) {
                break;
            }
        }
        PostMessageW(request.owner, kArchiveEditSavedMessage,
                     static_cast<WPARAM>(request.edit_id), static_cast<LPARAM>(saved));
        baseline = stable;
    }

    std::error_code code;
    std::filesystem::remove_all(directory, code);
}

HRESULT run_archive_edit(ArchiveEditRequest request) {
    const HRESULT com =
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const std::wstring directory = make_edit_directory();
    if (directory.empty()) {
        if (SUCCEEDED(com)) {
            CoUninitialize();
        }
        PostMessageW(request.owner, kArchiveEditOpenedMessage,
                     static_cast<WPARAM>(request.edit_id),
                     static_cast<LPARAM>(HRESULT_FROM_WIN32(ERROR_CANNOT_MAKE)));
        return HRESULT_FROM_WIN32(ERROR_CANNOT_MAKE);
    }

    std::wstring error;
    HRESULT result = extract_nested_archive_items({ request.virtual_path }, directory, error);
    const std::wstring file = core::join_path(directory, core::file_name(request.virtual_path));
    if (SUCCEEDED(result) &&
        GetFileAttributesW(core::to_extended_path(file).c_str()) == INVALID_FILE_ATTRIBUTES) {
        result = HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }

    FileStamp baseline;
    if (SUCCEEDED(result)) {
        baseline = file_stamp(file);
        if (!baseline.valid) {
            result = HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        }
    }
    if (SUCCEEDED(result) && !shell_open(file)) {
        result = E_FAIL;
    }
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }

    if (FAILED(result)) {
        std::error_code code;
        std::filesystem::remove_all(directory, code);
        PostMessageW(request.owner, kArchiveEditOpenedMessage,
                     static_cast<WPARAM>(request.edit_id), static_cast<LPARAM>(result));
        return result;
    }

    PostMessageW(request.owner, kArchiveEditOpenedMessage,
                 static_cast<WPARAM>(request.edit_id), static_cast<LPARAM>(S_OK));
    watch_archive_edit(request, file, directory, baseline);
    return S_OK;
}

HRESULT rename_archive_sync(const std::wstring& virtual_path, const std::wstring& new_name,
                            std::wstring& error) {
    return archive_rename_item(virtual_path, new_name, error);
}

struct ArchiveRenameRequest {
    HWND owner = nullptr;
    std::wstring path;
    std::wstring new_name;
    UINT_PTR operation_id = 0;
};

HRESULT run_archive_rename(ArchiveRenameRequest request) {
    HRESULT result =
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (SUCCEEDED(result)) {
        std::wstring error;
        result = rename_archive_sync(request.path, request.new_name, error);
        CoUninitialize();
    }

    PostMessageW(request.owner, kFileOperationFinishedMessage,
                 static_cast<WPARAM>(request.operation_id), static_cast<LPARAM>(result));
    return result;
}

struct ArchiveDeleteRequest {
    HWND owner = nullptr;
    std::vector<std::wstring> paths;
    UINT_PTR operation_id = 0;
};

HRESULT delete_archive_sync(const std::vector<std::wstring>& paths) {
    std::wstring error;
    return archive_delete_items(paths, error);
}

HRESULT run_archive_delete(ArchiveDeleteRequest request) {
    const HRESULT result = delete_archive_sync(request.paths);
    PostMessageW(request.owner, kFileOperationFinishedMessage,
                 static_cast<WPARAM>(request.operation_id), static_cast<LPARAM>(result));
    return result;
}

bool delete_archive_entries(HWND owner, const std::vector<std::wstring>& paths,
                            UINT_PTR operation_id, std::wstring& error) {
    if (paths.empty()) {
        error = core::tr(L"There are no items to process.");
        return false;
    }

    ArchiveDeleteRequest request;
    request.owner = owner;
    request.paths = paths;
    request.operation_id = operation_id;
    try {
        std::thread([request = std::move(request)]() mutable {
            run_archive_delete(std::move(request));
        }).detach();
    } catch (const std::system_error&) {
        error = core::tr(L"The background operation could not be started.");
        return false;
    }
    return true;
}

bool parse_process_id(std::wstring_view text, DWORD& pid) {
    if (text.empty() || text.size() > 10) {
        return false;
    }
    unsigned long long value = 0;
    for (const wchar_t character : text) {
        if (character < L'0' || character > L'9') {
            return false;
        }
        value = value * 10 + static_cast<unsigned long long>(character - L'0');
        if (value > 0xFFFFFFFFULL) {
            return false;
        }
    }
    if (value == 0) {
        return false;
    }
    pid = static_cast<DWORD>(value);
    return true;
}

bool process_is_running(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process != nullptr) {
        CloseHandle(process);
        return true;
    }
    return GetLastError() != ERROR_INVALID_PARAMETER;
}

} // namespace

bool paste_into_archive(HWND owner, const std::wstring& virtual_folder,
                        const std::vector<std::wstring>& paths, UINT_PTR operation_id,
                        std::wstring& error) {
    if (virtual_folder.empty()) {
        error = core::tr(L"The archive path is empty.");
        return false;
    }
    if (paths.empty()) {
        error = core::tr(L"There are no items to process.");
        return false;
    }

    ArchiveCopyRequest request;
    request.owner = owner;
    request.folder = virtual_folder;
    request.paths = paths;
    request.operation_id = operation_id;
    try {
        std::thread([request = std::move(request)]() mutable {
            run_archive_copy(std::move(request));
        }).detach();
    } catch (const std::system_error&) {
        error = core::tr(L"The background operation could not be started.");
        return false;
    }
    return true;
}

bool compress_items(HWND owner, const std::vector<std::wstring>& paths,
                    const std::wstring& archive_path, UINT_PTR operation_id,
                    std::wstring& error) {
    if (archive_path.empty() || paths.empty()) {
        error = core::tr(L"There are no items to process.");
        return false;
    }

    CompressRequest request;
    request.owner = owner;
    request.archive = archive_path;
    request.paths = paths;
    request.operation_id = operation_id;
    try {
        std::thread([request = std::move(request)]() mutable {
            run_compress(std::move(request));
        }).detach();
    } catch (const std::system_error&) {
        error = core::tr(L"The background operation could not be started.");
        return false;
    }
    return true;
}

bool compress_archive_items(HWND owner, const std::wstring& virtual_folder,
                            const std::vector<std::wstring>& items,
                            const std::wstring& archive_name, UINT_PTR operation_id,
                            std::wstring& error) {
    if (virtual_folder.empty() || items.empty() || archive_name.empty()) {
        error = core::tr(L"There are no items to process.");
        return false;
    }

    CompressArchiveRequest request;
    request.owner = owner;
    request.folder = virtual_folder;
    request.items = items;
    request.name = archive_name;
    request.operation_id = operation_id;
    try {
        std::thread([request = std::move(request)]() mutable {
            run_compress_archive_items(std::move(request));
        }).detach();
    } catch (const std::system_error&) {
        error = core::tr(L"The background operation could not be started.");
        return false;
    }
    return true;
}

bool create_archive_item(HWND owner, const std::wstring& virtual_folder,
                         const std::wstring& name, bool directory, UINT_PTR operation_id,
                         std::wstring& error) {
    if (virtual_folder.empty() || name.empty()) {
        error = core::tr(L"The item could not be created.");
        return false;
    }

    CreateArchiveItemRequest request;
    request.owner = owner;
    request.folder = virtual_folder;
    request.name = name;
    request.directory = directory;
    request.operation_id = operation_id;
    try {
        std::thread([request = std::move(request)]() mutable {
            run_create_archive_item(std::move(request));
        }).detach();
    } catch (const std::system_error&) {
        error = core::tr(L"The background operation could not be started.");
        return false;
    }
    return true;
}

bool open_archive_entry_for_edit(HWND owner, const std::wstring& virtual_path,
                                 UINT_PTR edit_id, std::wstring& error) {    if (virtual_path.empty()) {
        error = core::tr(L"The item could not be opened.");
        return false;
    }

    ArchiveEditRequest request;
    request.owner = owner;
    request.virtual_path = virtual_path;
    request.edit_id = edit_id;
    try {
        std::thread([request = std::move(request)]() mutable {
            run_archive_edit(std::move(request));
        }).detach();
    } catch (const std::system_error&) {
        error = core::tr(L"The background operation could not be started.");
        return false;
    }
    return true;
}

bool rename_archive_entry(HWND owner, const std::wstring& virtual_path,
                          const std::wstring& new_name, UINT_PTR operation_id,
                          std::wstring& error) {
    if (virtual_path.empty() || new_name.empty()) {
        error = core::tr(L"The item could not be renamed.");
        return false;
    }
    const core::FileNameError name_error = core::validate_file_name(new_name);
    if (name_error != core::FileNameError::None) {
        error = core::file_name_error_message(name_error);
        return false;
    }

    ArchiveRenameRequest request;
    request.owner = owner;
    request.path = virtual_path;
    request.new_name = new_name;
    request.operation_id = operation_id;
    try {
        std::thread([request = std::move(request)]() mutable {
            run_archive_rename(std::move(request));
        }).detach();
    } catch (const std::system_error&) {
        error = core::tr(L"The background operation could not be started.");
        return false;
    }
    return true;
}

bool copy_items(HWND owner, const std::vector<std::wstring>& paths,
                const std::wstring& destination, UINT_PTR operation_id, std::wstring& error) {
    return start_operation(owner, paths, destination, FileOperationKind::Copy,
                           FOF_ALLOWUNDO | FOF_WANTNUKEWARNING, operation_id, error);
}

bool move_items(HWND owner, const std::vector<std::wstring>& paths,
                const std::wstring& destination, UINT_PTR operation_id, std::wstring& error) {
    return start_operation(owner, paths, destination, FileOperationKind::Move,
                           FOF_ALLOWUNDO | FOF_WANTNUKEWARNING, operation_id, error);
}

bool delete_items(HWND owner, const std::vector<std::wstring>& paths, bool permanent,
                  UINT_PTR operation_id, std::wstring& error) {
    const auto in_archive = [](const std::wstring& path) {
        return locate_archive(path).valid();
    };
    if (std::any_of(paths.begin(), paths.end(), in_archive)) {
        if (!std::all_of(paths.begin(), paths.end(), in_archive)) {
            error = core::tr(L"Archive items have to be deleted on their own.");
            return false;
        }
        return delete_archive_entries(owner, paths, operation_id, error);
    }

    const DWORD flags = permanent ? FOF_NOCONFIRMATION
                                  : FOF_ALLOWUNDO | FOF_WANTNUKEWARNING | FOF_NOCONFIRMATION;
    return start_operation(owner, paths, {}, FileOperationKind::Delete, flags, operation_id,
                           error);
}

bool extract_archive(HWND owner, const std::wstring& archive, const std::wstring& destination,
                     UINT_PTR operation_id, std::wstring& error) {
    if (archive.empty() || destination.empty()) {
        error = core::tr(L"The archive or destination is missing.");
        return false;
    }
    if (GetFileAttributesW(core::to_extended_path(archive).c_str()) == INVALID_FILE_ATTRIBUTES) {
        const ArchiveLocation location = locate_archive(archive);
        if (!location.valid() || location.internal.empty()) {
            error = core::tr(L"The archive is no longer there.");
            return false;
        }
    }

    ExtractRequest request;
    request.owner = owner;
    request.archive = archive;
    request.destination = destination;
    request.operation_id = operation_id;
    return start_extract(std::move(request), error);
}

bool extract_archive_items(HWND owner, const std::vector<std::wstring>& items,
                           const std::wstring& destination, UINT_PTR operation_id,
                           std::wstring& error) {
    if (items.empty()) {
        error = core::tr(L"There are no items to extract.");
        return false;
    }
    if (destination.empty()) {
        error = core::tr(L"The destination folder is missing.");
        return false;
    }
    if (GetFileAttributesW(core::to_extended_path(destination).c_str()) ==
        INVALID_FILE_ATTRIBUTES) {
        error = core::tr(L"The destination folder is no longer there.");
        return false;
    }

    ExtractRequest request;
    request.owner = owner;
    request.items = items;
    request.destination = destination;
    request.operation_id = operation_id;
    return start_extract(std::move(request), error);
}

std::wstring extract_archive_items_for_drag(HWND owner,
                                            const std::vector<std::wstring>& items,
                                            std::wstring& error) {
    error.clear();
    if (items.empty()) {
        return {};
    }

    std::error_code code;
    std::filesystem::path directory = std::filesystem::temp_directory_path(code);
    if (code) {
        error = core::tr(L"The temporary folder could not be created.");
        return {};
    }
    static std::atomic<unsigned long> counter{ 0 };
    directory /= L"Unforgettable";
    directory /= L"drag-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                 std::to_wstring(GetTickCount64()) + L"-" +
                 std::to_wstring(++counter);
    std::filesystem::create_directories(directory, code);
    if (code) {
        error = core::tr(L"The temporary folder could not be created.");
        return {};
    }

    const bool nested = std::any_of(items.begin(), items.end(),
                                    [](const std::wstring& path) {
                                        return is_nested_archive_path(path);
                                    });
    if (nested) {
        std::wstring extract_error;
        const HRESULT result =
            extract_nested_archive_items(items, directory.wstring(), extract_error);
        if (FAILED(result)) {
            std::error_code remove_error;
            std::filesystem::remove_all(directory, remove_error);
            error = extract_error.empty() ? core::tr(L"The items could not be prepared for dragging.")
                                          : std::move(extract_error);
            return {};
        }
        return directory.wstring();
    }

    std::vector<ComPtr<IShellItem>> shell_items;
    shell_items.reserve(items.size());
    HRESULT result = S_OK;
    for (const std::wstring& path : items) {
        ComPtr<IShellItem> item;
        result = SHCreateItemFromParsingName(path.c_str(), nullptr,
                                             IID_PPV_ARGS(item.GetAddressOf()));
        if (FAILED(result)) {
            break;
        }
        shell_items.push_back(std::move(item));
    }
    if (SUCCEEDED(result)) {
        result = copy_shell_items(owner, shell_items, directory.wstring());
    }
    if (FAILED(result)) {
        std::error_code remove_error;
        std::filesystem::remove_all(directory, remove_error);
        error = format_hresult(result);
        return {};
    }
    return directory.wstring();
}

bool rename_item(const std::wstring& path, const std::wstring& new_name, std::wstring& error) {
    const core::FileNameError name_error = core::validate_file_name(new_name);
    if (name_error != core::FileNameError::None) {
        error = core::file_name_error_message(name_error);
        return false;
    }

    const std::wstring updated = core::join_path(core::parent_path(path), new_name);
    if (path == updated) {
        return true;
    }

    const std::wstring from = core::to_extended_path(path);
    const std::wstring to = core::to_extended_path(updated);
    if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH) == FALSE) {
        error = format_win32_error(GetLastError());
        return false;
    }
    return true;
}

void cleanup_stale_temporary_folders(const std::wstring& temporary_root) {
    if (temporary_root.empty()) {
        return;
    }

    std::error_code code;
    const std::filesystem::path root =
        std::filesystem::path(temporary_root) / L"Unforgettable";
    if (!std::filesystem::is_directory(root, code)) {
        return;
    }

    for (std::filesystem::directory_iterator entry(root, code), end; !code && entry != end;
         entry.increment(code)) {
        std::error_code entry_error;
        const bool is_directory = entry->is_directory(entry_error);
        if (entry_error) {
            continue;
        }
        const std::wstring name = entry->path().filename().wstring();
        const bool directory_owned =
            is_directory && (name.rfind(L"edit-", 0) == 0 || name.rfind(L"drag-", 0) == 0 ||
                             name.rfind(L"mutation-", 0) == 0);
        const bool is_file =
            !is_directory && entry->is_regular_file(entry_error) && !entry_error;
        const bool file_owned =
            is_file && name.rfind(L"nested-", 0) == 0 && name.ends_with(L".zip");
        if (!directory_owned && !file_owned) {
            continue;
        }
        const std::wstring rest = name.substr(name.find(L'-') + 1);
        const std::size_t separator = rest.find(L'-');
        if (separator == std::wstring::npos) {
            continue;
        }

        DWORD pid = 0;
        if (!parse_process_id(rest.substr(0, separator), pid) || process_is_running(pid)) {
            continue;
        }
        std::error_code remove_error;
        if (is_directory) {
            std::filesystem::remove_all(entry->path(), remove_error);
        } else {
            std::filesystem::remove(entry->path(), remove_error);
        }
    }

    // Only succeeds once no live process still owns a folder here.
    std::error_code remove_error;
    std::filesystem::remove(root, remove_error);
}

} // namespace uf::platform
