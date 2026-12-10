cmake_minimum_required(VERSION 3.25)

project(Unforgettable VERSION 0.2.0 LANGUAGES CXX RC)

if(NOT WIN32)
    message(FATAL_ERROR "Unforgettable is a native Windows application.")
endif()

if(NOT MSVC)
    message(FATAL_ERROR "Use the Microsoft C++ toolchain (MSVC 19.38 or newer).")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

add_library(unforgettable_core STATIC
    src/core/compression/inflate.cpp
    src/core/compression/inflate.h
    src/core/filesystem/batch_rename.cpp
    src/core/filesystem/batch_rename.h
    src/core/filesystem/directory_enumerator.cpp
    src/core/filesystem/directory_enumerator.h
    src/core/filesystem/directory_listing.cpp
    src/core/filesystem/directory_listing.h
    src/core/filesystem/directory_size.cpp
    src/core/filesystem/directory_size.h
    src/core/filesystem/drop_rules.cpp
    src/core/filesystem/drop_rules.h
    src/core/filesystem/file_entry.cpp
    src/core/filesystem/file_entry.h
    src/core/filesystem/thumbnail.cpp
    src/core/filesystem/thumbnail.h
    src/core/filesystem/file_name.cpp
    src/core/filesystem/file_name.h
    src/core/filesystem/filter.cpp
    src/core/filesystem/filter.h
    src/core/filesystem/search.cpp
    src/core/filesystem/search.h
    src/core/filesystem/format_utils.cpp
    src/core/filesystem/format_utils.h
    src/core/filesystem/path_utils.cpp
    src/core/filesystem/path_utils.h
    src/core/filesystem/rename_history.cpp
    src/core/filesystem/rename_history.h
    src/core/navigation/navigation_history.cpp
    src/core/navigation/navigation_history.h
    src/core/storage/settings.cpp
    src/core/storage/settings.h
    src/core/text/localization.cpp
    src/core/text/localization.h
    src/platform/windows/clipboard.cpp
    src/platform/windows/clipboard.h
    src/platform/windows/accessibility.cpp
    src/platform/windows/accessibility.h
    src/platform/windows/archive.cpp
    src/platform/windows/archive.h
    src/platform/windows/zip_archive.cpp
    src/platform/windows/zip_archive.h
    src/platform/windows/zip_reader.cpp
    src/platform/windows/zip_reader.h
    src/platform/windows/drives.cpp
    src/platform/windows/drives.h
    src/platform/windows/file_clipboard.cpp
    src/platform/windows/file_clipboard.h
    src/platform/windows/file_drag.cpp
    src/platform/windows/file_drag.h
    src/platform/windows/file_operations.cpp
    src/platform/windows/file_operations.h
    src/platform/windows/known_folders.cpp
    src/platform/windows/known_folders.h
    src/platform/windows/network.cpp
    src/platform/windows/network.h
    src/platform/windows/process_metrics.cpp
    src/platform/windows/process_metrics.h
    src/platform/windows/shell_actions.cpp
    src/platform/windows/shell_actions.h
    src/platform/windows/shell_dialogs.cpp
    src/platform/windows/shell_dialogs.h
    src/platform/windows/system_theme.cpp
    src/platform/windows/system_theme.h
    src/platform/windows/win32_error.cpp
    src/platform/windows/win32_error.h
    src/platform/windows/shell_icon.cpp
    src/platform/windows/shell_icon.h
    src/platform/windows/shell_image.cpp
    src/platform/windows/shell_image.h
    src/services/directory_loader.cpp
    src/services/directory_loader.h
    src/services/directory_watcher.cpp
    src/services/directory_watcher.h
    src/services/preview_loader.cpp
    src/services/preview_loader.h
    src/services/network_discovery.cpp
    src/services/network_discovery.h
    src/services/thumbnail_loader.cpp
    src/services/thumbnail_loader.h
)

target_include_directories(unforgettable_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(unforgettable_core PUBLIC
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _WIN32_WINNT=0x0A00
    WINVER=0x0A00
)
target_compile_options(unforgettable_core PRIVATE
    /W4
    /permissive-
    /utf-8
    /Zc:__cplusplus
    /EHsc
    /Zc:preprocessor
)
target_link_libraries(unforgettable_core PUBLIC
    advapi32
    comctl32
    mpr
    netapi32
    ole32
    oleaut32
    pathcch
    psapi
    shell32
    shlwapi
    uiautomationcore
    user32
    uuid
    windowscodecs
)

set(APP_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(ASSETS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/assets")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/src/app/resources.rc.in"
    "${CMAKE_CURRENT_BINARY_DIR}/unforgettable.rc"
    @ONLY
)

add_executable(unforgettable WIN32
    src/app/main.cpp
    src/app/main_window.cpp
    src/app/main_window.h
    src/app/app_resources.h
    "${CMAKE_CURRENT_BINARY_DIR}/unforgettable.rc"

    src/ui/rendering/renderer.cpp
    src/ui/rendering/renderer.h
    src/ui/rendering/icons.cpp
    src/ui/rendering/icons.h
    src/ui/rendering/shell_icons.cpp
    src/ui/rendering/shell_icons.h
    src/ui/rendering/thumbnail_cache.cpp
    src/ui/rendering/thumbnail_cache.h

    src/ui/theme/theme.cpp
    src/ui/theme/theme.h
    src/ui/ui_geometry.h

    src/ui/components/title_bar.cpp
    src/ui/components/title_bar.h
    src/ui/components/tab_strip.cpp
    src/ui/components/tab_strip.h
    src/ui/components/toolbar.cpp
    src/ui/components/toolbar.h
    src/ui/components/sidebar.cpp
    src/ui/components/sidebar.h
    src/ui/components/status_bar.cpp
    src/ui/components/status_bar.h
    src/ui/components/popup_menu.cpp
    src/ui/components/popup_menu.h
    src/ui/components/quick_look.cpp
    src/ui/components/quick_look.h

    src/ui/views/file_list_view.cpp
    src/ui/views/file_list_view.h
)

target_link_libraries(unforgettable PRIVATE
    unforgettable_core
    d2d1
    dwrite
    dwmapi
    windowscodecs
)
target_compile_options(unforgettable PRIVATE
    /W4
    /permissive-
    /utf-8
    /Zc:__cplusplus
    /EHsc
    /Zc:preprocessor
)
target_link_options(unforgettable PRIVATE /MANIFEST:NO
    "/MAP:${CMAKE_BINARY_DIR}/Unforgettable.map")
set_target_properties(unforgettable PROPERTIES OUTPUT_NAME "Unforgettable")

option(UNFORGETTABLE_BUILD_TESTS "Build the native test executables" ON)

if(UNFORGETTABLE_BUILD_TESTS)
    enable_testing()

    add_executable(unforgettable_tests
        tests/unit/test_main.cpp
        tests/unit/test_framework.h
        tests/unit/test_helpers.h
        tests/unit/path_tests.cpp
        tests/unit/batch_rename_tests.cpp
        tests/unit/listing_tests.cpp
        tests/unit/enumeration_tests.cpp
        tests/unit/directory_size_tests.cpp
        tests/unit/filter_tests.cpp
        tests/unit/search_tests.cpp
        tests/unit/format_tests.cpp
        tests/unit/name_tests.cpp
        tests/unit/drop_tests.cpp
        tests/unit/settings_tests.cpp
        tests/unit/history_tests.cpp
        tests/unit/rename_history_tests.cpp
        tests/unit/preview_tests.cpp
        tests/unit/archive_tests.cpp
        tests/unit/archive_nested_tests.cpp
        tests/unit/zip_archive_tests.cpp
        tests/unit/zip_reader_tests.cpp
        tests/unit/inflate_tests.cpp
        tests/unit/localization_tests.cpp
        tests/unit/thumbnail_tests.cpp
        tests/unit/network_tests.cpp
        tests/unit/temp_cleanup_tests.cpp
    )
    target_link_libraries(unforgettable_tests PRIVATE unforgettable_core)
    target_compile_definitions(unforgettable_tests PRIVATE UNICODE _UNICODE NOMINMAX)
    target_compile_options(unforgettable_tests PRIVATE /W4 /permissive- /utf-8 /EHsc)
    set_target_properties(unforgettable_tests PROPERTIES OUTPUT_NAME "unforgettable-tests")

    add_test(NAME core COMMAND unforgettable_tests)
    set_tests_properties(core PROPERTIES TIMEOUT 120)

    add_executable(unforgettable_ui_tests
        tests/ui/ui_smoke.cpp
    )
    target_link_libraries(unforgettable_ui_tests PRIVATE
        ole32
        oleaut32
        uiautomationcore
        user32
    )
    target_compile_definitions(unforgettable_ui_tests PRIVATE UNICODE _UNICODE NOMINMAX)
    target_compile_options(unforgettable_ui_tests PRIVATE
        /W4
        /permissive-
        /utf-8
        /Zc:__cplusplus
        /EHsc
    )
    set_target_properties(unforgettable_ui_tests PROPERTIES
        OUTPUT_NAME "unforgettable-ui-tests")

    add_test(NAME ui COMMAND unforgettable_ui_tests $<TARGET_FILE:unforgettable>)
    set_tests_properties(ui PROPERTIES TIMEOUT 240)
endif()
