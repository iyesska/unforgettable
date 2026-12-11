#include "platform/windows/file_drag.h"

#include "core/filesystem/drop_rules.h"
#include "core/filesystem/path_utils.h"
#include "core/text/localization.h"
#include "platform/windows/archive.h"
#include "platform/windows/win32_error.h"

#include <objidl.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <new>
#include <system_error>
#include <thread>
#include <utility>

namespace uf::platform {
namespace {

using Microsoft::WRL::ComPtr;

constexpr wchar_t kPreferredDropEffect[] = L"Preferred DropEffect";

HGLOBAL create_hdrop(const std::vector<std::wstring>& paths) {
    if (paths.empty()) {
        return nullptr;
    }

    std::size_t characters = 1;
    for (const std::wstring& path : paths) {
        characters += path.size() + 1;
    }
    const std::size_t bytes = sizeof(DROPFILES) + characters * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
    if (memory == nullptr) {
        return nullptr;
    }

    auto* drop = static_cast<DROPFILES*>(GlobalLock(memory));
    if (drop == nullptr) {
        GlobalFree(memory);
        return nullptr;
    }
    drop->pFiles = sizeof(DROPFILES);
    drop->fWide = TRUE;

    auto* text = reinterpret_cast<wchar_t*>(reinterpret_cast<BYTE*>(drop) + sizeof(DROPFILES));
    std::size_t offset = 0;
    for (const std::wstring& path : paths) {
        if (path.empty()) {
            continue;
        }
        std::copy(path.begin(), path.end(), text + offset);
        offset += path.size();
        text[offset++] = L'\0';
    }
    text[offset] = L'\0';
    GlobalUnlock(memory);
    return memory;
}

HGLOBAL create_dword(DWORD value) {
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
    if (memory == nullptr) {
        return nullptr;
    }
    auto* data = static_cast<DWORD*>(GlobalLock(memory));
    if (data == nullptr) {
        GlobalFree(memory);
        return nullptr;
    }
    *data = value;
    GlobalUnlock(memory);
    return memory;
}

HGLOBAL duplicate_dword(HGLOBAL source) {
    if (source == nullptr) {
        return nullptr;
    }
    const auto* original = static_cast<const DWORD*>(GlobalLock(source));
    if (original == nullptr) {
        return nullptr;
    }
    const DWORD value = *original;
    GlobalUnlock(source);
    return create_dword(value);
}

class FileDataObject final : public IDataObject {
public:
    FileDataObject(std::vector<std::wstring> paths, DWORD allowed_effects)
        : paths_(std::move(paths)),
          hdrop_(create_hdrop(paths_)),
          effect_(create_dword(allowed_effects)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
        if (object == nullptr) {
            return E_POINTER;
        }
        *object = nullptr;
        if (riid == IID_IUnknown || riid == IID_IDataObject) {
            *object = static_cast<IDataObject*>(this);
            AddRef();
            return S_OK;
        }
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

    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* format, STGMEDIUM* medium) override {
        if (format == nullptr || medium == nullptr) {
            return E_INVALIDARG;
        }
        std::memset(medium, 0, sizeof(*medium));

        if (format->cfFormat == CF_HDROP) {
            if ((format->tymed & TYMED_HGLOBAL) == 0) {
                return DV_E_TYMED;
            }
            if (hdrop_ == nullptr) {
                return E_OUTOFMEMORY;
            }
            medium->hGlobal = OleDuplicateData(hdrop_, CF_HDROP, GMEM_MOVEABLE);
            if (medium->hGlobal == nullptr) {
                return E_OUTOFMEMORY;
            }
            medium->tymed = TYMED_HGLOBAL;
            medium->pUnkForRelease = nullptr;
            return S_OK;
        }

        const UINT effect_format = RegisterClipboardFormatW(kPreferredDropEffect);
        if (effect_format != 0 && format->cfFormat == effect_format) {
            if ((format->tymed & TYMED_HGLOBAL) == 0) {
                return DV_E_TYMED;
            }
            medium->hGlobal = duplicate_dword(effect_);
            if (medium->hGlobal == nullptr) {
                return E_OUTOFMEMORY;
            }
            medium->tymed = TYMED_HGLOBAL;
            medium->pUnkForRelease = nullptr;
            return S_OK;
        }

        return DV_E_FORMATETC;
    }

    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override {
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* format) override {
        if (format == nullptr) {
            return E_INVALIDARG;
        }
        if (format->dwAspect != DVASPECT_CONTENT || format->lindex != -1) {
            return DV_E_FORMATETC;
        }
        if (format->cfFormat == CF_HDROP) {
            return (format->tymed & TYMED_HGLOBAL) != 0 ? S_OK : DV_E_TYMED;
        }
        const UINT effect_format = RegisterClipboardFormatW(kPreferredDropEffect);
        if (effect_format != 0 && format->cfFormat == effect_format) {
            return (format->tymed & TYMED_HGLOBAL) != 0 ? S_OK : DV_E_TYMED;
        }
        return DV_E_FORMATETC;
    }

    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC*) override {
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override {
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD direction,
                                            IEnumFORMATETC** enumerator) override {
        if (direction != DATADIR_GET || enumerator == nullptr) {
            return E_NOTIMPL;
        }

        FORMATETC formats[2]{};
        formats[0].cfFormat = static_cast<CLIPFORMAT>(CF_HDROP);
        formats[0].dwAspect = DVASPECT_CONTENT;
        formats[0].lindex = -1;
        formats[0].tymed = TYMED_HGLOBAL;

        const UINT effect_format = RegisterClipboardFormatW(kPreferredDropEffect);
        formats[1].cfFormat = static_cast<CLIPFORMAT>(effect_format);
        formats[1].dwAspect = DVASPECT_CONTENT;
        formats[1].lindex = -1;
        formats[1].tymed = TYMED_HGLOBAL;

        return SHCreateStdEnumFmtEtc(2, formats, enumerator);
    }

    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override {
        return OLE_E_ADVISENOTSUPPORTED;
    }

    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override {
        return OLE_E_ADVISENOTSUPPORTED;
    }

    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override {
        return OLE_E_ADVISENOTSUPPORTED;
    }

private:
    ~FileDataObject() {
        if (hdrop_ != nullptr) {
            GlobalFree(hdrop_);
        }
        if (effect_ != nullptr) {
            GlobalFree(effect_);
        }
    }

    std::atomic<ULONG> references_{ 1 };
    std::vector<std::wstring> paths_;
    HGLOBAL hdrop_ = nullptr;
    HGLOBAL effect_ = nullptr;
};

class FileDropSource final : public IDropSource {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
        if (object == nullptr) {
            return E_POINTER;
        }
        *object = nullptr;
        if (riid == IID_IUnknown || riid == IID_IDropSource) {
            *object = static_cast<IDropSource*>(this);
            AddRef();
            return S_OK;
        }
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

    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escape_pressed,
                                                DWORD key_state) override {
        if (escape_pressed) {
            return DRAGDROP_S_CANCEL;
        }
        if ((key_state & MK_LBUTTON) == 0) {
            return DRAGDROP_S_DROP;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override {
        return DRAGDROP_S_USEDEFAULTCURSORS;
    }

private:
    ~FileDropSource() = default;

    std::atomic<ULONG> references_{ 1 };
};

std::vector<std::wstring> read_hdrop(HGLOBAL memory) {
    std::vector<std::wstring> paths;
    if (memory == nullptr) {
        return paths;
    }
    const auto drop = static_cast<HDROP>(memory);
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFFU, nullptr, 0);
    for (UINT index = 0; index < count; ++index) {
        const UINT length = DragQueryFileW(drop, index, nullptr, 0);
        if (length == 0) {
            continue;
        }
        std::wstring path(static_cast<std::size_t>(length) + 1, L'\0');
        const UINT written = DragQueryFileW(drop, index, path.data(), length + 1);
        if (written == 0) {
            continue;
        }
        path.resize(written);
        paths.push_back(std::move(path));
    }
    return paths;
}

class FileDropTarget final : public IDropTarget {
public:
    FileDropTarget(HWND window, FileDropCallbacks callbacks)
        : window_(window), callbacks_(std::move(callbacks)) {
        CoCreateInstance(CLSID_DragDropHelper, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(helper_.GetAddressOf()));
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
        if (object == nullptr) {
            return E_POINTER;
        }
        *object = nullptr;
        if (riid == IID_IUnknown || riid == IID_IDropTarget) {
            *object = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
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

    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data_object, DWORD key_state,
                                        POINTL point, DWORD* effect) override {
        if (data_object == nullptr || effect == nullptr) {
            return E_INVALIDARG;
        }
        sources_ = paths_from_data_object(data_object);
        allowed_ = *effect;
        cached_destination_.clear();
        cached_accepted_.clear();
        cached_allow_same_folder_ = false;
        cached_default_move_ = false;
        Update(key_state, point, effect);

        if (helper_) {
            POINT screen{ point.x, point.y };
            helper_->DragEnter(window_, data_object, &screen, *effect);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragOver(DWORD key_state, POINTL point, DWORD* effect) override {
        if (effect == nullptr) {
            return E_INVALIDARG;
        }
        Update(key_state, point, effect);
        if (helper_) {
            POINT screen{ point.x, point.y };
            helper_->DragOver(&screen, *effect);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragLeave() override {
        if (helper_) {
            helper_->DragLeave();
        }
        SetHover({});
        sources_.clear();
        cached_destination_.clear();
        cached_accepted_.clear();
        cached_allow_same_folder_ = false;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Drop(IDataObject* data_object, DWORD key_state, POINTL point,
                                   DWORD* effect) override {
        if (effect == nullptr) {
            return E_INVALIDARG;
        }
        if (data_object != nullptr) {
            sources_ = paths_from_data_object(data_object);
            cached_destination_.clear();
            cached_accepted_.clear();
            cached_allow_same_folder_ = false;
        }

        const std::wstring destination = callbacks_.resolve_target != nullptr
                                             ? callbacks_.resolve_target(POINT{ point.x, point.y })
                                             : std::wstring();
        RefreshCache(destination, ResolvesToCopy(key_state, destination));

        if (cached_accepted_.empty()) {
            *effect = DROPEFFECT_NONE;
            SetHover({});
            sources_.clear();
            return S_OK;
        }

        *effect = ResolveEffect(key_state, allowed_, cached_default_move_);
        if (locate_archive(destination).valid()) {
            *effect = (allowed_ & DROPEFFECT_COPY) != 0 ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        }
        if (helper_) {
            POINT screen{ point.x, point.y };
            helper_->Drop(data_object, &screen, *effect);
        }

        const bool move = (*effect & DROPEFFECT_MOVE) != 0;
        *effect = move ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
        const std::vector<std::wstring> accepted = cached_accepted_;
        SetHover({});
        sources_.clear();
        cached_destination_.clear();
        cached_accepted_.clear();
        if (callbacks_.drop) {
            callbacks_.drop(accepted, destination, move);
        }
        return S_OK;
    }

private:
    ~FileDropTarget() = default;

    static DWORD ResolveEffect(DWORD key_state, DWORD allowed, bool default_move) {
        allowed &= DROPEFFECT_COPY | DROPEFFECT_MOVE;
        if (allowed == DROPEFFECT_NONE) {
            return DROPEFFECT_NONE;
        }

        DWORD preferred = default_move ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
        if ((key_state & MK_CONTROL) != 0) {
            preferred = DROPEFFECT_COPY;
        } else if ((key_state & MK_SHIFT) != 0) {
            preferred = DROPEFFECT_MOVE;
        }

        if ((allowed & preferred) != 0) {
            return preferred;
        }
        return (allowed & DROPEFFECT_COPY) != 0 ? DROPEFFECT_COPY : DROPEFFECT_MOVE;
    }

    /// Whether this drag would copy rather than move. A same-folder copy is
    /// valid and gets an Explorer-style "- Copy" name, while a same-folder
    /// move is a no-op. The decision only depends on the modifiers and the
    /// drag source, so it can be made before filtering the destination.
    bool ResolvesToCopy(DWORD key_state, const std::wstring& destination) const {
        if (locate_archive(destination).valid()) {
            return true;
        }
        const DWORD effect =
            ResolveEffect(key_state, allowed_,
                          core::drop_defaults_to_move(sources_, destination));
        return (effect & DROPEFFECT_MOVE) == 0;
    }

    void RefreshCache(const std::wstring& destination, bool allow_same_folder) {
        if (destination == cached_destination_ &&
            allow_same_folder == cached_allow_same_folder_) {
            return;
        }
        cached_destination_ = destination;
        cached_allow_same_folder_ = allow_same_folder;
        cached_accepted_.clear();
        cached_default_move_ = false;
        if (destination.empty()) {
            return;
        }
        cached_accepted_ =
            core::filter_drop_sources(sources_, destination, allow_same_folder);
        cached_default_move_ =
            !cached_accepted_.empty() &&
            core::drop_defaults_to_move(cached_accepted_, destination);
    }

    void Update(DWORD key_state, POINTL point, DWORD* effect) {
        const std::wstring destination = callbacks_.resolve_target != nullptr
                                             ? callbacks_.resolve_target(POINT{ point.x, point.y })
                                             : std::wstring();
        RefreshCache(destination, ResolvesToCopy(key_state, destination));

        if (cached_accepted_.empty()) {
            *effect = DROPEFFECT_NONE;
            SetHover({});
            return;
        }

        *effect = ResolveEffect(key_state, allowed_, cached_default_move_);
        SetHover(destination);
    }

    void SetHover(std::wstring destination) {
        if (destination == hover_) {
            return;
        }
        hover_ = std::move(destination);
        if (callbacks_.hover_changed) {
            callbacks_.hover_changed(hover_);
        }
    }

    std::atomic<ULONG> references_{ 1 };
    HWND window_ = nullptr;
    FileDropCallbacks callbacks_;
    ComPtr<IDropTargetHelper> helper_;
    std::vector<std::wstring> sources_;
    DWORD allowed_ = DROPEFFECT_NONE;
    std::wstring hover_;
    std::wstring cached_destination_;
    std::vector<std::wstring> cached_accepted_;
    bool cached_allow_same_folder_ = false;
    bool cached_default_move_ = false;
};

} // namespace

bool register_file_drop_target(HWND window, FileDropCallbacks callbacks, std::wstring& error) {
    if (window == nullptr) {
        error = core::tr(L"The window is not available.");
        return false;
    }

    auto target = ComPtr<FileDropTarget>(new (std::nothrow)
                                             FileDropTarget(window, std::move(callbacks)));
    if (!target) {
        error = core::tr(L"There is not enough memory to enable drag and drop.");
        return false;
    }

    const HRESULT registered = RegisterDragDrop(window, target.Get());
    if (FAILED(registered)) {
        error = format_hresult(registered);
        return false;
    }
    return true;
}

void revoke_file_drop_target(HWND window) {
    if (window != nullptr) {
        RevokeDragDrop(window);
    }
}

DWORD drag_files(HWND owner, const std::vector<std::wstring>& paths, DWORD allowed_effects) {
    (void)owner;
    if (paths.empty()) {
        return DROPEFFECT_NONE;
    }

    DWORD allowed = allowed_effects & (DROPEFFECT_COPY | DROPEFFECT_MOVE);
    if (allowed == DROPEFFECT_NONE) {
        return DROPEFFECT_NONE;
    }

    auto data = ComPtr<FileDataObject>(new (std::nothrow) FileDataObject(paths, allowed));
    auto source = ComPtr<FileDropSource>(new (std::nothrow) FileDropSource());
    if (!data || !source) {
        return DROPEFFECT_NONE;
    }

    DWORD effect = allowed;
    const HRESULT dragged = DoDragDrop(data.Get(), source.Get(), allowed, &effect);
    if (FAILED(dragged)) {
        return DROPEFFECT_NONE;
    }
    return effect;
}

std::vector<std::wstring> paths_from_data_object(IDataObject* data) {
    std::vector<std::wstring> paths;
    if (data == nullptr) {
        return paths;
    }

    FORMATETC format{};
    format.cfFormat = static_cast<CLIPFORMAT>(CF_HDROP);
    format.dwAspect = DVASPECT_CONTENT;
    format.lindex = -1;
    format.tymed = TYMED_HGLOBAL;

    STGMEDIUM medium{};
    if (FAILED(data->GetData(&format, &medium))) {
        return paths;
    }
    if (medium.tymed == TYMED_HGLOBAL && medium.hGlobal != nullptr) {
        paths = read_hdrop(medium.hGlobal);
    }
    ReleaseStgMedium(&medium);
    return paths;
}

void schedule_directory_removal(std::wstring directory) {
    if (directory.empty()) {
        return;
    }
    try {
        std::thread([directory = std::move(directory)]() {
            for (int attempt = 0; attempt < 12; ++attempt) {
                std::this_thread::sleep_for(std::chrono::seconds(30));
                std::error_code error;
                std::filesystem::remove_all(directory, error);
                if (!std::filesystem::exists(directory, error)) {
                    return;
                }
            }
        }).detach();
    } catch (const std::system_error&) {
        // The folder will be removed by the next startup cleanup.
    }
}

void cleanup_stale_drag_directories() {
    std::error_code error;
    std::filesystem::path root = std::filesystem::temp_directory_path(error);
    if (error) {
        return;
    }
    root /= L"Unforgettable";
    const auto cutoff = std::filesystem::file_time_type::clock::now() -
                        std::chrono::hours(2);
    for (std::filesystem::directory_iterator it(root, error), end;
         !error && it != end; it.increment(error)) {
        std::error_code entry_error;
        const std::wstring name = it->path().filename().wstring();
        if (name.rfind(L"drag-", 0) != 0) {
            continue;
        }
        const auto modified = it->last_write_time(entry_error);
        if (entry_error || modified >= cutoff) {
            continue;
        }
        std::filesystem::remove_all(it->path(), entry_error);
    }
}

} // namespace uf::platform
