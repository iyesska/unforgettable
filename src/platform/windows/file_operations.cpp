#include "platform/windows/file_operations.h"

#include "core/filesystem/file_name.h"
#include "core/filesystem/path_utils.h"
#include "platform/windows/win32_error.h"

#include <shobjidl.h>
#include <shellapi.h>
#include <wrl/client.h>

#include <atomic>
#include <new>
#include <utility>

namespace uf::platform {
namespace {

using Microsoft::WRL::ComPtr;

class OperationSink final : public IFileOperationProgressSink {
public:
    OperationSink(HWND owner, UINT_PTR operation_id)
        : owner_(owner), operation_id_(operation_id) {}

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
        const HRESULT reported = FAILED(result) ? result : first_error_;
        PostMessageW(owner_, kFileOperationFinishedMessage,
                     static_cast<WPARAM>(operation_id_), static_cast<LPARAM>(reported));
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
    HWND owner_ = nullptr;
    UINT_PTR operation_id_ = 0;
    HRESULT first_error_ = S_OK;
};

bool create_operation(HWND owner, UINT_PTR operation_id, DWORD flags,
                      ComPtr<IFileOperation>& operation, std::wstring& error) {
    const HRESULT created =
        CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL,
                         IID_PPV_ARGS(operation.GetAddressOf()));
    if (FAILED(created)) {
        error = format_hresult(created);
        return false;
    }
    if (FAILED(operation->SetOwnerWindow(owner)) ||
        FAILED(operation->SetOperationFlags(flags))) {
        error = L"The file operation could not be prepared.";
        return false;
    }

    auto* sink = new (std::nothrow) OperationSink(owner, operation_id);
    if (sink == nullptr) {
        error = L"There is not enough memory to start the operation.";
        return false;
    }
    DWORD cookie = 0;
    const HRESULT advised = operation->Advise(sink, &cookie);
    sink->Release(); // the operation holds its own reference
    if (FAILED(advised)) {
        error = format_hresult(advised);
        return false;
    }
    return true;
}

bool add_items(IFileOperation* operation, const std::vector<std::wstring>& paths,
               const std::wstring* destination, FileOperationKind kind, std::wstring& error) {
    ComPtr<IShellItem> destination_item;
    if (destination != nullptr) {
        const HRESULT created = SHCreateItemFromParsingName(
            destination->c_str(), nullptr, IID_PPV_ARGS(destination_item.GetAddressOf()));
        if (FAILED(created)) {
            error = format_hresult(created);
            return false;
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

        std::wstring candidate = stem + L" - Copy" + extension;
        int suffix = 2;
        while (exists(candidate)) {
            candidate = stem + L" - Copy (" + std::to_wstring(suffix) + L")" + extension;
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
            error = L"\"" + core::file_name(path) + L"\" could not be opened. " +
                    format_hresult(created);
            return false;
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
            error = format_hresult(queued);
            return false;
        }
    }
    return true;
}

bool start_operation(HWND owner, const std::vector<std::wstring>& paths,
                     const std::wstring& destination, FileOperationKind kind, DWORD flags,
                     UINT_PTR operation_id, std::wstring& error) {
    if (paths.empty()) {
        error = L"There are no items to process.";
        return false;
    }

    ComPtr<IFileOperation> operation;
    if (!create_operation(owner, operation_id, flags, operation, error)) {
        return false;
    }
    if (!add_items(operation.Get(), paths, kind == FileOperationKind::Delete ? nullptr : &destination,
                   kind, error)) {
        return false;
    }

    const HRESULT started = operation->PerformOperations();
    if (FAILED(started)) {
        error = format_hresult(started);
        return false;
    }
    return true;
}

} // namespace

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
    const DWORD flags = permanent ? FOF_NOCONFIRMATION
                                  : FOF_ALLOWUNDO | FOF_WANTNUKEWARNING | FOF_NOCONFIRMATION;
    return start_operation(owner, paths, {}, FileOperationKind::Delete, flags, operation_id,
                           error);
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

} // namespace uf::platform
