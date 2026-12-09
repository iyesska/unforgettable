#include "app/diagnostics.h"

#include <cstdio>
#include <windows.h>

namespace uf::app {

void trace_event(const char* text) {
    wchar_t directory[MAX_PATH]{};
    const DWORD length = GetTempPathW(MAX_PATH, directory);
    if (length == 0 || length >= MAX_PATH) {
        return;
    }
    wchar_t directory_path[MAX_PATH + 32]{};
    swprintf_s(directory_path, L"%sUnforgettable", directory);
    CreateDirectoryW(directory_path, nullptr);
    wchar_t path[MAX_PATH + 96]{};
    swprintf_s(path, L"%s\\trace-%lu.log", directory_path,
               static_cast<unsigned long>(GetCurrentProcessId()));
    HANDLE file = CreateFileW(path, FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return;
    }
    DWORD written = 0;
    WriteFile(file, text, static_cast<DWORD>(lstrlenA(text)), &written, nullptr);
    WriteFile(file, "\r\n", 2, &written, nullptr);
    CloseHandle(file);
}

void trace_value(const char* format, long long value) {
    char buffer[192]{};
    _snprintf_s(buffer, sizeof(buffer), _TRUNCATE, format, value);
    trace_event(buffer);
}

} // namespace uf::app
