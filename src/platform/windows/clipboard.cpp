#include "platform/windows/clipboard.h"

#include <chrono>
#include <cstring>
#include <thread>

namespace uf::platform {
namespace {

bool open_with_retry(HWND owner) {
    for (int attempt = 0; attempt < 4; ++attempt) {
        if (OpenClipboard(owner) != FALSE) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

} // namespace

bool set_clipboard_text(HWND owner, const std::wstring& text) {
    if (!open_with_retry(owner)) {
        return false;
    }
    if (EmptyClipboard() == FALSE) {
        CloseClipboard();
        return false;
    }

    const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (memory == nullptr) {
        CloseClipboard();
        return false;
    }

    void* destination = GlobalLock(memory);
    if (destination == nullptr) {
        GlobalFree(memory);
        CloseClipboard();
        return false;
    }
    std::memcpy(destination, text.c_str(), bytes);
    GlobalUnlock(memory);

    if (SetClipboardData(CF_UNICODETEXT, memory) == nullptr) {
        GlobalFree(memory);
        CloseClipboard();
        return false;
    }

    CloseClipboard();
    return true;
}

std::wstring get_clipboard_text(HWND owner) {
    if (!open_with_retry(owner)) {
        return {};
    }
    std::wstring result;
    HANDLE handle = GetClipboardData(CF_UNICODETEXT);
    if (handle != nullptr) {
        const wchar_t* text = static_cast<const wchar_t*>(GlobalLock(handle));
        if (text != nullptr) {
            result.assign(text);
            GlobalUnlock(handle);
        }
    }
    CloseClipboard();
    return result;
}

} // namespace uf::platform
