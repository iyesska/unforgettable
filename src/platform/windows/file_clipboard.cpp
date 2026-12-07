#include "platform/windows/file_clipboard.h"

#include <shlobj.h>
#include <shellapi.h>

#include <algorithm>

namespace uf::platform {
namespace {

constexpr wchar_t kPreferredDropEffect[] = L"Preferred DropEffect";

std::size_t required_characters(const std::vector<std::wstring>& paths) {
    std::size_t characters = 1; // final terminator of the double-terminated list
    for (const std::wstring& path : paths) {
        characters += path.size() + 1;
    }
    return characters;
}

void set_drop_effect(bool move) {
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DWORD));
    if (memory == nullptr) {
        return;
    }
    auto* effect = static_cast<DWORD*>(GlobalLock(memory));
    if (effect == nullptr) {
        GlobalFree(memory);
        return;
    }
    *effect = move ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
    GlobalUnlock(memory);

    const UINT format = RegisterClipboardFormatW(kPreferredDropEffect);
    if (format == 0 || SetClipboardData(format, memory) == nullptr) {
        GlobalFree(memory);
    }
}

} // namespace

bool set_file_clipboard(HWND owner, const std::vector<std::wstring>& paths, bool move) {
    if (paths.empty()) {
        return false;
    }

    const std::size_t characters = required_characters(paths);
    const std::size_t bytes = sizeof(DROPFILES) + characters * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
    if (memory == nullptr) {
        return false;
    }

    auto* drop = static_cast<DROPFILES*>(GlobalLock(memory));
    if (drop == nullptr) {
        GlobalFree(memory);
        return false;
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

    if (OpenClipboard(owner) == FALSE) {
        GlobalFree(memory);
        return false;
    }
    if (EmptyClipboard() == FALSE) {
        CloseClipboard();
        GlobalFree(memory);
        return false;
    }

    const bool stored = SetClipboardData(CF_HDROP, memory) != nullptr;
    if (!stored) {
        GlobalFree(memory);
    } else {
        set_drop_effect(move);
    }
    CloseClipboard();
    return stored;
}

std::optional<FileClipboard> read_file_clipboard(HWND owner) {
    if (IsClipboardFormatAvailable(CF_HDROP) == FALSE) {
        return std::nullopt;
    }
    if (OpenClipboard(owner) == FALSE) {
        return std::nullopt;
    }

    FileClipboard result;
    if (HANDLE handle = GetClipboardData(CF_HDROP)) {
        const auto drop = static_cast<HDROP>(handle);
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
            result.paths.push_back(std::move(path));
        }

        const UINT format = RegisterClipboardFormatW(kPreferredDropEffect);
        if (format != 0) {
            if (HANDLE effect_handle = GetClipboardData(format)) {
                if (auto* effect = static_cast<DWORD*>(GlobalLock(effect_handle))) {
                    result.move = (*effect & DROPEFFECT_MOVE) != 0;
                    GlobalUnlock(effect_handle);
                }
            }
        }
    }
    CloseClipboard();

    if (result.paths.empty()) {
        return std::nullopt;
    }
    result.sequence = GetClipboardSequenceNumber();
    return result;
}

void clear_file_clipboard(HWND owner) {
    if (OpenClipboard(owner) == FALSE) {
        return;
    }
    EmptyClipboard();
    CloseClipboard();
}

} // namespace uf::platform
