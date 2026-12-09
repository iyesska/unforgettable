#include "app/main_window.h"
#include "core/text/localization.h"
#include "platform/windows/file_operations.h"

#include <windows.h>

#include <objbase.h>
#include <ole2.h>
#include <shellapi.h>

#include <filesystem>
#include <memory>
#include <string>
#include <utility>

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show_command) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // OLE is required for RegisterDragDrop and DoDragDrop. OleInitialize also
    // sets up the apartment-threaded COM model used by the shell APIs.
    const HRESULT ole_result = OleInitialize(nullptr);
    const bool ole_initialized = SUCCEEDED(ole_result);

    std::error_code temp_error;
    const std::filesystem::path temp_root = std::filesystem::temp_directory_path(temp_error);
    if (!temp_error) {
        uf::platform::cleanup_stale_temporary_folders(temp_root.wstring());
    }

    std::wstring initial_path;
    bool child_window = false;
    int argument_count = 0;
    LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &argument_count);
    if (arguments != nullptr) {
        for (int index = 1; index < argument_count; ++index) {
            if (arguments[index] == nullptr) {
                continue;
            }
            const std::wstring argument = arguments[index];
            if (argument == L"--child") {
                child_window = true;
            } else if (initial_path.empty()) {
                initial_path = argument;
            }
        }
        LocalFree(arguments);
    }

    uf::app::MainWindow window;
    std::wstring error;
    if (!window.Create(instance, std::move(initial_path), show_command, child_window, error)) {
        const std::wstring fallback = uf::core::tr(L"Unforgettable could not start.");
        MessageBoxW(nullptr, error.empty() ? fallback.c_str() : error.c_str(),
                    L"Unforgettable", MB_OK | MB_ICONERROR);
        if (ole_initialized) {
            OleUninitialize();
        }
        return 1;
    }

    const int result = window.Run();
    if (ole_initialized) {
        OleUninitialize();
    }
    return result;
}
